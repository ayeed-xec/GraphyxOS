/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#ifndef LAUNCHD_CHECK_H
#define LAUNCHD_CHECK_H

#include <stddef.h>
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

void run_hash_tests(void);
void run_log_tests(void);
void run_console_tests(void);
void run_map_tests(void);
void run_plist_tests(void);
void run_definition_tests(void);
void run_state_tests(void);
void run_runtime_tests(void);
void run_jobwire_tests(void);
void run_endpoint_tests(void);
void run_process_tests(void);
void run_manage_tests(void);
void run_model_tests(void);
void run_whole_tests(void);
void run_activity_tests(void);
void run_control_plain_tests(void);
void run_events_tests(void);
void run_events_input(const unsigned char *bytes, size_t length);

#endif
