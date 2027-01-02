// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// Shared by the quartzcore suites: counting checks, comparing numbers, fixed random numbers.

#ifndef QUARTZCORE_CHECK_H
#define QUARTZCORE_CHECK_H

#include <math.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>

static unsigned long checks;
static unsigned long failures;

static inline void check_at(bool ok, const char *what, int line)
{
    checks++;
    if (ok)
        return;
    failures++;
    if (failures <= 20)
        printf("line %d: %s\n", line, what);
}

static inline void near_at(double got, double want, double off, const char *what, int line)
{
    bool ok = got == want || fabs(got - want) <= off;
    check_at(ok, what, line);
    if (!ok && failures <= 20)
        printf("    got %.17g, want %.17g\n", got, want);
}

#define CHECK(ok) check_at((ok), #ok, __LINE__)
#define NEAR(got, want, off) near_at((got), (want), (off), #got, __LINE__)

static uint64_t random_state = 0x9e3779b97f4a7c15u;

static inline uint64_t random_bits(void)
{
    random_state ^= random_state << 13;
    random_state ^= random_state >> 7;
    random_state ^= random_state << 17;
    return random_state;
}

static inline double random_in(double low, double high)
{
    return low + (high - low) * ((double)(random_bits() >> 11) / 9007199254740992.0);
}

static inline int finish(const char *name)
{
    printf("%s: %lu checks, %lu failed\n", name, checks, failures);
    return failures != 0;
}

#endif
