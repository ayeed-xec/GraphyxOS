// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// The kernels for every x86_64.

#include "kernels.h"

#if defined(__x86_64__)

#include <emmintrin.h>
#include <string.h>

static __m128i load(const uint8_t *bytes)
{
    return _mm_loadu_si128((const __m128i *)(const void *)bytes);
}

static void store(uint8_t *bytes, __m128i v)
{
    _mm_storeu_si128((__m128i *)(void *)bytes, v);
}

static __m128i repeat(const uint8_t four[4])
{
    int32_t word;
    memcpy(&word, four, sizeof word);
    return _mm_set1_epi32(word);
}

// blend_div255 in 16-bit lanes.
static __m128i div255(__m128i x)
{
    __m128i t = _mm_add_epi16(x, _mm_set1_epi16(1));
    return _mm_srli_epi16(_mm_add_epi16(t, _mm_srli_epi16(x, 8)), 8);
}

static void fill(uint8_t *bytes, size_t count, const uint8_t source[4])
{
    __m128i s = repeat(source);
    size_t i = 0;

    for (; i + 64 <= count; i += 64) {
        store(bytes + i, s);
        store(bytes + i + 16, s);
        store(bytes + i + 32, s);
        store(bytes + i + 48, s);
    }
    for (; i + 16 <= count; i += 16)
        store(bytes + i, s);
    blend_fill_rest(bytes, i, count, source);
}

static void constant(uint8_t *bytes, size_t count, const uint16_t add[4], uint8_t keep)
{
    __m128i zero = _mm_setzero_si128(), q = _mm_set1_epi16(keep), p;
    int64_t four;
    size_t i = 0;

    memcpy(&four, add, sizeof four);
    p = _mm_set1_epi64x(four);
    for (; i + 16 <= count; i += 16) {
        __m128i d = load(bytes + i);
        __m128i low = _mm_mullo_epi16(_mm_unpacklo_epi8(d, zero), q);
        __m128i high = _mm_mullo_epi16(_mm_unpackhi_epi8(d, zero), q);
        low = div255(_mm_add_epi16(low, p));
        high = div255(_mm_add_epi16(high, p));
        store(bytes + i, _mm_packus_epi16(low, high));
    }
    blend_constant_rest(bytes, i, count, add, keep);
}

// The first sum for eight bytes in 16-bit lanes.
static __m128i sum(__m128i d, __m128i s, __m128i alpha, __m128i k, __m128i bias)
{
    __m128i nearest = _mm_add_epi16(_mm_mullo_epi16(alpha, k), _mm_set1_epi16(127));
    __m128i keep = _mm_sub_epi16(_mm_set1_epi16(255), div255(nearest));
    __m128i p = _mm_add_epi16(_mm_mullo_epi16(s, k), bias);
    return div255(_mm_add_epi16(p, _mm_mullo_epi16(d, keep)));
}

// The second.
static __m128i sum_up(__m128i d, __m128i s, __m128i alpha, __m128i k)
{
    __m128i up = _mm_set1_epi16(254);
    __m128i taken = div255(_mm_add_epi16(_mm_mullo_epi16(alpha, k), up));
    __m128i keep = _mm_sub_epi16(_mm_set1_epi16(255), taken);
    __m128i painted = div255(_mm_add_epi16(_mm_mullo_epi16(s, k), up));
    return _mm_add_epi16(painted, div255(_mm_mullo_epi16(d, keep)));
}

// Sixteen bytes, each with its own coverage.
static void masked(uint8_t *bytes, __m128i k, __m128i s, __m128i alpha, __m128i bias)
{
    __m128i zero = _mm_setzero_si128(), d = load(bytes);
    __m128i low = sum(_mm_unpacklo_epi8(d, zero), s, alpha, _mm_unpacklo_epi8(k, zero), bias);
    __m128i high = sum(_mm_unpackhi_epi8(d, zero), s, alpha, _mm_unpackhi_epi8(k, zero), bias);
    store(bytes, _mm_packus_epi16(low, high));
}

static void mask1(uint8_t *bytes, size_t count, const uint8_t *mask,
                  const struct blend_pattern *pattern)
{
    __m128i s = _mm_unpacklo_epi8(repeat(pattern->source), _mm_setzero_si128());
    __m128i alpha = _mm_set1_epi16(pattern->alpha), bias = _mm_set1_epi16(pattern->bias);
    size_t i = 0;

    for (; i + 16 <= count; i += 16)
        masked(bytes + i, load(mask + i), s, alpha, bias);
    blend_mask1_rest(bytes, i, count, mask, pattern);
}

static void mask4(uint8_t *bytes, size_t pixels, const uint8_t *mask,
                  const struct blend_pattern *pattern)
{
    __m128i s = _mm_unpacklo_epi8(repeat(pattern->source), _mm_setzero_si128());
    __m128i alpha = _mm_set1_epi16(pattern->alpha), bias = _mm_set1_epi16(pattern->bias);
    size_t i = 0;

    for (; i + 4 <= pixels; i += 4) {
        int32_t four;
        __m128i k;

        memcpy(&four, mask + i, sizeof four);
        k = _mm_cvtsi32_si128(four);
        k = _mm_unpacklo_epi8(k, k);
        masked(bytes + 4 * i, _mm_unpacklo_epi16(k, k), s, alpha, bias);
    }
    blend_mask4_rest(bytes, i, pixels, mask, pattern);
}

static void mask1_up(uint8_t *bytes, size_t count, const uint8_t *mask,
                     const struct blend_pattern *pattern)
{
    __m128i zero = _mm_setzero_si128();
    __m128i s = _mm_unpacklo_epi8(repeat(pattern->source), zero);
    __m128i alpha = _mm_set1_epi16(pattern->alpha);
    size_t i = 0;

    for (; i + 16 <= count; i += 16) {
        __m128i d = load(bytes + i), k = load(mask + i);
        __m128i low = sum_up(_mm_unpacklo_epi8(d, zero), s, alpha, _mm_unpacklo_epi8(k, zero));
        __m128i high = sum_up(_mm_unpackhi_epi8(d, zero), s, alpha, _mm_unpackhi_epi8(k, zero));
        store(bytes + i, _mm_packus_epi16(low, high));
    }
    blend_mask1_up_rest(bytes, i, count, mask, pattern);
}

// 127 in the lanes where alpha is below 255.
static __m128i row_bias(__m128i alpha)
{
    return _mm_andnot_si128(_mm_cmpeq_epi16(alpha, _mm_set1_epi16(255)), _mm_set1_epi16(127));
}

static void row(uint8_t *bytes, size_t count, const uint8_t *source, const uint8_t *alpha,
                const uint8_t *mask)
{
    __m128i zero = _mm_setzero_si128();
    size_t i = 0;

    for (; i + 16 <= count; i += 16) {
        __m128i d = load(bytes + i), s = load(source + i), a = load(alpha + i), k = load(mask + i);
        __m128i low_a = _mm_unpacklo_epi8(a, zero), high_a = _mm_unpackhi_epi8(a, zero);
        __m128i low = sum(_mm_unpacklo_epi8(d, zero), _mm_unpacklo_epi8(s, zero), low_a,
                          _mm_unpacklo_epi8(k, zero), row_bias(low_a));
        __m128i high = sum(_mm_unpackhi_epi8(d, zero), _mm_unpackhi_epi8(s, zero), high_a,
                           _mm_unpackhi_epi8(k, zero), row_bias(high_a));
        store(bytes + i, _mm_packus_epi16(low, high));
    }
    blend_row_rest(bytes, i, count, source, alpha, mask);
}

static void row_up(uint8_t *bytes, size_t count, const uint8_t *source, const uint8_t *alpha,
                   const uint8_t *mask)
{
    __m128i zero = _mm_setzero_si128();
    size_t i = 0;

    for (; i + 16 <= count; i += 16) {
        __m128i d = load(bytes + i), s = load(source + i), a = load(alpha + i), k = load(mask + i);
        __m128i low = sum_up(_mm_unpacklo_epi8(d, zero), _mm_unpacklo_epi8(s, zero),
                             _mm_unpacklo_epi8(a, zero), _mm_unpacklo_epi8(k, zero));
        __m128i high = sum_up(_mm_unpackhi_epi8(d, zero), _mm_unpackhi_epi8(s, zero),
                              _mm_unpackhi_epi8(a, zero), _mm_unpackhi_epi8(k, zero));
        store(bytes + i, _mm_packus_epi16(low, high));
    }
    blend_row_up_rest(bytes, i, count, source, alpha, mask);
}

const struct blend_kernels blend_kernels_sse2 = {fill,     constant, mask1, mask4,
                                                 mask1_up, row,      row_up};

#endif
