/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/* StartCalendarInterval in a property list. */

#include "check.h"

#include <errno.h>
#include <stdlib.h>
#include <string.h>

struct parsed {
    struct calendar_entry *entries;
    size_t count;
    int lines;
    char last[LOG_LINE_MAX + 1];
};

static void parse(const char *body, struct parsed *p)
{
    static const char head[] = "<plist version=\"1.0\">";
    static const char tail[] = "</plist>";
    size_t size = strlen(body) + sizeof(head) + sizeof(tail);
    char *text = malloc(size);
    struct test_memory m;
    struct test_log log;
    struct plist *plist;
    const char *why = NULL;

    test_memory_init(&m);
    test_log_init(&log);
    (void)snprintf(text, size, "%s%s%s", head, body, tail);
    plist = plist_parse(&m.mem, (const unsigned char *)text, strlen(text), &why);
    CHECK(plist != NULL);
    CHECK_INT(calendar_parse(&m.mem, &log.log, "com.example", plist, &p->entries, &p->count), 0);
    plist_free(&m.mem, plist);
    /* One block, and only when there are entries. */
    CHECK_INT(m.live, p->count != 0);
    CHECK((p->entries != NULL) == (p->count != 0));
    p->lines = log.lines;
    memcpy(p->last, log.last, sizeof(p->last));
    free(text);
}

static void check_entry(const struct calendar_entry *e, int minute, int hour, int day, int weekday,
                        int month)
{
    CHECK_INT(e->minute, minute);
    CHECK_INT(e->hour, hour);
    CHECK_INT(e->day, day);
    CHECK_INT(e->weekday, weekday);
    CHECK_INT(e->month, month);
}

#define PAIR(key, value) "<key>" key "</key>" value
#define INT(key, value) PAIR(key, "<integer>" #value "</integer>")

static void expect_one(const char *body, int minute, int hour, int day, int weekday, int month)
{
    struct parsed p;

    parse(body, &p);
    CHECK_INT(p.count, 1);
    CHECK_INT(p.lines, 0);
    if (p.count == 1) {
        check_entry(p.entries, minute, hour, day, weekday, month);
    }
    free(p.entries);
}

static void expect_none(const char *body, const char *logged)
{
    struct parsed p;

    parse(body, &p);
    CHECK_INT(p.count, 0);
    CHECK_INT(p.lines, 1);
    if (strstr(p.last, logged) == NULL || strstr(p.last, "com.example: ") == NULL) {
        printf("%s: logged %s\n", body, p.last);
        CHECK(false);
    }
    free(p.entries);
}

static void test_values(void)
{
    struct parsed p;

    expect_one("<dict/>", -1, -1, -1, -1, -1);
    expect_one("<dict>" INT("Minute", 0) INT("Hour", 0) "</dict>", 0, 0, -1, -1, -1);
    expect_one("<dict>" INT("Minute", 59) INT("Hour", 23) INT("Day", 31) INT("Weekday", 6)
                   INT("Month", 12) "</dict>",
               59, 23, 31, 6, 12);
    expect_one("<dict>" INT("Weekday", 0) "</dict>", -1, -1, -1, 0, -1);
    expect_one("<dict>" INT("Weekday", 7) "</dict>", -1, -1, -1, 0, -1);
    expect_one("<array><dict>" INT("Hour", 3) "</dict></array>", -1, 3, -1, -1, -1);

    expect_none("<dict>" INT("Minute", 60) "</dict>", "Minute 60");
    expect_none("<dict>" INT("Minute", -1) "</dict>", "Minute -1");
    expect_none("<dict>" INT("Hour", 24) "</dict>", "Hour 24");
    expect_none("<dict>" INT("Day", 0) "</dict>", "Day 0");
    expect_none("<dict>" INT("Day", 32) "</dict>", "Day 32");
    expect_none("<dict>" INT("Weekday", 8) "</dict>", "Weekday 8");
    expect_none("<dict>" INT("Month", 0) "</dict>", "Month 0");
    expect_none("<dict>" INT("Month", 13) "</dict>", "Month 13");
    /* 256 more than a good value, for one who stores it before looking. */
    expect_none("<dict>" INT("Hour", 259) "</dict>", "Hour 259");
    expect_none("<dict>" INT("Hour", 9223372036854775807) "</dict>", "Hour 9223372036854775807");
    expect_none("<dict>" INT("Minute", 0) PAIR("Hour", "<string>3</string>") "</dict>", "Hour");
    expect_none("<dict>" PAIR("Hour", "<true/>") "</dict>", "Hour");
    expect_none("<dict>" PAIR("Hour", "<real>3.0</real>") "</dict>", "Hour");
    expect_none("<integer>3</integer>", "not a dictionary or an array");
    expect_none("<array><string>x</string></array>", "not a dictionary");
    expect_none("<array><array/></array>", "not a dictionary");

    parse("<array/>", &p);
    CHECK_INT(p.count, 0);
    CHECK_INT(p.lines, 0);

    /* A key that nobody knows changes nothing. */
    parse("<dict>" INT("Hour", 3) INT("Second", 5) "</dict>", &p);
    CHECK_INT(p.count, 1);
    CHECK_INT(p.lines, 1);
    CHECK(strstr(p.last, "Second") != NULL);
    free(p.entries);
}

static void test_never(void)
{
    struct parsed p;

    expect_none("<dict>" INT("Day", 31) INT("Month", 4) "</dict>", "month 4 has no day 31");
    expect_none("<dict>" INT("Day", 30) INT("Month", 2) "</dict>", "month 2 has no day 30");
    expect_one("<dict>" INT("Day", 29) INT("Month", 2) "</dict>", -1, -1, 29, -1, 2);
    expect_one("<dict>" INT("Day", 31) INT("Month", 12) "</dict>", -1, -1, 31, -1, 12);
    expect_one("<dict>" INT("Day", 31) "</dict>", -1, -1, 31, -1, -1);
    /* The Mondays of April are enough. */
    expect_one("<dict>" INT("Day", 31) INT("Month", 4) INT("Weekday", 1) "</dict>", -1, -1, 31, 1,
               4);

    parse("<array><dict>" INT("Hour", 1) "</dict><dict>" INT("Day", 31)
              INT("Month", 6) "</dict><true/><dict>" INT("Hour", 2) "</dict></array>",
          &p);
    CHECK_INT(p.count, 2);
    CHECK_INT(p.lines, 2);
    if (p.count == 2) {
        check_entry(&p.entries[0], -1, 1, -1, -1, -1);
        check_entry(&p.entries[1], -1, 2, -1, -1, -1);
    }
    free(p.entries);
}

static void test_many(void)
{
    static const char one[] = "<dict>" INT("Hour", 3) "</dict>";

    for (size_t n = CALENDAR_ENTRIES_MAX - 1; n <= CALENDAR_ENTRIES_MAX + 2; n++) {
        char *body = malloc(n * sizeof(one) + 32);
        size_t length = 0;
        struct parsed p;

        memcpy(body, "<array>", 7);
        length = 7;
        for (size_t i = 0; i < n; i++) {
            memcpy(body + length, one, sizeof(one) - 1);
            length += sizeof(one) - 1;
        }
        memcpy(body + length, "</array>", 9);
        parse(body, &p);
        CHECK_INT(p.count, n < CALENDAR_ENTRIES_MAX ? n : CALENDAR_ENTRIES_MAX);
        CHECK_INT(p.lines, n > CALENDAR_ENTRIES_MAX);
        free(p.entries);
        free(body);
    }
}

static void test_no_memory(void)
{
    struct plist hour = {.type = PLIST_INTEGER, .u.integer = 3};
    struct plist *values[] = {&hour};
    char name[] = "Hour";
    char *keys[] = {name};
    const struct plist dict = {.type = PLIST_DICT, .u.dict = {keys, values, 1}};
    struct test_memory m;
    struct test_log log;
    int error;

    test_memory_init(&m);
    test_log_init(&log);
    do {
        struct calendar_entry *entries = (struct calendar_entry *)&m;
        size_t count = 77;

        m.requests = 0;
        m.fail_at++;
        error = calendar_parse(&m.mem, &log.log, "com.example", &dict, &entries, &count);
        CHECK(error == 0 || error == ENOMEM);
        CHECK((entries != NULL) == (error == 0));
        CHECK_INT(count, error == 0);
        if (error == 0) {
            m.mem.free(m.mem.ctx, entries);
        }
        CHECK_INT(m.live, 0);
    } while (error != 0 && m.fail_at < 10);
    CHECK_INT(error, 0);
    CHECK(m.fail_at > 1);
}

void run_parse_tests(void)
{
    test_values();
    test_never();
    test_many();
    test_no_memory();
}
