/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * The slow model. It goes forwards in UTC, minute by minute or second by second, asks
 * zone_offset what the wall clock shows, and matches what it sees. It knows of no gap and no
 * rule: it remembers the highest wall time so far. What it finds is compared with
 * calendar_next, asked from the due time before and from moments between the two.
 */

#include "check.h"

#include <stdlib.h>
#include <string.h>
#include <time.h>

#define SETS 10
#define SET_ENTRIES 4
#define WARM_UP (3 * 86400)

/* The build without sanitizers looks at more. */
#ifdef CALENDAR_THOROUGH
#define YEARS 2
#define LEAP_YEARS 9
#define WINDOWS 2
#else
#define YEARS 1
#define LEAP_YEARS 1
#define WINDOWS 1
#endif

struct set {
    struct calendar_entry entries[SET_ENTRIES];
    size_t count;
    int64_t last; /* due, or where the window starts */
};

struct model {
    const char *name;
    const struct zone *zone;
    int64_t from;
    int64_t mark;
    struct set sets[SETS];
    uint32_t *seed;
};

int64_t moment(int year, int month, int day, int hour, int minute, int second)
{
    struct tm tm = {.tm_year = year - 1900,
                    .tm_mon = month - 1,
                    .tm_mday = day,
                    .tm_hour = hour,
                    .tm_min = minute,
                    .tm_sec = second};

    return timegm(&tm);
}

static bool matches(const struct calendar_entry *e, const struct tm *tm)
{
    bool day = e->day == tm->tm_mday;
    bool weekday = e->weekday == tm->tm_wday;

    if (e->day < 0 && e->weekday < 0) {
        day = true;
    }
    return (e->minute < 0 || e->minute == tm->tm_min) && (e->hour < 0 || e->hour == tm->tm_hour) &&
           (e->month < 0 || e->month == tm->tm_mon + 1) && (day || weekday);
}

static void expect(struct model *m, struct set *set, int64_t after, int64_t want)
{
    int64_t got = INT64_MIN;
    bool found = calendar_next(set->entries, set->count, m->zone, after, &got);

    checks++;
    if (found && got == want) {
        return;
    }
    failures++;
    if (failures > 20) {
        return;
    }
    printf("%s: after %lld: got %lld, want %lld\n", m->name, (long long)after, (long long)got,
           (long long)want);
    for (size_t i = 0; i < set->count; i++) {
        printf("  minute %d hour %d day %d weekday %d month %d\n", set->entries[i].minute,
               set->entries[i].hour, set->entries[i].day, set->entries[i].weekday,
               set->entries[i].month);
    }
}

static void was_due(struct model *m, struct set *set, int64_t at)
{
    expect(m, set, set->last, at);
    /* From between the two: always when they are apart, and sometimes for each minute. */
    if (at - set->last > 3600 || test_random(m->seed) % 8 == 0) {
        expect(m, set, at - 1, at);
        expect(m, set, test_between(m->seed, set->last, at - 1), at);
    }
    set->last = at;
}

/* Marks the sets that match this wall time. */
static void look(struct model *m, int64_t local, bool with_hour, bool due[SETS])
{
    time_t t = (time_t)local;
    struct tm tm;

    (void)gmtime_r(&t, &tm);
    for (size_t s = 0; s < SETS; s++) {
        for (size_t i = 0; i < m->sets[s].count && !due[s]; i++) {
            const struct calendar_entry *e = &m->sets[s].entries[i];

            due[s] = (e->hour >= 0) == with_hour && matches(e, &tm);
        }
    }
}

static void model_step(struct model *m, int64_t utc, int32_t offset)
{
    int64_t local = utc + offset;
    bool due[SETS] = {false};

    if (utc > m->from) {
        if (local % 60 == 0) {
            look(m, local, false, due);
        }
        /* Backwards, from here to the mark: more than one only after a gap. */
        for (int64_t l = local - ((local % 60) + 60) % 60; l > m->mark; l -= 60) {
            look(m, l, true, due);
        }
        for (size_t s = 0; s < SETS; s++) {
            if (due[s]) {
                was_due(m, &m->sets[s], utc);
            }
        }
    }
    if (local > m->mark) {
        m->mark = local;
    }
}

/* Mostly what matches near the window, and hours at which zones change. */
static void random_entry(struct calendar_entry *e, int64_t near, uint32_t *seed)
{
    time_t t = (time_t)(near + test_between(seed, -86400, 86400));
    uint32_t r = test_random(seed);
    struct tm tm;

    (void)gmtime_r(&t, &tm);
    *e = (struct calendar_entry){-1, -1, -1, -1, -1};
    if (r % 8 != 0) {
        e->minute = (int8_t)(r >> 8 & 1 ? test_random(seed) % 60 : test_random(seed) % 4 * 15);
    }
    if ((r >> 3) % 4 != 0) {
        static const int8_t hours[] = {0, 1, 2, 3, 23, 22};

        e->hour =
            (int8_t)(r >> 9 & 1 ? test_random(seed) % 24 : (uint32_t)hours[test_random(seed) % 6]);
    }
    if ((r >> 10) % 4 == 0) {
        e->day = (int8_t)(r >> 16 & 1 ? tm.tm_mday : 1 + (int)(test_random(seed) % 31));
    }
    if ((r >> 12) % 4 == 0) {
        e->weekday = (int8_t)(test_random(seed) % 7);
    }
    if ((r >> 14) % 4 == 0) {
        e->month = (int8_t)(r >> 17 & 1 ? tm.tm_mon + 1 : 1 + (int)(test_random(seed) % 12));
    }
}

void model_window(const char *name, const struct zone *zone, int64_t from, int64_t to,
                  bool every_second, uint32_t *seed)
{
    struct model m = {.name = name, .zone = zone, .from = from, .mark = INT64_MIN, .seed = seed};
    int64_t start = from - WARM_UP;

    for (size_t s = 0; s < SETS; s++) {
        m.sets[s].count = 1 + test_random(seed) % SET_ENTRIES;
        m.sets[s].last = from;
        for (size_t i = 0; i < m.sets[s].count; i++) {
            random_entry(&m.sets[s].entries[i], from + (to - from) / 2, seed);
        }
    }
    for (int64_t minute = start - ((start % 60) + 60) % 60; minute < to; minute += 60) {
        int32_t offset = zone_offset(zone, minute);

        if (every_second || zone_offset(zone, minute + 59) != offset) {
            for (int64_t second = minute; second < minute + 60; second++) {
                model_step(&m, second, zone_offset(zone, second));
            }
            continue;
        }
        /* The first second, where a change can be, and the one with a whole wall minute. */
        model_step(&m, minute, offset);
        if ((minute + offset) % 60 != 0) {
            model_step(&m, minute + 60 - (((minute + offset) % 60) + 60) % 60, offset);
        }
    }
    /* Nothing in the rest of the window. */
    for (size_t s = 0; s < SETS; s++) {
        int64_t next = INT64_MAX;

        (void)calendar_next(m.sets[s].entries, m.sets[s].count, zone, m.sets[s].last, &next);
        CHECK(next >= to);
    }
}

static uint32_t zones_seed = 0x2f6e2b1u;

static size_t windows_zones;

static void system_zone_windows(const char *name, const unsigned char *bytes, size_t length)
{
    struct test_memory memory;
    const char *why = "";
    struct zone *zone;

    /* The same zones once more, with leap seconds: zone_check.c compares them. */
    if (strstr(name, "/right/") != NULL) {
        return;
    }
    windows_zones++;
    test_memory_init(&memory);
    zone = zone_parse(&memory.mem, bytes, length, &why);
    CHECK(zone != NULL);
    for (int i = 0; i < WINDOWS; i++) {
        int64_t at = test_between(&zones_seed, moment(1890, 1, 1, 0, 0, 0), 2524608000);
        int32_t offset = zone_offset(zone, at);

        /* To the next change, when there is one within two years. */
        for (int day = 0; day < 730 && zone_offset(zone, at) == offset; day++) {
            at += 86400;
        }
        model_window(name, zone, at - 2 * 86400, at + 86400, false, &zones_seed);
    }
    zone_free(&memory.mem, zone);
    CHECK_INT(memory.live, 0);
}

void run_model_tests(void)
{
    uint32_t seed = 0x5eed1234u;

    for (size_t i = 0; i < made_zone_count; i++) {
        const struct named_zone *made = &made_zones[i];
        struct zone *zone = make_zone(&made->file);
        struct test_memory m;

        for (int round = 0; round < 6 * WINDOWS; round++) {
            model_window(made->name, zone, made->around - 2 * 86400, made->around + 2 * 86400,
                         false, &seed);
        }
        model_window(made->name, zone, made->around - 86400, made->around + 90000, true, &seed);
        model_window(made->name, zone, made->around, made->around + YEARS * INT64_C(31557600) / 2,
                     false, &seed);
        test_memory_init(&m);
        zone_free(&m.mem, zone);
    }
    model_window("UTC", NULL, moment(2096, 2, 1, 0, 0, 0), moment(2096 + LEAP_YEARS, 4, 1, 0, 0, 0),
                 false, &seed);
    model_window("UTC", NULL, moment(1899, 12, 1, 0, 0, 0), moment(1900, 4, 1, 0, 0, 0), false,
                 &seed);
    (void)system_zones(system_zone_windows);
    printf("launchd_calendar: model: %zu zones of the system\n", windows_zones);
}
