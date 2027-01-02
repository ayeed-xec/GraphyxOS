/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#ifndef SHUTDOWN_CHECK_H
#define SHUTDOWN_CHECK_H

#include <stdint.h>
#include <stdio.h>

static long checks;
static long failures;

/* A loop that goes wrong says so a few times, not a million. */
#define REPORT(...)                                                                                \
    do {                                                                                           \
        if (failures++ < 20) {                                                                     \
            printf("%s:%d: failed: ", __FILE__, __LINE__);                                         \
            printf(__VA_ARGS__);                                                                   \
            printf("\n");                                                                          \
        }                                                                                          \
    } while (0)

#define CHECK(cond)                                                                                \
    do {                                                                                           \
        checks++;                                                                                  \
        if (!(cond)) {                                                                             \
            REPORT("%s", #cond);                                                                   \
        }                                                                                          \
    } while (0)

#define CHECK_INT(got, want)                                                                       \
    do {                                                                                           \
        long long g_ = (long long)(got);                                                           \
        long long w_ = (long long)(want);                                                          \
        checks++;                                                                                  \
        if (g_ != w_) {                                                                            \
            REPORT("%s = %lld, want %lld", #got, g_, w_);                                          \
        }                                                                                          \
    } while (0)

/* xorshift64*: the same numbers in every run. */
static uint64_t random_state = 88172645463325252u;

static uint32_t random_below(uint32_t limit)
{
    random_state ^= random_state >> 12;
    random_state ^= random_state << 25;
    random_state ^= random_state >> 27;
    return (uint32_t)((random_state * 2685821657736338717u) >> 32) % limit;
}

#endif
