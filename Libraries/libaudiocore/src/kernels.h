// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// The loops that have vector forms. Integers pass through here with their bits at the top of 32
// ("left-aligned"), so that one pair of loops serves every width.

#ifndef AUDIO_KERNELS_H
#define AUDIO_KERNELS_H

#include <stddef.h>
#include <stdint.h>

#define AUDIO_PARTIAL 16u

// How an integer becomes a float: (((bits << shift) & mask) ^ flip) * scale.
struct audio_reader {
    uint32_t shift;
    uint32_t mask; // the bits that count
    uint32_t flip; // the top bit of unsigned samples
    float scale;
};

// How a float becomes an integer: times `scale`, rounded, limited to `low` and `high`, `middle`
// added for unsigned samples, moved up by `shift`.
struct audio_quantizer {
    float scale;
    int32_t low;
    int32_t high;
    uint32_t middle;
    uint32_t shift;
};

struct audio_kernels {
    const char *name;
    // Little-endian samples of 2, 3 or 4 bytes.
    void (*load16)(const uint8_t *source, float *target, size_t count,
                   const struct audio_reader *reader);
    void (*load24)(const uint8_t *source, float *target, size_t count,
                   const struct audio_reader *reader);
    void (*load32)(const uint8_t *source, float *target, size_t count,
                   const struct audio_reader *reader);
    void (*store16)(const float *source, uint8_t *target, size_t count,
                    const struct audio_quantizer *quantizer);
    void (*store24)(const float *source, uint8_t *target, size_t count,
                    const struct audio_quantizer *quantizer);
    void (*store32)(const float *source, uint8_t *target, size_t count,
                    const struct audio_quantizer *quantizer);
    // For each channel c, the sum of history[c * stride + i] * row[i] over `taps`, a multiple of
    // AUDIO_PARTIAL. It is AUDIO_PARTIAL sums side by side, of which the upper half is then added
    // to the lower until one is left, so that every form rounds in the same places.
    void (*filter)(const float *history, size_t stride, uint32_t channels, const float *row,
                   size_t taps, float *target);
    // The same with products and sums of double precision: those of floats have a noise of their
    // own near -140 dB.
    void (*filter_fine)(const float *history, size_t stride, uint32_t channels, const float *row,
                        size_t taps, float *target);
};

extern const struct audio_kernels audio_kernels_scalar;
#if defined(__x86_64__)
extern const struct audio_kernels audio_kernels_sse2;
extern const struct audio_kernels audio_kernels_avx2;
#elif defined(__aarch64__)
extern const struct audio_kernels audio_kernels_neon;
#endif

// The best that this processor has. The answer never changes.
const struct audio_kernels *audio_kernels(void);

// Every form that this processor can run, the scalar one first. For the tests.
size_t audio_kernels_all(const struct audio_kernels *list[4]);

#endif
