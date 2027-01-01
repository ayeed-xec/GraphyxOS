// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// The kernels for x86_64 with AVX2. They are sse2.c's with twice the width; what is left over
// goes there. Unpack and pack work on each half of a register alone, so they undo each other.

#include "kernels.h"

#if defined(__x86_64__)

#include <immintrin.h>
#include <string.h>

#define AVX2 __attribute__((target("avx2")))

AVX2 static __m256i load(const uint8_t *bytes)
{
    return _mm256_loadu_si256((const __m256i *)(const void *)bytes);
}

AVX2 static void store(uint8_t *bytes, __m256i v)
{
    _mm256_storeu_si256((__m256i *)(void *)bytes, v);
}

AVX2 static __m256i repeat(const uint8_t four[4])
{
    int32_t word;
    memcpy(&word, four, sizeof word);
    return _mm256_set1_epi32(word);
}

// As in sse2.c.
AVX2 static __m256i div255(__m256i x)
{
    __m256i t = _mm256_add_epi16(x, _mm256_set1_epi16(1));
    return _mm256_srli_epi16(_mm256_add_epi16(t, _mm256_srli_epi16(x, 8)), 8);
}

AVX2 static void fill(uint8_t *bytes, size_t count, const uint8_t source[4])
{
    __m256i s = repeat(source);
    size_t i = 0, head = -(uintptr_t)bytes & 31;

    // A store across two cache lines costs twice. One unaligned store covers the bytes up to the
    // first aligned address; the pattern goes on unchanged if that is a whole number of fours.
    if (count >= 128 && head % 4 == 0) {
        store(bytes, s);
        i = head;
    }
    for (; i + 128 <= count; i += 128) {
        store(bytes + i, s);
        store(bytes + i + 32, s);
        store(bytes + i + 64, s);
        store(bytes + i + 96, s);
    }
    for (; i + 32 <= count; i += 32)
        store(bytes + i, s);
    blend_kernels_sse2.fill(bytes + i, count - i, source);
}

AVX2 static void constant(uint8_t *bytes, size_t count, const uint16_t add[4], uint8_t keep)
{
    __m256i zero = _mm256_setzero_si256(), q = _mm256_set1_epi16(keep), p;
    int64_t four;
    size_t i = 0;

    memcpy(&four, add, sizeof four);
    p = _mm256_set1_epi64x(four);
    for (; i + 32 <= count; i += 32) {
        __m256i d = load(bytes + i);
        __m256i low = _mm256_mullo_epi16(_mm256_unpacklo_epi8(d, zero), q);
        __m256i high = _mm256_mullo_epi16(_mm256_unpackhi_epi8(d, zero), q);
        low = div255(_mm256_add_epi16(low, p));
        high = div255(_mm256_add_epi16(high, p));
        store(bytes + i, _mm256_packus_epi16(low, high));
    }
    blend_kernels_sse2.constant(bytes + i, count - i, add, keep);
}

// The first sum for sixteen bytes in 16-bit lanes.
AVX2 static __m256i sum(__m256i d, __m256i s, __m256i alpha, __m256i k, __m256i bias)
{
    __m256i nearest = _mm256_add_epi16(_mm256_mullo_epi16(alpha, k), _mm256_set1_epi16(127));
    __m256i keep = _mm256_sub_epi16(_mm256_set1_epi16(255), div255(nearest));
    __m256i p = _mm256_add_epi16(_mm256_mullo_epi16(s, k), bias);
    return div255(_mm256_add_epi16(p, _mm256_mullo_epi16(d, keep)));
}

// The second.
AVX2 static __m256i sum_up(__m256i d, __m256i s, __m256i alpha, __m256i k)
{
    __m256i up = _mm256_set1_epi16(254);
    __m256i taken = div255(_mm256_add_epi16(_mm256_mullo_epi16(alpha, k), up));
    __m256i keep = _mm256_sub_epi16(_mm256_set1_epi16(255), taken);
    __m256i painted = div255(_mm256_add_epi16(_mm256_mullo_epi16(s, k), up));
    return _mm256_add_epi16(painted, div255(_mm256_mullo_epi16(d, keep)));
}

// Thirty-two bytes, each with its own coverage.
AVX2 static void masked(uint8_t *bytes, __m256i k, __m256i s, __m256i alpha, __m256i bias)
{
    __m256i zero = _mm256_setzero_si256(), d = load(bytes);
    __m256i low = sum(_mm256_unpacklo_epi8(d, zero), s, alpha, _mm256_unpacklo_epi8(k, zero), bias);
    __m256i high =
        sum(_mm256_unpackhi_epi8(d, zero), s, alpha, _mm256_unpackhi_epi8(k, zero), bias);
    store(bytes, _mm256_packus_epi16(low, high));
}

AVX2 static void mask1(uint8_t *bytes, size_t count, const uint8_t *mask,
                       const struct blend_pattern *pattern)
{
    __m256i s = _mm256_unpacklo_epi8(repeat(pattern->source), _mm256_setzero_si256());
    __m256i alpha = _mm256_set1_epi16(pattern->alpha), bias = _mm256_set1_epi16(pattern->bias);
    size_t i = 0;

    for (; i + 32 <= count; i += 32)
        masked(bytes + i, load(mask + i), s, alpha, bias);
    blend_kernels_sse2.mask1(bytes + i, count - i, mask + i, pattern);
}

AVX2 static void mask4(uint8_t *bytes, size_t pixels, const uint8_t *mask,
                       const struct blend_pattern *pattern)
{
    __m256i s = _mm256_unpacklo_epi8(repeat(pattern->source), _mm256_setzero_si256());
    __m256i alpha = _mm256_set1_epi16(pattern->alpha), bias = _mm256_set1_epi16(pattern->bias);
    size_t i = 0;

    for (; i + 8 <= pixels; i += 8) {
        // Each byte in a 32-bit lane, then copied to the other three places there.
        __m256i k =
            _mm256_cvtepu8_epi32(_mm_loadl_epi64((const __m128i *)(const void *)(mask + i)));
        k = _mm256_or_si256(k, _mm256_slli_epi32(k, 8));
        k = _mm256_or_si256(k, _mm256_slli_epi32(k, 16));
        masked(bytes + 4 * i, k, s, alpha, bias);
    }
    blend_kernels_sse2.mask4(bytes + 4 * i, pixels - i, mask + i, pattern);
}

AVX2 static void mask1_up(uint8_t *bytes, size_t count, const uint8_t *mask,
                          const struct blend_pattern *pattern)
{
    __m256i zero = _mm256_setzero_si256();
    __m256i s = _mm256_unpacklo_epi8(repeat(pattern->source), zero);
    __m256i alpha = _mm256_set1_epi16(pattern->alpha);
    size_t i = 0;

    for (; i + 32 <= count; i += 32) {
        __m256i d = load(bytes + i), k = load(mask + i);
        __m256i low =
            sum_up(_mm256_unpacklo_epi8(d, zero), s, alpha, _mm256_unpacklo_epi8(k, zero));
        __m256i high =
            sum_up(_mm256_unpackhi_epi8(d, zero), s, alpha, _mm256_unpackhi_epi8(k, zero));
        store(bytes + i, _mm256_packus_epi16(low, high));
    }
    blend_kernels_sse2.mask1_up(bytes + i, count - i, mask + i, pattern);
}

// 127 in the lanes where alpha is below 255.
AVX2 static __m256i row_bias(__m256i alpha)
{
    return _mm256_andnot_si256(_mm256_cmpeq_epi16(alpha, _mm256_set1_epi16(255)),
                               _mm256_set1_epi16(127));
}

AVX2 static void row(uint8_t *bytes, size_t count, const uint8_t *source, const uint8_t *alpha,
                     const uint8_t *mask)
{
    __m256i zero = _mm256_setzero_si256();
    size_t i = 0;

    for (; i + 32 <= count; i += 32) {
        __m256i d = load(bytes + i), s = load(source + i), a = load(alpha + i), k = load(mask + i);
        __m256i low_a = _mm256_unpacklo_epi8(a, zero), high_a = _mm256_unpackhi_epi8(a, zero);
        __m256i low = sum(_mm256_unpacklo_epi8(d, zero), _mm256_unpacklo_epi8(s, zero), low_a,
                          _mm256_unpacklo_epi8(k, zero), row_bias(low_a));
        __m256i high = sum(_mm256_unpackhi_epi8(d, zero), _mm256_unpackhi_epi8(s, zero), high_a,
                           _mm256_unpackhi_epi8(k, zero), row_bias(high_a));
        store(bytes + i, _mm256_packus_epi16(low, high));
    }
    blend_kernels_sse2.row(bytes + i, count - i, source + i, alpha + i, mask + i);
}

AVX2 static void row_up(uint8_t *bytes, size_t count, const uint8_t *source, const uint8_t *alpha,
                        const uint8_t *mask)
{
    __m256i zero = _mm256_setzero_si256();
    size_t i = 0;

    for (; i + 32 <= count; i += 32) {
        __m256i d = load(bytes + i), s = load(source + i), a = load(alpha + i), k = load(mask + i);
        __m256i low = sum_up(_mm256_unpacklo_epi8(d, zero), _mm256_unpacklo_epi8(s, zero),
                             _mm256_unpacklo_epi8(a, zero), _mm256_unpacklo_epi8(k, zero));
        __m256i high = sum_up(_mm256_unpackhi_epi8(d, zero), _mm256_unpackhi_epi8(s, zero),
                              _mm256_unpackhi_epi8(a, zero), _mm256_unpackhi_epi8(k, zero));
        store(bytes + i, _mm256_packus_epi16(low, high));
    }
    blend_kernels_sse2.row_up(bytes + i, count - i, source + i, alpha + i, mask + i);
}

const struct blend_kernels blend_kernels_avx2 = {fill,     constant, mask1, mask4,
                                                 mask1_up, row,      row_up};

#endif
