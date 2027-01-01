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

// blend_div255, as a narrowing add of the high halves.
static uint8x8_t div255(uint16x8_t x)
{
    return vaddhn_u16(vaddq_u16(x, vdupq_n_u16(1)), vshrq_n_u16(x, 8));
}

// (a b + c) / 255
static uint8x16_t scale(uint8x16_t a, uint8x16_t b, uint16x8_t c)
{
    return vcombine_u8(div255(vmlal_u8(c, vget_low_u8(a), vget_low_u8(b))),
                       div255(vmlal_high_u8(c, a, b)));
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

static void constant(uint8_t *bytes, size_t count, const uint16_t add[4], uint8_t keep)
{
    uint16x4_t four = vld1_u16(add);
    uint16x8_t p = vcombine_u16(four, four);
    uint8x16_t q = vdupq_n_u8(keep);
    size_t i = 0;

    for (; i + 16 <= count; i += 16)
        vst1q_u8(bytes + i, scale(vld1q_u8(bytes + i), q, p));
    blend_constant_rest(bytes, i, count, add, keep);
}

// Sixteen bytes, each with its own coverage. 255 - x is the complement of a byte.
static void masked(uint8_t *bytes, uint8x16_t k, uint8x16_t s, uint8x16_t alpha, uint16x8_t bias)
{
    uint8x16_t keep = vmvnq_u8(scale(alpha, k, vdupq_n_u16(127))), d = vld1q_u8(bytes);
    uint16x8_t low = vmlal_u8(bias, vget_low_u8(s), vget_low_u8(k));
    uint16x8_t high = vmlal_high_u8(bias, s, k);

    low = vmlal_u8(low, vget_low_u8(d), vget_low_u8(keep));
    high = vmlal_high_u8(high, d, keep);
    vst1q_u8(bytes, vcombine_u8(div255(low), div255(high)));
}

static void mask1(uint8_t *bytes, size_t count, const uint8_t *mask,
                  const struct blend_pattern *pattern)
{
    uint8x16_t s = repeat(pattern->source), alpha = vdupq_n_u8(pattern->alpha);
    uint16x8_t bias = vdupq_n_u16(pattern->bias);
    size_t i = 0;

    for (; i + 16 <= count; i += 16)
        masked(bytes + i, vld1q_u8(mask + i), s, alpha, bias);
    blend_mask1_rest(bytes, i, count, mask, pattern);
}

static void mask4(uint8_t *bytes, size_t pixels, const uint8_t *mask,
                  const struct blend_pattern *pattern)
{
    uint8x16_t s = repeat(pattern->source), alpha = vdupq_n_u8(pattern->alpha);
    uint16x8_t bias = vdupq_n_u16(pattern->bias);
    size_t i = 0;

    for (; i + 8 <= pixels; i += 8) {
        uint8x8_t k = vld1_u8(mask + i);
        uint8x16_t twice = vcombine_u8(vzip1_u8(k, k), vzip2_u8(k, k));

        masked(bytes + 4 * i, vzip1q_u8(twice, twice), s, alpha, bias);
        masked(bytes + 4 * i + 16, vzip2q_u8(twice, twice), s, alpha, bias);
    }
    blend_mask4_rest(bytes, i, pixels, mask, pattern);
}

static void mask1_up(uint8_t *bytes, size_t count, const uint8_t *mask,
                     const struct blend_pattern *pattern)
{
    uint8x16_t s = repeat(pattern->source), alpha = vdupq_n_u8(pattern->alpha);
    uint16x8_t up = vdupq_n_u16(254), down = vdupq_n_u16(0);
    size_t i = 0;

    for (; i + 16 <= count; i += 16) {
        uint8x16_t k = vld1q_u8(mask + i), keep = vmvnq_u8(scale(alpha, k, up));
        uint8x16_t kept = scale(vld1q_u8(bytes + i), keep, down);
        vst1q_u8(bytes + i, vaddq_u8(scale(s, k, up), kept));
    }
    blend_mask1_up_rest(bytes, i, count, mask, pattern);
}

static void row(uint8_t *bytes, size_t count, const uint8_t *source, const uint8_t *alpha,
                const uint8_t *mask)
{
    uint8x16_t most = vdupq_n_u8(127);
    size_t i = 0;

    for (; i + 16 <= count; i += 16) {
        uint8x16_t s = vld1q_u8(source + i), a = vld1q_u8(alpha + i), k = vld1q_u8(mask + i);
        uint8x16_t d = vld1q_u8(bytes + i), keep = vmvnq_u8(scale(a, k, vdupq_n_u16(127)));
        uint8x16_t bias = vbicq_u8(most, vceqq_u8(a, vdupq_n_u8(255)));
        uint16x8_t low = vmlal_u8(vmovl_u8(vget_low_u8(bias)), vget_low_u8(s), vget_low_u8(k));
        uint16x8_t high = vmlal_high_u8(vmovl_high_u8(bias), s, k);

        low = vmlal_u8(low, vget_low_u8(d), vget_low_u8(keep));
        high = vmlal_high_u8(high, d, keep);
        vst1q_u8(bytes + i, vcombine_u8(div255(low), div255(high)));
    }
    blend_row_rest(bytes, i, count, source, alpha, mask);
}

static void row_up(uint8_t *bytes, size_t count, const uint8_t *source, const uint8_t *alpha,
                   const uint8_t *mask)
{
    uint16x8_t up = vdupq_n_u16(254), down = vdupq_n_u16(0);
    size_t i = 0;

    for (; i + 16 <= count; i += 16) {
        uint8x16_t k = vld1q_u8(mask + i), keep = vmvnq_u8(scale(vld1q_u8(alpha + i), k, up));
        uint8x16_t kept = scale(vld1q_u8(bytes + i), keep, down);
        vst1q_u8(bytes + i, vaddq_u8(scale(vld1q_u8(source + i), k, up), kept));
    }
    blend_row_up_rest(bytes, i, count, source, alpha, mask);
}

const struct blend_kernels blend_kernels_neon = {fill,     constant, mask1, mask4,
                                                 mask1_up, row,      row_up};

#endif
