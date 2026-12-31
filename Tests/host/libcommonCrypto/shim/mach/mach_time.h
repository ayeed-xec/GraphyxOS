/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/* What CCCalibratePBKDF() uses of Mach's clock, over the host's. */
#pragma once

#include <stdint.h>
#include <time.h>

struct mach_timebase_info {
    uint32_t numer;
    uint32_t denom;
};

static inline int mach_timebase_info(struct mach_timebase_info *info)
{
    info->numer = 1;
    info->denom = 1;
    return 0;
}

static inline uint64_t mach_absolute_time(void)
{
    struct timespec now;

    clock_gettime(CLOCK_MONOTONIC, &now);
    return (uint64_t)now.tv_sec * 1000000000u + (uint64_t)now.tv_nsec;
}
