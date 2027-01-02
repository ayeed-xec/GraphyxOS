// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

#if defined(__x86_64__)
#include <immintrin.h>

#include "kernels_scalar.h"

#define NAME avx2
#define TARGET __attribute__((target("avx2")))
#define INLINE TARGET static inline
#define LANES 8u
typedef __m256 vf;
typedef __m256d vd;
typedef __m256i vi;

INLINE vf load_f(const float *p)
{
    return _mm256_loadu_ps(p);
}
INLINE void store_f(float *p, vf v)
{
    _mm256_storeu_ps(p, v);
}
INLINE vf splat_f(float x)
{
    return _mm256_set1_ps(x);
}
INLINE vi splat_i(uint32_t x)
{
    return _mm256_set1_epi32((int32_t)x);
}
INLINE vf mul_f(vf a, vf b)
{
    return _mm256_mul_ps(a, b);
}
INLINE vf add_f(vf a, vf b)
{
    return _mm256_add_ps(a, b);
}
INLINE float sum_f(vf v)
{
    const __m128 four = _mm_add_ps(_mm256_castps256_ps128(v), _mm256_extractf128_ps(v, 1));
    const __m128 two = _mm_add_ps(four, _mm_movehl_ps(four, four));
    return _mm_cvtss_f32(_mm_add_ss(two, _mm_shuffle_ps(two, two, 1)));
}
INLINE vd zero_d(void)
{
    return _mm256_setzero_pd();
}
INLINE vd load_d(const float *p)
{
    return _mm256_cvtps_pd(_mm_loadu_ps(p));
}
INLINE vd mul_d(vd a, vd b)
{
    return _mm256_mul_pd(a, b);
}
INLINE vd add_d(vd a, vd b)
{
    return _mm256_add_pd(a, b);
}
INLINE double sum_d(vd v)
{
    const __m128d two = _mm_add_pd(_mm256_castpd256_pd128(v), _mm256_extractf128_pd(v, 1));
    return _mm_cvtsd_f64(_mm_add_sd(two, _mm_unpackhi_pd(two, two)));
}
INLINE vi add_i(vi a, vi b)
{
    return _mm256_add_epi32(a, b);
}
INLINE vi and_i(vi a, vi b)
{
    return _mm256_and_si256(a, b);
}
INLINE vi xor_i(vi a, vi b)
{
    return _mm256_xor_si256(a, b);
}
INLINE vi shl_i(vi v, uint32_t n)
{
    return _mm256_sll_epi32(v, _mm_cvtsi32_si128((int)n));
}
INLINE vf to_float(vi v)
{
    return _mm256_cvtepi32_ps(v);
}

INLINE vi load_16(const uint8_t *p)
{
    return _mm256_cvtepu16_epi32(_mm_loadu_si128((const __m128i *)(const void *)p));
}
INLINE vi load_32(const uint8_t *p)
{
    return _mm256_loadu_si256((const __m256i *)(const void *)p);
}
#define READS_24 28u
INLINE vi load_24(const uint8_t *p)
{
    const __m256i spread = _mm256_broadcastsi128_si256(
        _mm_setr_epi8(0, 1, 2, -1, 3, 4, 5, -1, 6, 7, 8, -1, 9, 10, 11, -1));
    const __m256i both = _mm256_loadu2_m128i((const __m128i *)(const void *)(p + 12),
                                             (const __m128i *)(const void *)p);
    return _mm256_shuffle_epi8(both, spread);
}
INLINE void store_16(uint8_t *p, vi v)
{
    const __m256i low = _mm256_and_si256(v, _mm256_set1_epi32(0xffff));
    const __m256i packed = _mm256_permute4x64_epi64(_mm256_packus_epi32(low, low), 0x08);
    _mm_storeu_si128((__m128i *)(void *)p, _mm256_castsi256_si128(packed));
}
#define WRITES_24 28u
INLINE void store_24(uint8_t *p, vi v)
{
    const __m256i gather = _mm256_broadcastsi128_si256(
        _mm_setr_epi8(0, 1, 2, 4, 5, 6, 8, 9, 10, 12, 13, 14, -1, -1, -1, -1));
    const __m256i packed = _mm256_shuffle_epi8(v, gather);
    _mm_storeu_si128((__m128i *)(void *)p, _mm256_castsi256_si128(packed));
    _mm_storeu_si128((__m128i *)(void *)(p + 12), _mm256_extracti128_si256(packed, 1));
}
INLINE void store_32(uint8_t *p, vi v)
{
    _mm256_storeu_si256((__m256i *)(void *)p, v);
}

INLINE vi quantize(vf v, vi low, vi high)
{
    // As in kernels_sse2.c.
    const vi over = _mm256_castps_si256(_mm256_cmp_ps(v, _mm256_set1_ps(0x1p31f), _CMP_GE_OQ));
    const vi number = _mm256_castps_si256(_mm256_cmp_ps(v, v, _CMP_ORD_Q));
    const vi whole = _mm256_and_si256(_mm256_xor_si256(_mm256_cvtps_epi32(v), over), number);
    return _mm256_min_epi32(_mm256_max_epi32(whole, low), high);
}

#include "kernels_vector.h"
#endif
