// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors
//
// Darwin's clock_gettime_nsec_np() for Tests/host/apfs_bench/bench.c on a host
// without it.
#ifndef OPTIMIZE_LEVELS_APFS_CLOCK_H
#define OPTIMIZE_LEVELS_APFS_CLOCK_H

#include <stdint.h>
#include <time.h>

#ifndef CLOCK_UPTIME_RAW
#define CLOCK_UPTIME_RAW CLOCK_MONOTONIC
static inline uint64_t clock_gettime_nsec_np(clockid_t clock)
{
    struct timespec ts;
    clock_gettime(clock, &ts);
    return (uint64_t)ts.tv_sec * 1000000000u + (uint64_t)ts.tv_nsec;
}
#endif

#endif
