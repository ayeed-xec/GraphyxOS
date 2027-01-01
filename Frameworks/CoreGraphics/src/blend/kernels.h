// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// The inner loops of blend.h, one table for each instruction set.
//
// All modes of phase 1 are one sum: d = mul(s, k) + mul(d, 255 - mul(a, k)), with the source's
// alpha for `a` in normal mode, a = 255 in copy, and a = 255 and s = 0 in clear. So three loops
// serve them all: k and a both 255 (d = s), one k for the span, and a k for each pixel.
//
// `bytes` and `row` counts are in bytes; pixels may start at any address. The four bytes of a
// pattern belong to addresses 0, 1, 2, 3 from the start and repeat; in one-byte formats they are
// equal. `set` is or-ed into the result: it makes the unused byte of PIXEL_RGBX8 255.

#ifndef BLEND_KERNELS_H
#define BLEND_KERNELS_H

#include "blend.h"

struct blend_pattern {
    uint8_t source[4];
    uint8_t alpha;
    uint8_t set[4];
};

struct blend_kernels {
    // d = source
    void (*fill)(uint8_t *bytes, size_t count, const uint8_t source[4]);
    // d = (source + mul(d, 255 - alpha)) | set; the coverage is already in the pattern.
    void (*constant)(uint8_t *bytes, size_t count, const struct blend_pattern *pattern);
    // The whole sum, with mask[i] for byte i or for the four bytes of pixel i.
    void (*mask1)(uint8_t *bytes, size_t count, const uint8_t *mask,
                  const struct blend_pattern *pattern);
    void (*mask4)(uint8_t *bytes, size_t pixels, const uint8_t *mask,
                  const struct blend_pattern *pattern);
};

// Each exists on its own architecture only.
extern const struct blend_kernels blend_kernels_neon;
extern const struct blend_kernels blend_kernels_sse2;
extern const struct blend_kernels blend_kernels_avx2;

// The fastest table this machine can run.
const struct blend_kernels *blend_kernels_best(void);
bool blend_has_avx2(void); // x86_64 only

// blend_span through one table.
void blend_span_with(const struct blend_kernels *kernels, const struct blend_paint *paint,
                     const struct span *span);

static inline uint8_t blend_sum(uint8_t a, uint8_t b)
{
    unsigned sum = (unsigned)a + b;
    return (uint8_t)(sum > 255 ? 255 : sum);
}

// One byte, for the pixels left over at the end of a SIMD loop.
static inline uint8_t blend_byte(uint8_t d, uint8_t s, uint8_t alpha, uint8_t k, uint8_t set)
{
    return blend_sum(blend_mul(s, k), blend_mul(d, 255u - blend_mul(alpha, k))) | set;
}

// The leftovers of each loop, and the whole of it where there is no SIMD.
static inline void blend_fill_rest(uint8_t *bytes, size_t i, size_t count, const uint8_t source[4])
{
    for (; i < count; i++)
        bytes[i] = source[i & 3];
}

static inline void blend_constant_rest(uint8_t *bytes, size_t i, size_t count,
                                       const struct blend_pattern *p)
{
    for (; i < count; i++)
        bytes[i] = blend_byte(bytes[i], p->source[i & 3], p->alpha, 255, p->set[i & 3]);
}

static inline void blend_mask1_rest(uint8_t *bytes, size_t i, size_t count, const uint8_t *mask,
                                    const struct blend_pattern *p)
{
    for (; i < count; i++)
        bytes[i] = blend_byte(bytes[i], p->source[0], p->alpha, mask[i], p->set[0]);
}

static inline void blend_mask4_rest(uint8_t *bytes, size_t i, size_t pixels, const uint8_t *mask,
                                    const struct blend_pattern *p)
{
    for (; i < pixels; i++)
        for (size_t c = 0; c < 4; c++)
            bytes[4 * i + c] =
                blend_byte(bytes[4 * i + c], p->source[c], p->alpha, mask[i], p->set[c]);
}

#endif
