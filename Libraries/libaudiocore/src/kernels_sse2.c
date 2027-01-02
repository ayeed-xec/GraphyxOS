// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

#if defined(__x86_64__)
#include <emmintrin.h>

#include "kernels_scalar.h"

#define NAME sse2
#define TARGET
#define LANES 4u
typedef __m128 vf;
typedef __m128d vd;
typedef __m128i vi;

static inline vf load_f(const float *p)
{
    return _mm_loadu_ps(p);
}
static inline void store_f(float *p, vf v)
{
    _mm_storeu_ps(p, v);
}
static inline vf splat_f(float x)
{
    return _mm_set1_ps(x);
}
static inline vi splat_i(uint32_t x)
{
    return _mm_set1_epi32((int32_t)x);
}
static inline vf mul_f(vf a, vf b)
{
    return _mm_mul_ps(a, b);
}
static inline vf add_f(vf a, vf b)
{
    return _mm_add_ps(a, b);
}
static inline float sum_f(vf v)
{
    const __m128 two = _mm_add_ps(v, _mm_movehl_ps(v, v));
    return _mm_cvtss_f32(_mm_add_ss(two, _mm_shuffle_ps(two, two, 1)));
}
static inline vd zero_d(void)
{
    return _mm_setzero_pd();
}
static inline vd load_d(const float *p)
{
    return _mm_cvtps_pd(_mm_loadl_pi(_mm_setzero_ps(), (const __m64 *)(const void *)p));
}
static inline vd mul_d(vd a, vd b)
{
    return _mm_mul_pd(a, b);
}
static inline vd add_d(vd a, vd b)
{
    return _mm_add_pd(a, b);
}
static inline double sum_d(vd v)
{
    return _mm_cvtsd_f64(_mm_add_sd(v, _mm_unpackhi_pd(v, v)));
}
static inline vi add_i(vi a, vi b)
{
    return _mm_add_epi32(a, b);
}
static inline vi and_i(vi a, vi b)
{
    return _mm_and_si128(a, b);
}
static inline vi xor_i(vi a, vi b)
{
    return _mm_xor_si128(a, b);
}
static inline vi shl_i(vi v, uint32_t n)
{
    return _mm_sll_epi32(v, _mm_cvtsi32_si128((int)n));
}
static inline vf to_float(vi v)
{
    return _mm_cvtepi32_ps(v);
}

static inline vi load_16(const uint8_t *p)
{
    return _mm_unpacklo_epi16(_mm_loadl_epi64((const __m128i *)(const void *)p),
                              _mm_setzero_si128());
}
static inline vi load_32(const uint8_t *p)
{
    return _mm_loadu_si128((const __m128i *)(const void *)p);
}
static inline void store_16(uint8_t *p, vi v)
{
    // The pack limits signed values, so the low halves are given a sign of their own first.
    const vi low = _mm_srai_epi32(_mm_slli_epi32(v, 16), 16);
    _mm_storel_epi64((__m128i *)(void *)p, _mm_packs_epi32(low, low));
}
static inline void store_32(uint8_t *p, vi v)
{
    _mm_storeu_si128((__m128i *)(void *)p, v);
}

static inline vi choose(vi mask, vi yes, vi no)
{
    return _mm_or_si128(_mm_and_si128(mask, yes), _mm_andnot_si128(mask, no));
}
static inline vi quantize(vf v, vi low, vi high)
{
    // What does not fit is 0x80000000, which is right below and one off above: turn all its bits.
    const vi over = _mm_castps_si128(_mm_cmpge_ps(v, _mm_set1_ps(0x1p31f)));
    const vi number = _mm_castps_si128(_mm_cmpord_ps(v, v));
    vi whole = _mm_and_si128(_mm_xor_si128(_mm_cvtps_epi32(v), over), number);
    whole = choose(_mm_cmplt_epi32(whole, low), low, whole);
    return choose(_mm_cmpgt_epi32(whole, high), high, whole);
}

// Three bytes need the byte shuffle of SSSE3, so they stay scalar here.
#include "kernels_vector.h"
#endif
