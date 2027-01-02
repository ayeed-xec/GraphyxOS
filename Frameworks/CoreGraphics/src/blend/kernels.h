// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// The inner loops of blend.h, one table for each instruction set.
//
// All of blend.h's formulas are (p + d q) / 255 without the fraction, where p and q come from the
// source and the coverage. With one coverage for the span p and q are constants. With a mask they
// are made for each pixel: p = s k + bias and q = 255 - mul(a, k), with a = 255 in copy, and a =
// 255 and s = 0 in clear; or, for normal mode in one byte, p = 255 mul_up(s, k) and q = 255 -
// mul_up(a, k). No sum is above 65279, because no byte of a source is above its alpha.
//
// A row of pixels has s, a and k for each byte; there the bias is 127 where a < 255, else 0.
//
// Counts are in bytes or pixels as named; pixels may start at any address. The four values of a
// pattern belong to addresses 0, 1, 2, 3 from the start and repeat, whatever the size of a pixel.

#ifndef BLEND_KERNELS_H
#define BLEND_KERNELS_H

#include "blend.h"

struct blend_pattern {
    uint8_t source[4];
    uint8_t alpha;
    uint8_t bias; // 127 for the nearest, 0 for the number below
};

struct blend_kernels {
    // d = source
    void (*fill)(uint8_t *bytes, size_t count, const uint8_t source[4]);
    // d = (add + d keep) / 255
    void (*constant)(uint8_t *bytes, size_t count, const uint16_t add[4], uint8_t keep);
    // The first sum, with mask[i] for byte i or for the four bytes of pixel i.
    void (*mask1)(uint8_t *bytes, size_t count, const uint8_t *mask,
                  const struct blend_pattern *pattern);
    void (*mask4)(uint8_t *bytes, size_t pixels, const uint8_t *mask,
                  const struct blend_pattern *pattern);
    // The second, which has no bias.
    void (*mask1_up)(uint8_t *bytes, size_t count, const uint8_t *mask,
                     const struct blend_pattern *pattern);
    // Both again, with a source, an alpha and a coverage for each byte.
    void (*row)(uint8_t *bytes, size_t count, const uint8_t *source, const uint8_t *alpha,
                const uint8_t *mask);
    void (*row_up)(uint8_t *bytes, size_t count, const uint8_t *source, const uint8_t *alpha,
                   const uint8_t *mask);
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
void blend_row_with(const struct blend_kernels *kernels, const struct surface *surface,
                    enum blend_mode mode, const struct span *span, const struct blend_row *row);

// One byte, for those left over at the end of a SIMD loop.
static inline uint8_t blend_byte(uint8_t d, uint8_t s, uint8_t k, const struct blend_pattern *p)
{
    return blend_div255((uint32_t)s * k + d * (255u - blend_mul(p->alpha, k)) + p->bias);
}

// The leftovers of each loop, and the whole of it where there is no SIMD.
static inline void blend_fill_rest(uint8_t *bytes, size_t i, size_t count, const uint8_t source[4])
{
    for (; i < count; i++)
        bytes[i] = source[i & 3];
}

static inline void blend_constant_rest(uint8_t *bytes, size_t i, size_t count,
                                       const uint16_t add[4], uint8_t keep)
{
    for (; i < count; i++)
        bytes[i] = blend_div255(add[i & 3] + (uint32_t)bytes[i] * keep);
}

static inline void blend_mask1_rest(uint8_t *bytes, size_t i, size_t count, const uint8_t *mask,
                                    const struct blend_pattern *p)
{
    for (; i < count; i++)
        bytes[i] = blend_byte(bytes[i], p->source[i & 3], mask[i], p);
}

static inline void blend_mask4_rest(uint8_t *bytes, size_t i, size_t pixels, const uint8_t *mask,
                                    const struct blend_pattern *p)
{
    for (; i < pixels; i++)
        for (size_t c = 0; c < 4; c++)
            bytes[4 * i + c] = blend_byte(bytes[4 * i + c], p->source[c], mask[i], p);
}

static inline void blend_mask1_up_rest(uint8_t *bytes, size_t i, size_t count, const uint8_t *mask,
                                       const struct blend_pattern *p)
{
    for (; i < count; i++)
        bytes[i] = blend_div255(255u * blend_mul_up(p->source[i & 3], mask[i]) +
                                bytes[i] * (255u - blend_mul_up(p->alpha, mask[i])));
}

static inline void blend_row_rest(uint8_t *bytes, size_t i, size_t count, const uint8_t *source,
                                  const uint8_t *alpha, const uint8_t *mask)
{
    for (; i < count; i++) {
        uint32_t a = alpha[i], k = mask[i];
        bytes[i] = blend_div255(source[i] * k + bytes[i] * (255u - blend_mul(a, k)) +
                                (a < 255 ? 127u : 0u));
    }
}

static inline void blend_row_up_rest(uint8_t *bytes, size_t i, size_t count, const uint8_t *source,
                                     const uint8_t *alpha, const uint8_t *mask)
{
    for (; i < count; i++)
        bytes[i] = (uint8_t)(blend_mul_up(source[i], mask[i]) +
                             blend_div255(bytes[i] * (255u - blend_mul_up(alpha[i], mask[i]))));
}

#endif
