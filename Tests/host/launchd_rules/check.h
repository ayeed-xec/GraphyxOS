/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#ifndef RULES_CHECK_H
#define RULES_CHECK_H

#include "launchd.h"
#include "platform.h"

#include <stdio.h>

extern int checks;
extern int failures;

#define CHECK(cond)                                                                                \
    do {                                                                                           \
        checks++;                                                                                  \
        if (!(cond)) {                                                                             \
            failures++;                                                                            \
            printf("%s:%d: failed: %s\n", __FILE__, __LINE__, #cond);                              \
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

/* One input for all three parsers and stores (fuzz.c); any bytes will do. */
int LLVMFuzzerTestOneInput(const uint8_t *bytes, size_t length);

void run_target_tests(void);
void run_access_tests(void);
void run_session_tests(void);
void run_environment_tests(void);
void run_fuzz_tests(void);

#endif
