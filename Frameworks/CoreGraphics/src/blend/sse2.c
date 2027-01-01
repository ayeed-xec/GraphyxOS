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

// blend_mul in 16-bit lanes. With t = a b + 128, which is at most 65153, the high half of 257 t
// is (t + t / 256) / 256, and dropping the fraction of t / 256 first does not change it.
static __m128i mul(__m128i a, __m128i b)
{
    __m128i t = _mm_add_epi16(_mm_mullo_epi16(a, b), _mm_set1_epi16(128));
    return _mm_mulhi_epu16(t, _mm_set1_epi16(257));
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

static void constant(uint8_t *bytes, size_t count, const struct blend_pattern *pattern)
{
    __m128i zero = _mm_setzero_si128();
    __m128i s = repeat(pattern->source), set = repeat(pattern->set);
    __m128i keep = _mm_set1_epi16((short)(255 - pattern->alpha));
    size_t i = 0;

    for (; i + 16 <= count; i += 16) {
        __m128i d = load(bytes + i);
        __m128i low = mul(_mm_unpacklo_epi8(d, zero), keep);
        __m128i high = mul(_mm_unpackhi_epi8(d, zero), keep);
        d = _mm_adds_epu8(_mm_packus_epi16(low, high), s);
        store(bytes + i, _mm_or_si128(d, set));
    }
    blend_constant_rest(bytes, i, count, pattern);
}

// The whole sum for eight bytes in 16-bit lanes. It may reach 510; the caller's pack limits it.
static __m128i sum(__m128i d, __m128i s, __m128i alpha, __m128i k)
{
    __m128i keep = _mm_sub_epi16(_mm_set1_epi16(255), mul(alpha, k));
    return _mm_add_epi16(mul(s, k), mul(d, keep));
}

// Sixteen bytes, each with its own coverage.
static void masked(uint8_t *bytes, __m128i k, __m128i s, __m128i alpha, __m128i set)
{
    __m128i zero = _mm_setzero_si128(), d = load(bytes);
    __m128i low = sum(_mm_unpacklo_epi8(d, zero), s, alpha, _mm_unpacklo_epi8(k, zero));
    __m128i high = sum(_mm_unpackhi_epi8(d, zero), s, alpha, _mm_unpackhi_epi8(k, zero));
    store(bytes, _mm_or_si128(_mm_packus_epi16(low, high), set));
}

static void mask1(uint8_t *bytes, size_t count, const uint8_t *mask,
                  const struct blend_pattern *pattern)
{
    __m128i s = _mm_unpacklo_epi8(repeat(pattern->source), _mm_setzero_si128());
    __m128i alpha = _mm_set1_epi16(pattern->alpha), set = repeat(pattern->set);
    size_t i = 0;

    for (; i + 16 <= count; i += 16)
        masked(bytes + i, load(mask + i), s, alpha, set);
    blend_mask1_rest(bytes, i, count, mask, pattern);
}

static void mask4(uint8_t *bytes, size_t pixels, const uint8_t *mask,
                  const struct blend_pattern *pattern)
{
    __m128i s = _mm_unpacklo_epi8(repeat(pattern->source), _mm_setzero_si128());
    __m128i alpha = _mm_set1_epi16(pattern->alpha), set = repeat(pattern->set);
    size_t i = 0;

    for (; i + 4 <= pixels; i += 4) {
        int32_t four;
        __m128i k;

        memcpy(&four, mask + i, sizeof four);
        k = _mm_cvtsi32_si128(four);
        k = _mm_unpacklo_epi8(k, k);
        masked(bytes + 4 * i, _mm_unpacklo_epi16(k, k), s, alpha, set);
    }
    blend_mask4_rest(bytes, i, pixels, mask, pattern);
}

const struct blend_kernels blend_kernels_sse2 = {fill, constant, mask1, mask4};

#endif
