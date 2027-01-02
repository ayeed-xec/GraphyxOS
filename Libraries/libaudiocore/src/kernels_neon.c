// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

#if defined(__aarch64__)
#include <arm_neon.h>

#include "kernels_scalar.h"

#define NAME neon
#define TARGET
#define LANES 4u
typedef float32x4_t vf;
typedef uint32x4_t vi;

static inline vf load_f(const float *p)
{
    return vld1q_f32(p);
}
static inline void store_f(float *p, vf v)
{
    vst1q_f32(p, v);
}
static inline vf splat_f(float x)
{
    return vdupq_n_f32(x);
}
static inline vi splat_i(uint32_t x)
{
    return vdupq_n_u32(x);
}
static inline vf mul_f(vf a, vf b)
{
    return vmulq_f32(a, b);
}
static inline vi add_i(vi a, vi b)
{
    return vaddq_u32(a, b);
}
static inline vi and_i(vi a, vi b)
{
    return vandq_u32(a, b);
}
static inline vi xor_i(vi a, vi b)
{
    return veorq_u32(a, b);
}
static inline vi shl_i(vi v, uint32_t n)
{
    return vshlq_u32(v, vdupq_n_s32((int32_t)n));
}
static inline vf to_float(vi v)
{
    return vcvtq_f32_s32(vreinterpretq_s32_u32(v));
}

static inline vi load_16(const uint8_t *p)
{
    return vmovl_u16(vreinterpret_u16_u8(vld1_u8(p)));
}
static inline vi load_32(const uint8_t *p)
{
    return vreinterpretq_u32_u8(vld1q_u8(p));
}
#define READS_24 16u
static inline vi load_24(const uint8_t *p)
{
    static const uint8_t spread[16] = {0, 1, 2, 255, 3, 4, 5, 255, 6, 7, 8, 255, 9, 10, 11, 255};
    return vreinterpretq_u32_u8(vqtbl1q_u8(vld1q_u8(p), vld1q_u8(spread)));
}
static inline void store_16(uint8_t *p, vi v)
{
    vst1_u8(p, vreinterpret_u8_u16(vmovn_u32(v)));
}
#define WRITES_24 16u
static inline void store_24(uint8_t *p, vi v)
{
    static const uint8_t gather[16] = {0, 1, 2, 4, 5, 6, 8, 9, 10, 12, 13, 14, 255, 255, 255, 255};
    vst1q_u8(p, vqtbl1q_u8(vreinterpretq_u8_u32(v), vld1q_u8(gather)));
}
static inline void store_32(uint8_t *p, vi v)
{
    vst1q_u8(p, vreinterpretq_u8_u32(v));
}

static inline vi quantize(vf v, vi low, vi high)
{
    // The conversion limits, and makes 0 of what is not a number.
    const int32x4_t whole = vmaxq_s32(vcvtnq_s32_f32(v), vreinterpretq_s32_u32(low));
    return vreinterpretq_u32_s32(vminq_s32(whole, vreinterpretq_s32_u32(high)));
}

#include "kernels_vector.h"
#endif
