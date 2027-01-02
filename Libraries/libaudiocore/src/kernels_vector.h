// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// The vector form of each loop, written once. A file that includes it has defined
//
//   LANES                       samples in a vector
//   TARGET                      the attribute of a function that uses them
//   vf, vi                      floats and 32-bit integers
//   load_f, store_f             unaligned
//   load_16, load_24, load_32   LANES samples, the upper bits of each lane 0
//   store_16, store_24, store_32
//   READS_24, WRITES_24         bytes that the 24-bit ones touch, which may be more than they use
//   splat_f, splat_i, mul_f, add_f, add_i, and_i, shl_i, xor_i, to_float, quantize
//   vd, zero_d, load_d, mul_d, add_d    LANES / 2 doubles; load_d makes them of floats
//   sum_d                       as sum_f
//   sum_f                       the lanes: the upper half added to the lower until one is left
//
// and NAME, the structure to make.

#define PASTE2(a, b) a##b
#define PASTE(a, b) PASTE2(a, b)
#define FUNCTION(name) PASTE(PASTE(NAME, _), name)

#define LOAD(width, bytes, reads)                                                                  \
    TARGET static void FUNCTION(load##width)(const uint8_t *source, float *target, size_t count,   \
                                             const struct audio_reader *r)                         \
    {                                                                                              \
        const vi mask = splat_i(r->mask);                                                          \
        const vi flips = splat_i(r->flip);                                                         \
        const vf scales = splat_f(r->scale);                                                       \
        size_t i = 0;                                                                              \
        for (; (count - i) * (bytes) >= (reads); i += LANES) {                                     \
            const vi bits =                                                                        \
                xor_i(and_i(shl_i(load_##width(source + i * (bytes)), r->shift), mask), flips);    \
            store_f(target + i, mul_f(to_float(bits), scales));                                    \
        }                                                                                          \
        scalar_load(source + i * (bytes), bytes, target + i, count - i, r);                        \
    }

#define STORE(width, bytes, writes)                                                                \
    TARGET static void FUNCTION(store##width)(const float *source, uint8_t *target, size_t count,  \
                                              const struct audio_quantizer *q)                     \
    {                                                                                              \
        const vf scales = splat_f(q->scale);                                                       \
        const vi low = splat_i((uint32_t)q->low);                                                  \
        const vi high = splat_i((uint32_t)q->high);                                                \
        const vi middle = splat_i(q->middle);                                                      \
        size_t i = 0;                                                                              \
        for (; (count - i) * (bytes) >= (writes); i += LANES) {                                    \
            const vi whole = quantize(mul_f(load_f(source + i), scales), low, high);               \
            store_##width(target + i * (bytes), shl_i(add_i(whole, middle), q->shift));            \
        }                                                                                          \
        scalar_store(source + i, target + i * (bytes), bytes, count - i, q);                       \
    }

LOAD(16, 2, 2 * LANES)
STORE(16, 2, 2 * LANES)
LOAD(32, 4, 4 * LANES)
STORE(32, 4, 4 * LANES)
#ifdef READS_24
LOAD(24, 3, READS_24)
STORE(24, 3, WRITES_24)
#else
static void FUNCTION(load24)(const uint8_t *source, float *target, size_t count,
                             const struct audio_reader *r)
{
    scalar_load(source, 3, target, count, r);
}
static void FUNCTION(store24)(const float *source, uint8_t *target, size_t count,
                              const struct audio_quantizer *q)
{
    scalar_store(source, target, 3, count, q);
}
#endif

#define PARTS (AUDIO_PARTIAL / LANES)

TARGET static inline float FUNCTION(reduce)(vf *sums)
{
    for (size_t half = PARTS / 2; half > 0; half /= 2) {
        for (size_t i = 0; i < half; i++) {
            sums[i] = add_f(sums[i], sums[i + half]);
        }
    }
    return sum_f(sums[0]);
}

// Two channels at once: one alone leaves the processor waiting for its sums.
TARGET static void FUNCTION(filter)(const float *history, size_t stride, uint32_t channels,
                                    const float *row, size_t taps, float *target)
{
    for (; channels >= 2; channels -= 2, history += 2 * stride, target += 2) {
        vf one[PARTS], two[PARTS];
        for (size_t k = 0; k < PARTS; k++) {
            one[k] = two[k] = splat_f(0.0f);
        }
        for (size_t i = 0; i < taps; i += AUDIO_PARTIAL) {
            for (size_t k = 0; k < PARTS; k++) {
                const size_t at = i + k * LANES;
                const vf factor = load_f(row + at);
                one[k] = add_f(one[k], mul_f(load_f(history + at), factor));
                two[k] = add_f(two[k], mul_f(load_f(history + stride + at), factor));
            }
        }
        target[0] = FUNCTION(reduce)(one);
        target[1] = FUNCTION(reduce)(two);
    }
    if (channels != 0) {
        vf one[PARTS];
        for (size_t k = 0; k < PARTS; k++) {
            one[k] = splat_f(0.0f);
        }
        for (size_t i = 0; i < taps; i += AUDIO_PARTIAL) {
            for (size_t k = 0; k < PARTS; k++) {
                const size_t at = i + k * LANES;
                one[k] = add_f(one[k], mul_f(load_f(history + at), load_f(row + at)));
            }
        }
        target[0] = FUNCTION(reduce)(one);
    }
}

TARGET static void FUNCTION(filter_fine)(const float *history, size_t stride, uint32_t channels,
                                         const float *row, size_t taps, float *target)
{
    for (uint32_t c = 0; c < channels; c++, history += stride) {
        vd sums[2 * PARTS];
        for (size_t k = 0; k < 2 * PARTS; k++) {
            sums[k] = zero_d();
        }
        for (size_t i = 0; i < taps; i += AUDIO_PARTIAL) {
            for (size_t k = 0; k < 2 * PARTS; k++) {
                const size_t at = i + k * (LANES / 2);
                sums[k] = add_d(sums[k], mul_d(load_d(history + at), load_d(row + at)));
            }
        }
        for (size_t half = PARTS; half > 0; half /= 2) {
            for (size_t i = 0; i < half; i++) {
                sums[i] = add_d(sums[i], sums[i + half]);
            }
        }
        target[c] = (float)sum_d(sums[0]);
    }
}

const struct audio_kernels PASTE(audio_kernels_, NAME) = {
#define STRING2(a) #a
#define STRING(a) STRING2(a)
    .name = STRING(NAME),
    .load16 = FUNCTION(load16),
    .load24 = FUNCTION(load24),
    .load32 = FUNCTION(load32),
    .store16 = FUNCTION(store16),
    .store24 = FUNCTION(store24),
    .store32 = FUNCTION(store32),
    .filter = FUNCTION(filter),
    .filter_fine = FUNCTION(filter_fine),
};
