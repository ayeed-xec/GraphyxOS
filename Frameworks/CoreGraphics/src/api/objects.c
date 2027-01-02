// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

#include "objects.h"

#include <stdio.h>
#include <string.h>

void *object_create(CFTypeID type, size_t size)
{
    return (void *)_CFRuntimeCreateInstance(kCFAllocatorDefault, type,
                                            (CFIndex)(size - sizeof(CFRuntimeBase)), NULL);
}

CFHashCode hash_double(CFHashCode hash, double value)
{
    uint64_t bits;

    value += 0.0; // -0 and 0 are equal, so they hash the same
    memcpy(&bits, &value, sizeof(bits));
    bits = (bits ^ hash) * UINT64_C(0x9E3779B97F4A7C15);
    return (CFHashCode)(bits ^ (bits >> 32));
}

void report_misuse(atomic_flag *reported, const char *function, const char *problem)
{
    if (!atomic_flag_test_and_set_explicit(reported, memory_order_relaxed))
        fprintf(stderr, "CoreGraphics: %s: %s\n", function, problem);
}
