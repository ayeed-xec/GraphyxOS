// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// The kernels for arm64.

#include "kernels.h"

#if defined(__aarch64__)

#include <arm_neon.h>

static uint8x16_t repeat(const uint8_t four[4])
{
    uint8_t all[16];
    for (int i = 0; i < 16; i++)
        all[i] = four[i & 3];
    return vld1q_u8(all);
}

// blend_mul: with x = a b, t = x + 128, the rounding shift gives t >> 8, and the rounding
// narrowing add gives (x + (t >> 8) + 128) >> 8.
static uint8x8_t reduce(uint16x8_t x)
{
    return vraddhn_u16(x, vrshrq_n_u16(x, 8));
}

static uint8x16_t mul(uint8x16_t a, uint8x16_t b)
{
    return vcombine_u8(reduce(vmull_u8(vget_low_u8(a), vget_low_u8(b))),
                       reduce(vmull_high_u8(a, b)));
}

static void fill(uint8_t *bytes, size_t count, const uint8_t source[4])
{
    uint8x16_t s = repeat(source);
    size_t i = 0;

    for (; i + 64 <= count; i += 64) {
        vst1q_u8(bytes + i, s);
        vst1q_u8(bytes + i + 16, s);
        vst1q_u8(bytes + i + 32, s);
        vst1q_u8(bytes + i + 48, s);
    }
    for (; i + 16 <= count; i += 16)
        vst1q_u8(bytes + i, s);
    blend_fill_rest(bytes, i, count, source);
}

static void constant(uint8_t *bytes, size_t count, const struct blend_pattern *pattern)
{
    uint8x16_t s = repeat(pattern->source), set = repeat(pattern->set);
    uint8x16_t keep = vdupq_n_u8((uint8_t)(255 - pattern->alpha));
    size_t i = 0;

    for (; i + 16 <= count; i += 16) {
        uint8x16_t d = vqaddq_u8(mul(vld1q_u8(bytes + i), keep), s);
        vst1q_u8(bytes + i, vorrq_u8(d, set));
    }
    blend_constant_rest(bytes, i, count, pattern);
}

// Sixteen bytes, each with its own coverage. 255 - x is the complement of a byte.
static void masked(uint8_t *bytes, uint8x16_t k, uint8x16_t s, uint8x16_t alpha, uint8x16_t set)
{
    uint8x16_t keep = vmvnq_u8(mul(alpha, k));
    uint8x16_t d = vqaddq_u8(mul(s, k), mul(vld1q_u8(bytes), keep));
    vst1q_u8(bytes, vorrq_u8(d, set));
}

static void mask1(uint8_t *bytes, size_t count, const uint8_t *mask,
                  const struct blend_pattern *pattern)
{
    uint8x16_t s = repeat(pattern->source), set = repeat(pattern->set);
    uint8x16_t alpha = vdupq_n_u8(pattern->alpha);
    size_t i = 0;

    for (; i + 16 <= count; i += 16)
        masked(bytes + i, vld1q_u8(mask + i), s, alpha, set);
    blend_mask1_rest(bytes, i, count, mask, pattern);
}

static void mask4(uint8_t *bytes, size_t pixels, const uint8_t *mask,
                  const struct blend_pattern *pattern)
{
    uint8x16_t s = repeat(pattern->source), set = repeat(pattern->set);
    uint8x16_t alpha = vdupq_n_u8(pattern->alpha);
    size_t i = 0;

    for (; i + 8 <= pixels; i += 8) {
        uint8x8_t k = vld1_u8(mask + i);
        uint8x16_t twice = vcombine_u8(vzip1_u8(k, k), vzip2_u8(k, k));

        masked(bytes + 4 * i, vzip1q_u8(twice, twice), s, alpha, set);
        masked(bytes + 4 * i + 16, vzip2q_u8(twice, twice), s, alpha, set);
    }
    blend_mask4_rest(bytes, i, pixels, mask, pattern);
}

const struct blend_kernels blend_kernels_neon = {fill, constant, mask1, mask4};

#endif
