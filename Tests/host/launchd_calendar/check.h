/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#ifndef CALENDAR_CHECK_H
#define CALENDAR_CHECK_H

#include "calendar.h"
#include "platform.h"

#include <stdio.h>

extern int checks;
extern int failures;

/* libFuzzer has to stop at a failure; the suite counts them. */
#ifdef CALENDAR_LIBFUZZER
#define CHECK_FAILED() __builtin_trap()
#else
#define CHECK_FAILED() (void)0
#endif

#define CHECK(cond)                                                                                \
    do {                                                                                           \
        checks++;                                                                                  \
        if (!(cond)) {                                                                             \
            failures++;                                                                            \
            printf("%s:%d: failed: %s\n", __FILE__, __LINE__, #cond);                              \
            CHECK_FAILED();                                                                        \
        }                                                                                          \
    } while (0)

#define CHECK_INT(got, want)                                                                       \
    do {                                                                                           \
        long long g_ = (long long)(got);                                                           \
        long long w_ = (long long)(want);                                                          \
        checks++;                                                                                  \
        if (g_ != w_) {                                                                            \
            failures++;                                                                            \
            printf("%s:%d: failed: %s = %lld, want %lld\n", __FILE__, __LINE__, #got, g_, w_);     \
            CHECK_FAILED();                                                                        \
        }                                                                                          \
    } while (0)

/* An allocator that counts what is live and can refuse the nth request. */
struct test_memory {
    struct alloc mem;
    long live;
    long requests;
    long fail_at; /* 1: the next one; 0: never */
};

void test_memory_init(struct test_memory *m);

/* A log that keeps its last line and counts them. */
struct test_log {
    struct log log;
    struct platform platform;
    char last[LOG_LINE_MAX + 1];
    int lines;
};

void test_log_init(struct test_log *t);

uint32_t test_random(uint32_t *seed);
/* low to high, both included. */
int64_t test_between(uint32_t *seed, int64_t low, int64_t high);

/* ---- TZif files made in memory (files.c) ---- */

struct change {
    int64_t time;
    int32_t offset;
};

struct leap {
    int64_t time;
    int32_t correction;
};

struct made_file {
    char version; /* 0, '2', '3' or '4' */
    int32_t first;
    const struct change *changes;
    size_t nchanges;
    const struct leap *leaps;
    size_t nleaps;
    const char *footer;
};

/* The length; the caller frees *bytes. */
size_t make_file(const struct made_file *file, unsigned char **bytes);
struct zone *make_zone(const struct made_file *file);
struct zone *make_footer(const char *footer);

/* The zones that the tests use without a file of the system. */
struct named_zone {
    const char *name;
    struct made_file file;
    int64_t around; /* a moment of interest */
};
extern const struct named_zone made_zones[];
extern const size_t made_zone_count;

unsigned char *file_read(const char *path, size_t *length);
/* Calls it for each zone of the system; 0 when there are none. */
size_t system_zones(void (*use)(const char *name, const unsigned char *bytes, size_t length));

/* ---- the slow model (model.c) ---- */

/* When local seconds are this date; the C library works it out. */
int64_t moment(int year, int month, int day, int hour, int minute, int second);
void model_window(const char *name, const struct zone *zone, int64_t from, int64_t to,
                  bool every_second, uint32_t *seed);

/* One input for both parsers (fuzz.c); any bytes will do. */
int LLVMFuzzerTestOneInput(const uint8_t *bytes, size_t length);

void run_parse_tests(void);
void run_zone_tests(void);
void run_next_tests(void);
void run_model_tests(void);
void run_fuzz_tests(void);
void run_cost(void);

#endif
