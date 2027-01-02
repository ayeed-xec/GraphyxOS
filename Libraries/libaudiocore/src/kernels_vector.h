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
//   splat_f, splat_i, mul_f, add_i, and_i, shl_i, xor_i, to_float, quantize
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
};
