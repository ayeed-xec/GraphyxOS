/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#ifndef LAUNCHD_STATE_CHECK_H
#define LAUNCHD_STATE_CHECK_H

#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

extern int checks;
extern int failures;

#define CHECK(cond)                                                                                \
    do {                                                                                           \
        checks++;                                                                                  \
        if (!(cond)) {                                                                             \
            check_failed(__FILE__, __LINE__, #cond);                                               \
        }                                                                                          \
    } while (0)

#define CHECK_INT(got, want)                                                                       \
    do {                                                                                           \
        long long g_ = (long long)(got);                                                           \
        long long w_ = (long long)(want);                                                          \
        checks++;                                                                                  \
        if (g_ != w_) {                                                                            \
            check_failed(__FILE__, __LINE__, #got);                                                \
            if (failures <= FAILURES_SHOWN) {                                                      \
                printf("    is %lld, want %lld\n", g_, w_);                                        \
            }                                                                                      \
        }                                                                                          \
    } while (0)

#define FAILURES_SHOWN 40

void check_failed(const char *file, int line, const char *what);
uint32_t next_random(uint32_t *seed);

void run_overrides_tests(void);
/* Loads the bytes, writes the set, loads that again: the two sets have to be equal. */
void overrides_round_trip(const unsigned char *bytes, size_t length);
void run_file_tests(void);
/* program is launchd_state built for the directory parent. */
void run_program_tests(const char *program, const char *parent);

#endif
