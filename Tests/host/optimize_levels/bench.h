// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors
//
// Shared by the benches of Tests/host/optimize_levels: a clock, a generator of
// text that compresses like text, and the one line a bench prints.
#ifndef OPTIMIZE_LEVELS_BENCH_H
#define OPTIMIZE_LEVELS_BENCH_H

#include <stdint.h>
#include <stdio.h>
#include <time.h>

static inline uint64_t bench_now(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000000000u + (uint64_t)ts.tv_nsec;
}

/* The same bytes on every host: words of a small list, chosen by an LCG. */
static inline void bench_text(unsigned char *out, size_t size)
{
    static const char *const words[] = {"the",    "kernel", "maps",   "a",     "page",    "of",
                                        "memory", "and",    "copies", "bytes", "from",    "disk",
                                        "to",     "cache",  "before", "it",    "returns", "zero"};
    uint32_t state = 0x2545f491u;
    size_t at = 0;
    while (at < size) {
        state = state * 1664525u + 1013904223u;
        const char *word = words[(state >> 16) % (sizeof words / sizeof words[0])];
        while (*word != '\0' && at < size)
            out[at++] = (unsigned char)*word++;
        if (at < size)
            out[at++] = (state >> 28) == 0 ? '\n' : ' ';
    }
}

/* What the driver reads: the fastest of the repetitions, and a value that depends
 * on the result, so that the work cannot be left out. */
static inline void bench_report(uint64_t best_ns, uint64_t check)
{
    printf("ns %llu check %llu\n", (unsigned long long)best_ns, (unsigned long long)check);
}

#endif
