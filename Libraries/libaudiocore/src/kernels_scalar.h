// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// The definition of each loop, which the vector forms also use for what is left at the end.

#ifndef AUDIO_KERNELS_SCALAR_H
#define AUDIO_KERNELS_SCALAR_H

#include <math.h>
#include <string.h>

#include "kernels.h"

static inline uint32_t scalar_read(const uint8_t *source, size_t bytes)
{
    uint32_t bits = source[0] | (uint32_t)source[1] << 8;
    if (bytes > 2) {
        bits |= (uint32_t)source[2] << 16;
    }
    if (bytes > 3) {
        bits |= (uint32_t)source[3] << 24;
    }
    return bits;
}

static inline void scalar_write(uint8_t *target, size_t bytes, uint32_t bits)
{
    target[0] = (uint8_t)bits;
    target[1] = (uint8_t)(bits >> 8);
    if (bytes > 2) {
        target[2] = (uint8_t)(bits >> 16);
    }
    if (bytes > 3) {
        target[3] = (uint8_t)(bits >> 24);
    }
}

static inline void scalar_load(const uint8_t *source, size_t bytes, float *target, size_t count,
                               const struct audio_reader *r)
{
    for (size_t i = 0; i < count; i++) {
        const uint32_t bits =
            ((scalar_read(source + i * bytes, bytes) << r->shift) & r->mask) ^ r->flip;
        target[i] = (float)(int32_t)bits * r->scale;
    }
}

static inline uint32_t scalar_quantize(float value, const struct audio_quantizer *q)
{
    const float scaled = value * q->scale;
    int32_t whole;
    if (scaled != scaled) {
        whole = 0;
    }
    else if (scaled >= 0x1p31f) {
        whole = INT32_MAX;
    }
    else if (scaled < -0x1p31f) {
        whole = INT32_MIN;
    }
    else {
        whole = (int32_t)lrintf(scaled);
    }
    whole = whole < q->low ? q->low : whole > q->high ? q->high : whole;
    return ((uint32_t)whole + q->middle) << q->shift;
}

static inline void scalar_store(const float *source, uint8_t *target, size_t bytes, size_t count,
                                const struct audio_quantizer *q)
{
    for (size_t i = 0; i < count; i++) {
        scalar_write(target + i * bytes, bytes, scalar_quantize(source[i], q));
    }
}

#endif
