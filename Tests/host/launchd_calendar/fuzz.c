/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * Any bytes as a zone, and as a property list with calendar entries. The suite runs it with
 * real files, made ones and random bytes, all of them damaged by a seeded generator. With
 * libFuzzer:
 *   clang -g -O1 -fsanitize=fuzzer,address,undefined -DCALENDAR_LIBFUZZER \
 *     -IServices/launchd/src Tests/host/launchd_calendar/{check,files,fuzz}.c \
 *     Services/launchd/src/{calendar,plist,log}.c -o <new directory>/fuzz
 */

#include "check.h"

#include <errno.h>
#include <stdlib.h>
#include <string.h>

static uint64_t hash(const uint8_t *bytes, size_t length)
{
    uint64_t h = UINT64_C(14695981039346656037);

    for (size_t i = 0; i < length; i++) {
        h = (h ^ bytes[i]) * UINT64_C(1099511628211);
    }
    return h;
}

static void random_entries(struct calendar_entry *entries, size_t count, uint32_t *seed)
{
    for (size_t i = 0; i < count; i++) {
        uint32_t r = test_random(seed);

        entries[i] = (struct calendar_entry){
            .minute = (int8_t)(r & 1 ? (int)(r >> 8) % 60 : -1),
            .hour = (int8_t)(r & 2 ? (int)(r >> 12) % 24 : -1),
            .day = (int8_t)(r & 4 ? 1 + (int)(r >> 16) % 31 : -1),
            .weekday = (int8_t)(r & 8 ? (int)(r >> 20) % 7 : -1),
            .month = (int8_t)(r & 16 ? 1 + (int)(r >> 24) % 12 : -1),
        };
    }
}

static void use_zone(const struct zone *zone, const uint8_t *bytes, size_t length, uint32_t *seed)
{
    struct calendar_entry entries[4];

    for (int i = 0; i < 12; i++) {
        int64_t at = (int64_t)((uint64_t)test_random(seed) << 32 | test_random(seed));
        size_t count = 1 + test_random(seed) % 4;
        int64_t next = 0;
        int32_t offset;

        if (i % 3 == 1) {
            at = test_between(seed, -(INT64_C(1) << 32), INT64_C(1) << 32);
        }
        else if (i % 3 == 2 && length >= 8) {
            /* Often one of the times in the file. */
            memcpy(&at, bytes + test_random(seed) % (length - 7), 8);
            at = (int64_t)__builtin_bswap64((uint64_t)at);
        }
        offset = zone_offset(zone, at);
        CHECK(offset >= -89999 && offset <= 93599);
        random_entries(entries, count, seed);
        if (calendar_next(entries, count, zone, at, &next)) {
            int64_t again = 0;

            CHECK(next > at && next - at <= INT64_C(9) * 366 * 86400);
            /* Nothing is due between the two. */
            CHECK(calendar_next(entries, count, zone, next - 1, &again) && again == next);
        }
    }
}

static void fuzz_zone(const uint8_t *bytes, size_t length)
{
    uint32_t seed = (uint32_t)hash(bytes, length) | 1;
    struct test_memory m;
    const char *why = NULL;
    struct zone *zone;

    test_memory_init(&m);
    zone = zone_parse(&m.mem, bytes, length, &why);
    CHECK((zone == NULL) == (why != NULL));
    if (zone != NULL) {
        use_zone(zone, bytes, length, &seed);
    }
    zone_free(&m.mem, zone);
    CHECK_INT(m.live, 0);
}

static void fuzz_entries(const uint8_t *bytes, size_t length)
{
    struct test_memory m;
    struct test_log log;
    struct plist *plist;
    struct calendar_entry *entries = NULL;
    size_t count = 0;

    test_memory_init(&m);
    test_log_init(&log);
    plist = plist_parse(&m.mem, bytes, length, NULL);
    if (plist == NULL) {
        return;
    }
    CHECK_INT(calendar_parse(&m.mem, &log.log, "fuzz", plist, &entries, &count), 0);
    CHECK(count <= CALENDAR_ENTRIES_MAX && (entries != NULL) == (count != 0));
    for (size_t i = 0; i < count; i++) {
        const struct calendar_entry *e = &entries[i];
        int64_t next;

        CHECK(e->minute >= -1 && e->minute <= 59 && e->hour >= -1 && e->hour <= 23);
        CHECK(e->day >= -1 && e->day <= 31 && e->day != 0);
        CHECK(e->weekday >= -1 && e->weekday <= 6);
        CHECK(e->month >= -1 && e->month <= 12 && e->month != 0);
        /* What was kept is due some time. */
        CHECK(calendar_next(e, 1, NULL, 1790000000, &next));
    }
    m.mem.free(m.mem.ctx, entries);
    plist_free(&m.mem, plist);
    CHECK_INT(m.live, 0);
}

int LLVMFuzzerTestOneInput(const uint8_t *bytes, size_t length)
{
    fuzz_zone(bytes, length);
    fuzz_entries(bytes, length);
    return 0;
}

#ifndef CALENDAR_LIBFUZZER
static uint32_t fuzz_seed = 0xfeedbeefu;

/* A copy that ends where the bytes end, with a few of them changed. */
static void damaged(const unsigned char *bytes, size_t length, int rounds)
{
    static const uint8_t likely[] = {0, 1, 2, 0x7f, 0x80, 0xff, '\n', ',', '/', '-', '9'};

    for (int round = 0; round < rounds; round++) {
        size_t size =
            test_random(&fuzz_seed) % 8 == 0 ? test_random(&fuzz_seed) % (length + 1) : length;
        uint8_t *copy = malloc(size != 0 ? size : 1);

        memcpy(copy, bytes, size);
        for (uint32_t n = test_random(&fuzz_seed) % 6; n > 0 && size > 0; n--) {
            uint32_t r = test_random(&fuzz_seed);
            size_t at = test_random(&fuzz_seed) % size;

            /* The header and the footer are small, and most of the logic is there. */
            if (r % 4 == 0 && size > 60) {
                at = r % 8 == 0 ? at % 60 : size - 1 - at % 60;
            }
            copy[at] = r & 0x100 ? likely[(r >> 9) % sizeof(likely)] : (uint8_t)(r >> 16);
        }
        LLVMFuzzerTestOneInput(copy, size);
        free(copy);
    }
}

static void damaged_zone(const char *name, const unsigned char *bytes, size_t length)
{
    (void)name;
    damaged(bytes, length, 40);
}

static void random_changes(void)
{
    struct change changes[200];
    struct made_file file = {.version = '3', .changes = changes, .footer = "AAA0BBB,M3.2.0,J200"};
    int64_t time = 1700000000;
    unsigned char *bytes;
    size_t length;

    file.nchanges = test_random(&fuzz_seed) % 200;
    for (size_t i = 0; i < file.nchanges; i++) {
        time += test_between(&fuzz_seed, 1, test_random(&fuzz_seed) % 4 == 0 ? 90000 : 4000);
        changes[i].time = time;
        changes[i].offset = (int32_t)test_between(&fuzz_seed, -24, 25) * 3600;
        changes[i].offset += test_random(&fuzz_seed) % 4 == 0 ? 1234 : 0;
    }
    length = make_file(&file, &bytes);
    LLVMFuzzerTestOneInput(bytes, length);
    if (file.nchanges > 0) {
        struct zone *zone = make_zone(&file);
        struct test_memory m;

        test_memory_init(&m);
        model_window("random changes", zone, changes[0].time - 3600, changes[0].time + 40000, true,
                     &fuzz_seed);
        zone_free(&m.mem, zone);
    }
    free(bytes);
}

void run_fuzz_tests(void)
{
    static const char *const keys[] = {"Minute", "Hour", "Day", "Weekday", "Month", "Other"};
    size_t zones;

    for (size_t i = 0; i < made_zone_count; i++) {
        unsigned char *bytes;
        size_t length = make_file(&made_zones[i].file, &bytes);

        damaged(bytes, length, 800);
        free(bytes);
    }
    for (int i = 0; i < 60; i++) {
        random_changes();
    }
    for (int i = 0; i < 4000; i++) {
        char text[2000] = "<plist><array>";
        size_t length = strlen(text);

        for (uint32_t n = test_random(&fuzz_seed) % 5; n > 0; n--) {
            length += (size_t)snprintf(text + length, sizeof(text) - length, "<dict>");
            for (size_t k = test_random(&fuzz_seed) % 6; k < 6; k++) {
                length += (size_t)snprintf(text + length, sizeof(text) - length,
                                           "<key>%s</key><integer>%d</integer>", keys[k],
                                           (int)(test_random(&fuzz_seed) % (k == 0 ? 63 : 14)) - 1);
            }
            length += (size_t)snprintf(text + length, sizeof(text) - length, "</dict>");
        }
        length += (size_t)snprintf(text + length, sizeof(text) - length, "</array></plist>");
        LLVMFuzzerTestOneInput((const uint8_t *)text, length);
        damaged((const unsigned char *)text, length, 1);
    }
    for (int i = 0; i < 20000; i++) {
        uint8_t bytes[300];
        size_t length = test_random(&fuzz_seed) % sizeof(bytes);

        for (size_t k = 0; k < length; k++) {
            bytes[k] = (uint8_t)test_random(&fuzz_seed);
        }
        if (i % 2 == 0) {
            /* Far enough to be looked at: small counts behind the right start. */
            memset(bytes, 0, 44);
            memcpy(bytes, "TZif", 4);
            for (size_t k = 23; k < 44; k += 4) {
                bytes[k] = (uint8_t)(test_random(&fuzz_seed) % 4);
            }
        }
        LLVMFuzzerTestOneInput(bytes, length);
    }
    zones = system_zones(damaged_zone);
    printf("launchd_calendar: fuzzed: %zu zones of the system\n", zones);
}
#endif
