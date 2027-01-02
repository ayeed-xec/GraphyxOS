// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

#include "kernels.h"

#include "kernels_scalar.h"

#if defined(__x86_64__)
#include <cpuid.h>
#include <stdatomic.h>
#include <stdbool.h>
#endif

#define SCALAR(width, bytes)                                                                       \
    static void load##width(const uint8_t *source, float *target, size_t count,                    \
                            const struct audio_reader *r)                                          \
    {                                                                                              \
        scalar_load(source, bytes, target, count, r);                                              \
    }                                                                                              \
    static void store##width(const float *source, uint8_t *target, size_t count,                   \
                             const struct audio_quantizer *q)                                      \
    {                                                                                              \
        scalar_store(source, target, bytes, count, q);                                             \
    }

SCALAR(16, 2)
SCALAR(24, 3)
SCALAR(32, 4)

#define FILTER(name, number)                                                                       \
    static void name(const float *history, size_t stride, uint32_t channels, const float *row,     \
                     size_t taps, float *target)                                                   \
    {                                                                                              \
        for (uint32_t c = 0; c < channels; c++, history += stride) {                               \
            number sums[AUDIO_PARTIAL] = {0};                                                      \
            for (size_t i = 0; i < taps; i++) {                                                    \
                sums[i % AUDIO_PARTIAL] += (number)history[i] * (number)row[i];                    \
            }                                                                                      \
            for (size_t half = AUDIO_PARTIAL / 2; half > 0; half /= 2) {                           \
                for (size_t i = 0; i < half; i++) {                                                \
                    sums[i] += sums[i + half];                                                     \
                }                                                                                  \
            }                                                                                      \
            target[c] = (float)sums[0];                                                            \
        }                                                                                          \
    }

FILTER(filter, float)
FILTER(filter_fine, double)

const struct audio_kernels audio_kernels_scalar = {
    .name = "scalar",
    .load16 = load16,
    .load24 = load24,
    .load32 = load32,
    .store16 = store16,
    .store24 = store24,
    .store32 = store32,
    .filter = filter,
    .filter_fine = filter_fine,
};

#if defined(__x86_64__)
// The processor has AVX2, and the system saves its registers.
static bool find_avx2(void)
{
    uint32_t a, b, c, d;
    if (!__get_cpuid(1, &a, &b, &c, &d)) {
        return false;
    }
    const uint32_t osxsave = 1u << 27;
    const uint32_t avx = 1u << 28;
    if ((c & (osxsave | avx)) != (osxsave | avx)) {
        return false;
    }
    uint32_t enabled, upper;
    __asm__ volatile("xgetbv" : "=a"(enabled), "=d"(upper) : "c"(0));
    if ((enabled & 6) != 6) {
        return false;
    }
    return __get_cpuid_count(7, 0, &a, &b, &c, &d) && (b & (1u << 5));
}

static bool has_avx2(void)
{
    // Two threads that ask at once find the same answer.
    static _Atomic int known; // 0: not asked yet, 1: no, 2: yes
    int answer = atomic_load_explicit(&known, memory_order_relaxed);
    if (answer == 0) {
        answer = find_avx2() ? 2 : 1;
        atomic_store_explicit(&known, answer, memory_order_relaxed);
    }
    return answer == 2;
}
#endif

size_t audio_kernels_all(const struct audio_kernels *list[4])
{
    size_t count = 0;
    list[count++] = &audio_kernels_scalar;
#if defined(__x86_64__)
    list[count++] = &audio_kernels_sse2;
    if (has_avx2()) {
        list[count++] = &audio_kernels_avx2;
    }
#elif defined(__aarch64__)
    list[count++] = &audio_kernels_neon;
#endif
    return count;
}

const struct audio_kernels *audio_kernels(void)
{
#if defined(__x86_64__)
    return has_avx2() ? &audio_kernels_avx2 : &audio_kernels_sse2;
#elif defined(__aarch64__)
    return &audio_kernels_neon;
#else
    return &audio_kernels_scalar;
#endif
}
