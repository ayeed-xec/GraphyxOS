/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/* The next due time, with dates that people looked up; model.c has the rest. */

#include "check.h"

static const struct calendar_entry every = {-1, -1, -1, -1, -1};

static struct calendar_entry at_time(int hour, int minute)
{
    struct calendar_entry e = every;

    e.hour = (int8_t)hour;
    e.minute = (int8_t)minute;
    return e;
}

/* The due times after `after`, one by one; 0 ends the list, and -1 is never. */
static void due(const struct calendar_entry *entries, size_t count, const struct zone *zone,
                int64_t after, const int64_t *want)
{
    for (; *want != 0; want++) {
        int64_t next = -1;
        bool found = calendar_next(entries, count, zone, after, &next);

        CHECK_INT(next, *want);
        CHECK(found == (*want != -1));
        after = next;
    }
}

#define DUE(entries, count, zone, after, ...)                                                      \
    due(entries, count, zone, after, (const int64_t[]){__VA_ARGS__, 0})

static void drop(struct zone *zone)
{
    struct test_memory m;

    test_memory_init(&m);
    zone_free(&m.mem, zone);
}

static void test_fields(void)
{
    struct calendar_entry e = every;
    int64_t now = moment(2026, 9, 28, 10, 20, 30); /* a Monday */

    DUE(&e, 1, NULL, now, moment(2026, 9, 28, 10, 21, 0), moment(2026, 9, 28, 10, 22, 0));
    DUE(&e, 1, NULL, moment(2026, 12, 31, 23, 59, 0), moment(2027, 1, 1, 0, 0, 0));
    e.minute = 15;
    DUE(&e, 1, NULL, now, moment(2026, 9, 28, 11, 15, 0), moment(2026, 9, 28, 12, 15, 0));
    DUE(&e, 1, NULL, moment(2026, 9, 28, 23, 15, 0), moment(2026, 9, 29, 0, 15, 0));
    e = at_time(10, 20);
    DUE(&e, 1, NULL, now, moment(2026, 9, 29, 10, 20, 0));
    DUE(&e, 1, NULL, now - 31, moment(2026, 9, 28, 10, 20, 0));
    DUE(&e, 1, NULL, now - 30, moment(2026, 9, 29, 10, 20, 0));
    e = at_time(10, -1);
    DUE(&e, 1, NULL, moment(2026, 9, 28, 10, 58, 0), moment(2026, 9, 28, 10, 59, 0),
        moment(2026, 9, 29, 10, 0, 0));
    /* Either the 1st or a Friday. */
    e = at_time(0, 0);
    e.day = 1;
    e.weekday = 5;
    DUE(&e, 1, NULL, now, moment(2026, 10, 1, 0, 0, 0), moment(2026, 10, 2, 0, 0, 0),
        moment(2026, 10, 9, 0, 0, 0));
    e.month = 4;
    e.day = 31;
    DUE(&e, 1, NULL, now, moment(2027, 4, 2, 0, 0, 0));
    e.weekday = -1;
    DUE(&e, 1, NULL, now, -1);
    e.month = -1;
    DUE(&e, 1, NULL, now, moment(2026, 10, 31, 0, 0, 0), moment(2026, 12, 31, 0, 0, 0));
    e.month = 2;
    e.day = 29;
    DUE(&e, 1, NULL, now, moment(2028, 2, 29, 0, 0, 0), moment(2032, 2, 29, 0, 0, 0));
    DUE(&e, 1, NULL, moment(2096, 2, 29, 0, 0, 0), moment(2104, 2, 29, 0, 0, 0));
    DUE(&e, 1, NULL, moment(1896, 2, 29, 0, 0, 0), moment(1904, 2, 29, 0, 0, 0));
    CHECK(!calendar_next(&e, 0, NULL, now, &now));
    CHECK(!calendar_next(NULL, 0, NULL, now, &now));
    {
        /* The same moment for two of them is one. */
        const struct calendar_entry two[] = {at_time(5, 0), at_time(5, 0), at_time(-1, 0)};

        DUE(two, 3, NULL, moment(2026, 9, 28, 4, 30, 0), moment(2026, 9, 28, 5, 0, 0),
            moment(2026, 9, 28, 6, 0, 0));
    }
}

static void test_gap(void)
{
    struct zone *york = make_footer("EST5EDT,M3.2.0,M11.1.0");
    struct zone *lord_howe = make_footer("<+1030>-10:30<+11>-11,M10.1.0,M4.1.0");
    struct zone *samoa = make_zone(&made_zones[8].file);
    int64_t gap = moment(2026, 3, 8, 7, 0, 0); /* 2:00 becomes 3:00 */
    struct calendar_entry e = at_time(2, 30);

    DUE(&e, 1, york, gap - 86400, gap - 86400 + 1800, gap, gap + 23 * 3600 + 1800);
    DUE(&e, 1, york, gap - 1, gap);
    e = at_time(2, -1);
    DUE(&e, 1, york, gap - 60, gap, gap + 23 * 3600);
    e = at_time(3, 0);
    DUE(&e, 1, york, gap - 60, gap, gap + 86400);
    /* On that day only. */
    e = at_time(2, 30);
    e.day = 8;
    e.month = 3;
    DUE(&e, 1, york, gap - 60, gap, moment(2027, 3, 8, 7, 30, 0));
    /* Every hour, which has no 2:30. */
    e = at_time(-1, 30);
    DUE(&e, 1, york, gap - 3600, gap - 1800, gap + 1800);
    {
        const struct calendar_entry several[] = {at_time(2, 0), at_time(2, 59), at_time(-1, 0)};

        DUE(several, 3, york, gap - 60, gap, gap + 3600);
    }
    /* 2:00 becomes 2:30. */
    gap = moment(2026, 10, 3, 15, 30, 0);
    e = at_time(2, 15);
    DUE(&e, 1, lord_howe, gap - 60, gap, gap + 86400 - 900);
    e = at_time(2, 45);
    DUE(&e, 1, lord_howe, gap - 60, gap + 900);
    e = at_time(-1, 15);
    DUE(&e, 1, lord_howe, gap - 2700, gap + 2700);
    /* No 30 December: its job is due when the 31st starts, and those of the 31st then too. */
    gap = moment(2011, 12, 30, 10, 0, 0);
    e = at_time(5, 0);
    DUE(&e, 1, samoa, gap - 86400, gap - 86400 + 5 * 3600, gap, gap + 5 * 3600);
    e.day = 30;
    DUE(&e, 1, samoa, gap - 1, gap, moment(2012, 1, 29, 15, 0, 0));
    e = every;
    e.day = 30;
    DUE(&e, 1, samoa, gap - 1, moment(2012, 1, 29, 10, 0, 0));
    /* Also when that day was still far away. */
    DUE(&e, 1, samoa, gap - 10 * 86400, moment(2012, 1, 29, 10, 0, 0));
    drop(york);
    drop(lord_howe);
    drop(samoa);
}

static void test_twice(void)
{
    struct zone *york = make_footer("EST5EDT,M3.2.0,M11.1.0");
    struct zone *lord_howe = make_footer("<+1030>-10:30<+11>-11,M10.1.0,M4.1.0");
    int64_t back = moment(2026, 11, 1, 6, 0, 0); /* 2:00 becomes 1:00 */
    struct calendar_entry e = at_time(1, 30);

    DUE(&e, 1, york, back - 7200, back - 1800, back + 86400 + 1800);
    DUE(&e, 1, york, back, back + 86400 + 1800);
    e = at_time(1, -1);
    DUE(&e, 1, york, back - 120, back - 60, back + 86400);
    e = at_time(-1, 30);
    DUE(&e, 1, york, back - 3600, back - 1800, back + 1800, back + 5400);
    DUE(&every, 1, york, back - 60, back, back + 60);
    e = at_time(2, 0);
    DUE(&e, 1, york, back - 60, back + 3600);
    /* 2:00 becomes 1:30. */
    back = moment(2026, 4, 4, 15, 0, 0);
    e = at_time(1, 45);
    DUE(&e, 1, lord_howe, back - 3600, back - 900, back + 86400 + 900);
    e = at_time(1, 15);
    DUE(&e, 1, lord_howe, back - 1800, back + 86400 - 900);
    e = at_time(-1, 45);
    DUE(&e, 1, lord_howe, back - 1800, back - 900, back + 900, back + 4500);
    drop(york);
    drop(lord_howe);
}

static void test_ends(void)
{
    static const int64_t ends[] = {
        INT64_MIN,         INT64_MIN + 1, INT64_MIN / 2 - 1, INT64_MIN / 2,      INT64_MIN / 2 + 1,
        INT64_MAX / 2 - 1, INT64_MAX / 2, INT64_MAX / 2 + 1, INT64_MAX - 100000, INT64_MAX - 1,
        INT64_MAX,         INT32_MIN,     (int64_t)INT32_MAX};

    for (size_t z = 0; z < made_zone_count; z++) {
        struct zone *zone = make_zone(&made_zones[z].file);

        for (size_t i = 0; i < sizeof(ends) / sizeof(ends[0]); i++) {
            const struct calendar_entry entries[] = {at_time(3, 5), every};
            int64_t next = 0;
            bool clock = ends[i] >= INT64_MIN / 2 && ends[i] <= INT64_MAX / 2;

            CHECK(zone_offset(zone, ends[i]) >= -89999);
            CHECK(calendar_next(&entries[1], 1, zone, ends[i], &next) == clock);
            CHECK(!clock || (next > ends[i] && next <= ends[i] + 60));
            CHECK(calendar_next(&entries[0], 1, zone, ends[i], &next) == clock);
            CHECK(!clock || (next > ends[i] && next <= ends[i] + 2 * 86400));
        }
        drop(zone);
    }
}

void run_next_tests(void)
{
    test_fields();
    test_gap();
    test_twice();
    test_ends();
}
