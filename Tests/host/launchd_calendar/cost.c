/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/* What calendar_next costs at worst. It prints and checks nothing: a machine can be busy. */

#include "check.h"

#include <stdlib.h>
#include <time.h>

#define ROUNDS 40

static void measure(const char *what, const struct calendar_entry *entries, const struct zone *zone,
                    int64_t after)
{
    double best = 0;

    for (int round = 0; round < ROUNDS; round++) {
        struct timespec start;
        struct timespec end;
        int64_t next = 0;
        double us;

        (void)clock_gettime(CLOCK_MONOTONIC, &start);
        (void)calendar_next(entries, CALENDAR_ENTRIES_MAX, zone, after, &next);
        (void)clock_gettime(CLOCK_MONOTONIC, &end);
        us =
            (double)(end.tv_sec - start.tv_sec) * 1e6 + (double)(end.tv_nsec - start.tv_nsec) / 1e3;
        best = round == 0 || us < best ? us : best;
    }
    printf("%-64s %9.1f us\n", what, best);
}

static void fill(struct calendar_entry *entries, struct calendar_entry e)
{
    for (size_t i = 0; i < CALENDAR_ENTRIES_MAX; i++) {
        entries[i] = e;
    }
}

/* As many changes as a file can hold, all in the nine years, there and back. */
static struct zone *worst_zone(int64_t start, int64_t step)
{
    size_t n = 7200;
    struct change *changes = malloc(n * sizeof(*changes));
    struct made_file file = {.version = '2', .changes = changes, .nchanges = n};
    struct zone *zone;

    for (size_t i = 0; i < n; i++) {
        changes[i] = (struct change){start + (int64_t)i * step, i % 2 == 0 ? 93599 : -89999};
    }
    zone = make_zone(&file);
    free(changes);
    return zone;
}

/* Each week jumps over its Wednesday and comes back behind it. */
static struct zone *no_wednesdays(int64_t wednesday)
{
    struct change changes[2 * 480];
    const struct made_file file = {
        .version = '2', .first = -89999, .changes = changes, .nchanges = 2 * 480};

    for (int week = 0; week < 480; week++) {
        int64_t gap = wednesday + 89999 + week * INT64_C(7) * 86400;

        changes[2 * week] = (struct change){gap, 93599};
        changes[2 * week + 1] = (struct change){gap + 86400, -89999};
    }
    return make_zone(&file);
}

void run_cost(void)
{
    static struct calendar_entry entries[CALENDAR_ENTRIES_MAX];
    const struct calendar_entry leap_day = {0, 3, 29, -1, 2};
    const struct calendar_entry leap_day_hourly = {0, -1, 29, -1, 2};
    const struct calendar_entry never = {0, 3, 30, -1, 2};
    const struct calendar_entry never_hourly = {0, -1, 30, -1, 2};
    int64_t after = moment(2096, 3, 5, 12, 0, 0);
    struct zone *york = make_footer("EST5EDT,M3.2.0,M11.1.0");
    struct zone *quick = worst_zone(after, 1);
    struct zone *slow = worst_zone(after, 39000);
    struct zone *skips = no_wednesdays(moment(2096, 3, 7, 0, 0, 0));
    struct test_memory m;

    printf("512 entries, the best of %d calls:\n", ROUNDS);
    fill(entries, (struct calendar_entry){-1, -1, -1, -1, -1});
    measure("every minute, New York", entries, york, after);
    fill(entries, leap_day);
    measure("29 February 3:00, eight years away, UTC", entries, NULL, after);
    measure("29 February 3:00, eight years away, New York", entries, york, after);
    measure("29 February 3:00, a file with 7200 changes in two hours", entries, quick, after);
    measure("29 February 3:00, a file with 7200 changes in nine years", entries, slow, after);
    fill(entries, leap_day_hourly);
    measure("29 February each hour, eight years away, New York", entries, york, after);
    measure("29 February each hour, 7200 changes in two hours", entries, quick, after);
    measure("29 February each hour, 7200 changes in nine years", entries, slow, after);
    fill(entries, never);
    measure("30 February 3:00 (never), 7200 changes in nine years", entries, slow, after);
    fill(entries, never_hourly);
    measure("30 February each hour (never), 7200 changes in nine years", entries, slow, after);
    fill(entries, (struct calendar_entry){0, -1, -1, 3, -1});
    measure("Wednesdays each hour, in a file that jumps over them all", entries, skips, after);
    test_memory_init(&m);
    zone_free(&m.mem, skips);
    zone_free(&m.mem, york);
    zone_free(&m.mem, quick);
    zone_free(&m.mem, slow);
}
