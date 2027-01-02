/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#ifndef LAUNCHD_WATCH_CHECK_H
#define LAUNCHD_WATCH_CHECK_H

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

void run_paths_tests(void); /* watch_paths.c on the file system of files.c */
void run_model_tests(void); /* the same, with changes between any two of its steps */
void run_side_tests(void);  /* watch.c */
void run_both_tests(void);  /* the two together */
/* program is launchd_watch, parent an empty directory for its files. */
void run_program_tests(const char *program, const char *parent);

#endif
