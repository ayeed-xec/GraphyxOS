/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/* The bytes of TZif files and what they say about the offset. */

#include "check.h"

#include <stdlib.h>
#include <string.h>
#include <time.h>

static void drop(struct zone *zone)
{
    struct test_memory m;

    test_memory_init(&m);
    zone_free(&m.mem, zone);
}

static void offset_at(const char *footer, int64_t utc, int32_t want)
{
    struct zone *zone = make_footer(footer);
    int32_t got = zone_offset(zone, utc);

    if (got != want) {
        printf("%s at %lld\n", footer, (long long)utc);
    }
    CHECK_INT(got, want);
    drop(zone);
}

/* One second before the change and at it. */
static void change_at(const char *footer, int64_t utc, int32_t before, int32_t after)
{
    offset_at(footer, utc - 1, before);
    offset_at(footer, utc, after);
}

static void test_footers(void)
{
    static const char york[] = "EST5EDT,M3.2.0,M11.1.0";

    CHECK_INT(zone_offset(NULL, 0), 0);
    CHECK_INT(zone_offset(NULL, INT64_MIN), 0);
    offset_at("UTC0", 5, 0);
    offset_at("<+0545>-5:45", 5, 20700);
    offset_at("LMT-0:19:32", 5, 1172);
    offset_at("AAA+24:59:59", 5, -89999);
    offset_at("AAA-24:59:59", INT64_MAX, 89999);
    change_at(york, moment(2026, 3, 8, 7, 0, 0), -18000, -14400);
    change_at(york, moment(2026, 11, 1, 6, 0, 0), -14400, -18000);
    /* The rules go on for ever, in both directions, and 2400 is a leap year. */
    change_at(york, moment(2400, 3, 12, 7, 0, 0), -18000, -14400);
    change_at(york, moment(-2000, 3, 12, 7, 0, 0), -18000, -14400);
    /* The last Sunday of a month with five and with four. */
    change_at("CET-1CEST,M3.5.0,M10.5.0/3", moment(2026, 3, 29, 1, 0, 0), 3600, 7200);
    change_at("CET-1CEST,M2.5.0,M10.5.0/3", moment(2026, 2, 22, 1, 0, 0), 3600, 7200);
    change_at("CET-1CEST,M2.5.0,M10.5.0/3", moment(2032, 2, 29, 1, 0, 0), 3600, 7200);
    /* South of the equator the year starts in summer. */
    change_at("AEST-10AEDT,M10.1.0,M4.1.0/3", moment(2026, 4, 4, 16, 0, 0), 39600, 36000);
    offset_at("AEST-10AEDT,M10.1.0,M4.1.0/3", moment(2026, 1, 1, 0, 0, 0), 39600);
    change_at("<+1030>-10:30<+11>-11,M10.1.0,M4.1.0", moment(2026, 10, 3, 15, 30, 0), 37800, 39600);
    /* Dublin calls the winter time the other one. */
    change_at("IST-1GMT0,M10.5.0,M3.5.0/1", moment(2026, 3, 29, 1, 0, 0), 0, 3600);
    offset_at("IST-1GMT0,M10.5.0,M3.5.0/1", moment(2026, 12, 31, 23, 59, 59), 0);
    /* Hours before the day and long after it. */
    change_at("<-02>2<-01>,M3.5.0/-1,M10.5.0/0", moment(2026, 3, 29, 1, 0, 0), -7200, -3600);
    change_at("IST-2IDT,M3.4.4/26,M10.5.0", moment(2026, 3, 27, 0, 0, 0), 7200, 10800);
    change_at("AAA0BBB,M3.1.0/167,M10.1.0/-167:59:59", moment(2026, 3, 7, 23, 0, 0), 0, 3600);
    change_at("AAA0BBB,M3.1.0/167,M10.1.0/-167:59:59", moment(2026, 9, 26, 23, 0, 1), 3600, 0);
    /* Into another year than the rule's. */
    change_at("AAA0BBB,J1/-24,J100", moment(2025, 12, 31, 0, 0, 0), 0, 3600);
    change_at("AAA0BBB,J100,J365/48", moment(2027, 1, 2, 23, 0, 0) - 86400, 3600, 0);
    /* Jn does not count 29 February, n does and starts from 0. */
    change_at("AAA0BBB,J59/0,J300", moment(2024, 2, 28, 0, 0, 0), 0, 3600);
    change_at("AAA0BBB,J60/0,J300", moment(2024, 3, 1, 0, 0, 0), 0, 3600);
    change_at("AAA0BBB,J60/0,J300", moment(2026, 3, 1, 0, 0, 0), 0, 3600);
    change_at("AAA0BBB,59/0,J300", moment(2024, 2, 29, 0, 0, 0), 0, 3600);
    change_at("AAA0BBB,59/0,J300", moment(2026, 3, 1, 0, 0, 0), 0, 3600);
    change_at("AAA0BBB,0/0,J300", moment(2026, 1, 1, 0, 0, 0), 0, 3600);
    /* Daylight time all the year (RFC 9636, 3.3.1). */
    for (int64_t t = moment(2026, 12, 25, 0, 0, 0); t < moment(2027, 1, 8, 0, 0, 0); t += 1800) {
        offset_at("EST5EDT,0/0,J365/25", t, -14400);
        offset_at("XXX3EDT4,0/0,J365/23", t, -14400);
    }
}

static void bad_footer(const char *footer)
{
    const struct made_file file = {.version = '3', .footer = footer};
    struct test_memory m;
    unsigned char *bytes;
    size_t length = make_file(&file, &bytes);
    const char *why = NULL;
    struct zone *zone;

    test_memory_init(&m);
    zone = zone_parse(&m.mem, bytes, length, &why);
    if (zone != NULL) {
        printf("%s: taken\n", footer);
    }
    CHECK(zone == NULL && why != NULL && why != plist_no_memory);
    zone_free(&m.mem, zone);
    CHECK_INT(m.live, 0);
    free(bytes);
}

static void test_bad_footers(void)
{
    static const char *const bad[] = {
        "EST", "ES5", "5", "<EST5", "<ES>5", "<E T>5", "EST25", "EST5:60", "EST5:00:60", "EST+-5",
        /* no rule, one rule, and something behind the last */
        "EST5EDT", "EST5EDT,M3.2.0", "EST5EDT,M3.2.0,M11.1.0,", "EST5EDT,M3.2.0,M11.1.0 ",
        "EST5EDT,M0.2.0,M11.1.0", "EST5EDT,M13.2.0,M11.1.0", "EST5EDT,M3.0.0,M11.1.0",
        "EST5EDT,M3.6.0,M11.1.0", "EST5EDT,M3.2.7,M11.1.0", "EST5EDT,M3.2,M11.1.0", "EST5EDT,J0,J5",
        "EST5EDT,J366,J5", "EST5EDT,366,5", "EST5EDT,-1,5", "EST5EDT,M3.2.0/168,5",
        "EST5EDT,M3.2.0/,5", "EST5EDT,M3.2.0/99999999999,5", "EST5EDT4:,5,6", "EST99999999999"};

    for (size_t i = 0; i < sizeof(bad) / sizeof(bad[0]); i++) {
        bad_footer(bad[i]);
    }
}

static void test_changes(void)
{
    static const struct change changes[] = {{-1000, 100}, {1000, 200}, {2000, 300}};
    struct made_file file = {.version = '2', .first = 50, .changes = changes, .nchanges = 3};
    static const char versions[] = {0, '2', '3', '4'};

    for (size_t v = 0; v < sizeof(versions); v++) {
        for (int footer = 0; footer < 2; footer++) {
            struct zone *zone;

            file.version = versions[v];
            file.footer = footer ? "AAA-2" : NULL;
            zone = make_zone(&file);
            CHECK_INT(zone_offset(zone, INT64_MIN), 50);
            CHECK_INT(zone_offset(zone, -1001), 50);
            CHECK_INT(zone_offset(zone, -1000), 100);
            CHECK_INT(zone_offset(zone, 999), 100);
            CHECK_INT(zone_offset(zone, 1000), 200);
            CHECK_INT(zone_offset(zone, 1999), 200);
            CHECK_INT(zone_offset(zone, 2000), footer && file.version != 0 ? 7200 : 300);
            CHECK_INT(zone_offset(zone, INT64_MAX), footer && file.version != 0 ? 7200 : 300);
            drop(zone);
        }
    }
}

/* The clock has no leap seconds, so a time that counts two of them is two too late. */
static void test_leaps(void)
{
    static const struct leap leaps[] = {{1000, 1}, {5001, 2}, {9001, 1}};
    static const struct change changes[] = {{500, 60}, {3001, 120}, {7002, 180}, {20001, 240}};
    const struct made_file file = {
        .version = '4', .changes = changes, .nchanges = 4, .leaps = leaps, .nleaps = 3};
    struct zone *zone = make_zone(&file);

    for (int i = 0; i < 4; i++) {
        static const int64_t at[] = {500, 3000, 7000, 20000};

        CHECK_INT(zone_offset(zone, at[i] - 1), 60 * i);
        CHECK_INT(zone_offset(zone, at[i]), 60 * (i + 1));
    }
    drop(zone);
}

static void refuse(const unsigned char *bytes, size_t length, const char *what)
{
    unsigned char *copy = malloc(length != 0 ? length : 1);
    struct test_memory m;
    const char *why = NULL;
    struct zone *zone;

    /* To its size, so that the sanitizer sees a read behind the end. */
    memcpy(copy, bytes, length);
    test_memory_init(&m);
    zone = zone_parse(&m.mem, copy, length, &why);
    if (zone != NULL || why == NULL) {
        printf("%s: taken\n", what);
    }
    CHECK(zone == NULL && why != NULL);
    CHECK(zone_parse(&m.mem, copy, length, NULL) == NULL);
    CHECK_INT(m.live, 0);
    free(copy);
}

static void refuse_with(const unsigned char *bytes, size_t length, size_t at, unsigned char value,
                        const char *what)
{
    unsigned char *copy = malloc(length);

    memcpy(copy, bytes, length);
    copy[at] = value;
    refuse(copy, length, what);
    free(copy);
}

static void test_damaged(void)
{
    static const struct change changes[] = {{1000, 200}, {2000, 300}};
    static const struct change backwards[] = {{2000, 200}, {1000, 300}};
    static const struct change twice[] = {{2000, 200}, {2000, 300}};
    static const struct change early[] = {{100, 200}, {INT64_MAX, 300}};
    static const struct change wide[] = {{100, 93600}};
    static const struct leap less[] = {{50, -1}};
    static const struct leap disorder[] = {{50, 1}, {40, 2}};
    const struct made_file bad[] = {
        {.version = '2', .changes = backwards, .nchanges = 2},
        {.version = '2', .changes = twice, .nchanges = 2},
        {.version = '2', .changes = early, .nchanges = 2, .leaps = less, .nleaps = 1},
        {.version = '2', .changes = changes, .nchanges = 2, .leaps = disorder, .nleaps = 2},
        {.version = '2', .changes = wide, .nchanges = 1},
        {.version = '2', .first = -90000},
        {.version = '2', .first = INT32_MIN},
        {.version = '1'},
        {.version = '5'},
    };
    static const char versions[] = {0, '2'};

    for (size_t i = 0; i < sizeof(bad) / sizeof(bad[0]); i++) {
        unsigned char *bytes;
        size_t length = make_file(&bad[i], &bytes);

        refuse(bytes, length, "a bad file");
        free(bytes);
    }
    for (size_t v = 0; v < sizeof(versions); v++) {
        const struct made_file file = {
            .version = versions[v], .changes = changes, .nchanges = 2, .footer = "AAA0"};
        unsigned char *bytes;
        size_t length = make_file(&file, &bytes);
        size_t header = versions[v] == 0 ? 0 : 44 + 6 + 4;
        size_t width = versions[v] == 0 ? 4 : 8;

        for (size_t cut = 0; cut < length; cut++) {
            refuse(bytes, cut, "a file that is cut off");
        }
        for (size_t count = 20; count < 44; count += 4) {
            refuse_with(bytes, length, header + count, 0xff, "a huge count");
            refuse_with(bytes, length, header + count, 0x7f, "a huge count");
            refuse_with(bytes, length, count, 0x80, "a huge count");
        }
        refuse_with(bytes, length, header, 'X', "a bad magic");
        refuse_with(bytes, length, header + 39, 0, "no types");
        refuse_with(bytes, length, header + 44 + 2 * width, 3, "an unknown type");
        refuse_with(bytes, length, header + 44 + 2 * width + 2 + 4, 2, "a bad flag");
        refuse_with(bytes, length, header + 44 + 2 * width + 2 + 5, 4, "a name outside");
        free(bytes);
    }
    {
        unsigned char *bytes = calloc(CALENDAR_ZONE_BYTES_MAX + 1, 1);
        const struct made_file file = {.version = '2', .footer = "AAA0"};
        unsigned char *good;
        size_t length = make_file(&file, &good);

        memcpy(bytes, good, length);
        refuse(bytes, CALENDAR_ZONE_BYTES_MAX + 1, "a file that is too big");
        free(good);
        free(bytes);
    }
}

static void test_no_memory(void)
{
    const struct made_file file = {.version = '2', .footer = "AAA0"};
    struct zone *zone = NULL;
    struct test_memory m;
    unsigned char *bytes;
    size_t length = make_file(&file, &bytes);

    test_memory_init(&m);
    while (zone == NULL && m.fail_at < 10) {
        const char *why = NULL;

        m.requests = 0;
        m.fail_at++;
        zone = zone_parse(&m.mem, bytes, length, &why);
        CHECK(zone != NULL || why == plist_no_memory);
        CHECK_INT(m.live, zone != NULL);
    }
    CHECK(zone != NULL && m.fail_at > 1);
    zone_free(&m.mem, zone);
    zone_free(&m.mem, NULL);
    CHECK_INT(m.live, 0);
    free(bytes);
}

/* ---- against the C library ---- */

static void compare_offset(const char *name, const struct zone *zone, int64_t utc)
{
    time_t t = (time_t)utc;
    struct tm tm;
    int32_t got = zone_offset(zone, utc);

    checks++;
    if (localtime_r(&t, &tm) != NULL && tm.tm_gmtoff != got) {
        failures++;
        if (failures < 20) {
            printf("%s at %lld: %d, but the C library has %ld\n", name, (long long)utc, got,
                   tm.tm_gmtoff);
        }
    }
}

static void compare_zone(const char *name, const unsigned char *bytes, size_t length)
{
    static uint32_t seed = 0x10ca1u;
    const char *right = strstr(name, "/right/");
    struct test_memory m;
    const char *why = "";
    struct zone *zone;
    int64_t end = right != NULL ? moment(2026, 1, 1, 0, 0, 0) : moment(2600, 1, 1, 0, 0, 0);
    char path[1024];

    test_memory_init(&m);
    zone = zone_parse(&m.mem, bytes, length, &why);
    if (zone == NULL) {
        printf("%s: %s\n", name, why);
    }
    CHECK(zone != NULL);
    /*
     * The library counts leap seconds with these, so ask it about the zone without them.
     * They have no footer, and end where the next leap second is not known yet.
     */
    if (right != NULL) {
        (void)snprintf(path, sizeof(path), ":%.*s%s", (int)(right - name), name,
                       right + strlen("/right"));
    }
    else {
        (void)snprintf(path, sizeof(path), ":%s", name);
    }
    (void)setenv("TZ", path, 1);
    tzset();
    for (int i = 0; i < 150; i++) {
        int64_t low = test_between(&seed, moment(1840, 1, 1, 0, 0, 0), end);
        int64_t high = low + 200 * 86400;

        compare_offset(name, zone, low);
        if (zone_offset(zone, low) == zone_offset(zone, high)) {
            continue;
        }
        while (high - low > 1) {
            int64_t middle = low + (high - low) / 2;

            if (zone_offset(zone, middle) == zone_offset(zone, low)) {
                low = middle;
            }
            else {
                high = middle;
            }
        }
        compare_offset(name, zone, low);
        compare_offset(name, zone, high);
    }
    zone_free(&m.mem, zone);
    CHECK_INT(m.live, 0);
}

void run_zone_tests(void)
{
    size_t zones;

    test_footers();
    test_bad_footers();
    test_changes();
    test_leaps();
    test_damaged();
    test_no_memory();
    zones = system_zones(compare_zone);
    (void)unsetenv("TZ");
    printf("launchd_calendar: compared with the C library: %zu zones of the system\n", zones);
}
