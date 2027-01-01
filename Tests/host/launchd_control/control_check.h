/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#ifndef LAUNCHD_CONTROL_CHECK_H
#define LAUNCHD_CONTROL_CHECK_H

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

void run_wire_tests(void);
void run_request_tests(void);
void run_waiting_tests(void);
/* Writes one file for each valid request, for libFuzzer to start from. */
void write_seeds(const char *directory);

#endif
