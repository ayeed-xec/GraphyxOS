// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// Formats and the conversion of samples in libaudiocore. What is expected is computed here, in
// double precision and a byte at a time, from the definitions in Docs/spec/audio.md and G.711;
// every vector form is compared with the scalar one.

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "audio_convert.h"
#include "kernels.h"

static unsigned long checks, failures;

#define CHECK(condition, ...)                                                                      \
    do {                                                                                           \
        checks++;                                                                                  \
        if (!(condition)) {                                                                        \
            failures++;                                                                            \
            if (failures <= 20) {                                                                  \
                printf("line %d: ", __LINE__);                                                     \
                printf(__VA_ARGS__);                                                               \
                printf("\n");                                                                      \
            }                                                                                      \
        }                                                                                          \
    } while (0)

static uint64_t state = 0x9e3779b97f4a7c15;
static uint32_t any(void)
{
    state ^= state << 13;
    state ^= state >> 7;
    state ^= state << 17;
    return (uint32_t)(state >> 16);
}

// Memory of exactly this size, so that the address sanitizer sees one byte too many.
static void *exactly(size_t size)
{
    void *memory = malloc(size ? size : 1);
    if (memory == NULL) {
        abort();
    }
    return memory;
}

static uint32_t float_bits(float value)
{
    uint32_t bits;
    memcpy(&bits, &value, 4);
    return bits;
}

static float any_float(void)
{
    const uint32_t choice = any() % 16;
    if (choice == 0) { // any bits at all
        const uint32_t bits = any();
        float value;
        memcpy(&value, &bits, 4);
        return value;
    }
    if (choice == 1) {
        static const float special[] = {0.0f,    -0.0f,    1.0f,     -1.0f,          0x1.fffffep-1f,
                                        2.0f,    -2.0f,    INFINITY, -INFINITY,      0x1p-149f,
                                        0x1p31f, -0x1p31f, NAN,      0.5f / 32768.0f};
        return special[any() % (sizeof special / sizeof *special)];
    }
    return ((float)(any() & 0xffffff) / 0x1p23f - 1.0f) * (choice == 2 ? 1.5f : 1.0f);
}

// --- what a sample is, the slow way -------------------------------------------------------------

static uint64_t slow_read(const struct audio_format *f, const uint8_t *bytes)
{
    uint64_t value = 0;
    for (unsigned i = 0; i < f->bytes; i++) {
        value |= (uint64_t)bytes[f->big_endian ? f->bytes - 1 - i : i] << (8 * i);
    }
    return value;
}

static double slow_value(const struct audio_format *f, const uint8_t *bytes)
{
    const uint64_t raw = slow_read(f, bytes);
    if (f->encoding == AUDIO_FLOAT && f->bytes == 4) {
        const uint32_t bits = (uint32_t)raw;
        float value;
        memcpy(&value, &bits, 4);
        return (double)value;
    }
    if (f->encoding == AUDIO_FLOAT) {
        double value;
        memcpy(&value, &raw, 8);
        return value;
    }
    const unsigned low = f->aligned_high ? f->bytes * 8u - f->bits : 0;
    int64_t whole = (int64_t)((raw >> low) & ((UINT64_C(1) << f->bits) - 1));
    const int64_t half = INT64_C(1) << (f->bits - 1);
    if (f->encoding == AUDIO_UNSIGNED) {
        whole -= half;
    }
    else if (whole >= half) {
        whole -= 2 * half;
    }
    return ldexp((double)whole, f->fraction ? -f->fraction : 1 - f->bits);
}

static int64_t slow_whole(const struct audio_format *f, float value)
{
    const double scaled = ldexp((double)value, f->fraction ? f->fraction : f->bits - 1);
    const double half = ldexp(1.0, f->bits - 1);
    if (isnan(scaled)) {
        return 0;
    }
    return (int64_t)(scaled >= half - 1 ? half - 1 : scaled <= -half ? -half : nearbyint(scaled));
}

static struct audio_format integer(enum audio_encoding encoding, unsigned bytes, unsigned bits)
{
    return (struct audio_format){.encoding = encoding,
                                 .bytes = (uint8_t)bytes,
                                 .bits = (uint8_t)bits,
                                 .interleaved = true,
                                 .channels = 1,
                                 .frame_bytes = bytes,
                                 .rate = 48000};
}

// --- the tests ----------------------------------------------------------------------------------

// Each integer of 8, 16 and 24 bits is itself after the way through float, in each vector form.
static void check_round_trip(void)
{
    const struct audio_kernels *forms[4];
    const size_t count = audio_kernels_all(forms);
    enum { SOME = 1 << 16 };
    uint8_t *bytes = exactly(SOME * 3);
    uint8_t *back = exactly(SOME * 3);
    float *floats = exactly(SOME * sizeof(float));

    const struct audio_reader r24 = {8, 0xffffffff, 0, 0x1p-31f};
    const struct audio_reader r16 = {16, 0xffffffff, 0, 0x1p-31f};
    const struct audio_quantizer q24 = {0x1p23f, -0x800000, 0x7fffff, 0, 0};
    const struct audio_quantizer q16 = {0x1p15f, -0x8000, 0x7fff, 0, 0};
    for (size_t form = 0; form < count; form++) {
        for (uint32_t high = 0; high < 256; high++) {
            for (uint32_t i = 0; i < SOME; i++) {
                bytes[3 * i] = (uint8_t)i;
                bytes[3 * i + 1] = (uint8_t)(i >> 8);
                bytes[3 * i + 2] = (uint8_t)high;
            }
            forms[form]->load24(bytes, floats, SOME, &r24);
            forms[form]->store24(floats, back, SOME, &q24);
            CHECK(memcmp(bytes, back, SOME * 3) == 0, "%s: 24 bits, high byte %u",
                  forms[form]->name, high);
            const int32_t whole = (int32_t)(high << 24 | 0x123400) >> 8;
            CHECK(floats[0x1234] == ldexpf((float)whole, -23), "%s: value of 24 bits",
                  forms[form]->name);
        }
        for (uint32_t i = 0; i < SOME; i++) {
            bytes[2 * i] = (uint8_t)i;
            bytes[2 * i + 1] = (uint8_t)(i >> 8);
        }
        forms[form]->load16(bytes, floats, SOME, &r16);
        forms[form]->store16(floats, back, SOME, &q16);
        CHECK(memcmp(bytes, back, SOME * 2) == 0, "%s: 16 bits", forms[form]->name);
    }
    free(bytes);
    free(back);
    free(floats);
}

// Every width, place, sign and order of bytes, against the slow way, at all small lengths.
static void check_format(const struct audio_format *f)
{
    for (size_t count = 0; count < 40; count++) {
        const size_t samples = count < 36 ? count : 200 + any() % 400;
        uint8_t *bytes = exactly(samples * f->bytes + 1);
        uint8_t *at = bytes + 1; // never aligned
        float *floats = exactly(samples * sizeof(float));
        for (size_t i = 0; i < samples * f->bytes; i++) {
            at[i] = (uint8_t)any();
        }
        audio_to_float(f, at, floats, samples);
        for (size_t i = 0; i < samples; i++) {
            const double exact = slow_value(f, at + i * f->bytes);
            CHECK(float_bits(floats[i]) == float_bits((float)exact) || isnan(exact),
                  "encoding %d, %u bits in %u: %a is %a", f->encoding, f->bits, f->bytes,
                  (double)floats[i], exact);
        }
        for (size_t i = 0; i < samples; i++) {
            floats[i] = any_float();
        }
        audio_from_float(f, floats, at, samples);
        for (size_t i = 0; i < samples; i++) {
            const uint64_t raw = slow_read(f, at + i * f->bytes);
            if (f->encoding == AUDIO_FLOAT) {
                const double kept = slow_value(f, at + i * f->bytes);
                CHECK(kept == (double)floats[i] || (isnan(kept) && isnan(floats[i])),
                      "%u-bit float", f->bits);
                continue;
            }
            const unsigned low = f->aligned_high ? f->bytes * 8u - f->bits : 0;
            uint64_t want = (uint64_t)slow_whole(f, floats[i]);
            if (f->encoding == AUDIO_UNSIGNED) {
                want += UINT64_C(1) << (f->bits - 1);
            }
            want = (want << low) & ((UINT64_C(1) << (8 * f->bytes)) - 1);
            // Below 32 bits of a signed low-aligned sample the sign goes on to the top.
            CHECK(raw == want, "encoding %d, %u bits in %u, from %a: %llx is not %llx", f->encoding,
                  f->bits, f->bytes, (double)floats[i], (unsigned long long)raw,
                  (unsigned long long)want);
        }
        free(bytes);
        free(floats);
    }
}

static void check_formats(void)
{
    for (unsigned order = 0; order < 2; order++) {
        for (unsigned bytes = 1; bytes <= 4; bytes++) {
            for (unsigned bits = 8; bits <= bytes * 8; bits++) {
                for (unsigned kind = 0; kind < 4; kind++) {
                    struct audio_format f =
                        integer(kind & 1 ? AUDIO_UNSIGNED : AUDIO_SIGNED, bytes, bits);
                    f.big_endian = order && bytes > 1;
                    f.aligned_high = (kind & 2) && bits != bytes * 8;
                    check_format(&f);
                }
            }
        }
        for (unsigned bytes = 4; bytes <= 8; bytes += 4) {
            struct audio_format f = integer(AUDIO_FLOAT, bytes, bytes * 8);
            f.big_endian = order;
            check_format(&f);
        }
        struct audio_format fixed = integer(AUDIO_SIGNED, 4, 32);
        fixed.fraction = 24;
        fixed.big_endian = order;
        check_format(&fixed);
    }
}

// The vector forms at every length, with any bits.
static void check_forms(void)
{
    const struct audio_kernels *forms[4];
    const size_t count = audio_kernels_all(forms);
    const struct audio_kernels *scalar = forms[0];
    for (size_t form = 1; form < count; form++) {
        const struct audio_kernels *vector = forms[form];
        for (unsigned round = 0; round < 3000; round++) {
            const size_t samples = round < 200 ? round / 2 : any() % 100;
            const unsigned bits = 8 + any() % 25;
            const struct audio_quantizer q = {
                .scale = ldexpf(1.0f, (int)bits - 1),
                .low = (int32_t) - (INT64_C(1) << (bits - 1)),
                .high = (int32_t)((INT64_C(1) << (bits - 1)) - 1),
                .middle = any() & 1 ? 1u << (bits - 1) : 0,
                .shift = any() % (33 - bits),
            };
            uint8_t *bytes = exactly(samples * 4);
            float *one = exactly(samples * 8);
            float *two = exactly(samples * 8);
            for (size_t i = 0; i < samples * 4; i++) {
                bytes[i] = (uint8_t)any();
            }
            const struct audio_reader r = {any() % 25, any(), any() & 1 ? 0x80000000u : 0,
                                           0x1p-31f};
            for (size_t width = 2; width <= 4; width++) {
                void (*const load)(const uint8_t *, float *, size_t, const struct audio_reader *) =
                    width == 2   ? vector->load16
                    : width == 3 ? vector->load24
                                 : vector->load32;
                void (*const plain)(const uint8_t *, float *, size_t, const struct audio_reader *) =
                    width == 2   ? scalar->load16
                    : width == 3 ? scalar->load24
                                 : scalar->load32;
                uint8_t *from = exactly(samples * width);
                memcpy(from, bytes, samples * width);
                plain(from, one, samples, &r);
                load(from, two, samples, &r);
                CHECK(memcmp(one, two, samples * 4) == 0, "%s: load of %zu bytes", vector->name,
                      width);
                free(from);

                void (*const store)(const float *, uint8_t *, size_t,
                                    const struct audio_quantizer *) = width == 2 ? vector->store16
                                                                      : width == 3
                                                                          ? vector->store24
                                                                          : vector->store32;
                void (*const slow)(const float *, uint8_t *, size_t,
                                   const struct audio_quantizer *) = width == 2   ? scalar->store16
                                                                     : width == 3 ? scalar->store24
                                                                                  : scalar->store32;
                float *source = exactly(samples * 4);
                for (size_t i = 0; i < samples; i++) {
                    source[i] = any_float();
                }
                uint8_t *a = exactly(samples * width);
                uint8_t *b = exactly(samples * width);
                slow(source, a, samples, &q);
                store(source, b, samples, &q);
                CHECK(memcmp(a, b, samples * width) == 0, "%s: store of %zu bytes, %u bits",
                      vector->name, width, bits);
                free(source);
                free(a);
                free(b);
            }

            free(bytes);
            free(one);
            free(two);
        }
    }
}

// G.711: known codes, every code back to itself, and the standard's code for every value.
static void check_g711(void)
{
    static const struct {
        enum audio_encoding encoding;
        uint8_t code;
        int value;
    } known[] = {
        {AUDIO_ULAW, 0x00, -32124}, {AUDIO_ULAW, 0x80, 32124}, {AUDIO_ULAW, 0xff, 0},
        {AUDIO_ULAW, 0x7f, 0},      {AUDIO_ULAW, 0xfe, 8},     {AUDIO_ULAW, 0xef, 132},
        {AUDIO_ALAW, 0xd5, 8},      {AUDIO_ALAW, 0x55, -8},    {AUDIO_ALAW, 0xaa, 32256},
        {AUDIO_ALAW, 0x2a, -32256}, {AUDIO_ALAW, 0xc5, 264},
    };
    for (size_t i = 0; i < sizeof known / sizeof *known; i++) {
        const struct audio_format f = integer(known[i].encoding, 1, 8);
        float value;
        audio_to_float(&f, &known[i].code, &value, 1);
        CHECK(value == (float)known[i].value / 32768.0f, "G.711 %d: %02x is %g", known[i].encoding,
              known[i].code, (double)value * 32768);
    }
    for (int law = 0; law < 2; law++) {
        const struct audio_format f = integer(law ? AUDIO_ALAW : AUDIO_ULAW, 1, 8);
        uint8_t codes[256], back[256];
        float values[256];
        for (unsigned i = 0; i < 256; i++) {
            codes[i] = (uint8_t)i;
        }
        audio_to_float(&f, codes, values, 256);
        audio_from_float(&f, values, back, 256);
        for (unsigned i = 0; i < 256; i++) {
            // Mu-law has two codes for zero, and answers with the positive one.
            CHECK(back[i] == codes[i] || (!law && codes[i] == 0x7f && back[i] == 0xff),
                  "law %d: code %02x came back as %02x", law, codes[i], back[i]);
        }
        // The decision values of the standard's tables: steps of one width, 16 to a segment, each
        // segment twice as wide as the one before. The first of mu-law is half a step.
        int starts[128];
        int width = law ? 16 : 8, at = 0;
        for (int i = 0; i < 128; i++) {
            starts[i] = at;
            at += !law && i == 0 ? width / 2 : width;
            if (i % 16 == 15 && !(law && i == 15)) {
                width *= 2;
            }
        }
        CHECK(at == (law ? 32768 : 32636), "law %d ends at %d", law, at);
        for (int value = -32768; value < 32768; value++) {
            const float sample = (float)value / 32768.0f;
            uint8_t code;
            audio_from_float(&f, &sample, &code, 1);
            const int size = value >= 0 ? value : law ? -value - 1 : -value;
            int step = 127;
            while (starts[step] > size) {
                step--;
            }
            const int want =
                law ? (step | (value < 0 ? 0 : 128)) ^ 0x55 : (value < 0 ? 0x7f : 0xff) - step;
            CHECK(code == want, "law %d: %d is %02x, not %02x", law, value, code, want);
        }
    }
}

static void check_interleave(void)
{
    for (uint32_t channels = 1; channels <= 9; channels++) {
        enum { FRAMES = 37 };
        float *apart[9], *back[9];
        for (uint32_t c = 0; c < channels; c++) {
            apart[c] = exactly(FRAMES * 4);
            back[c] = exactly(FRAMES * 4);
            for (unsigned i = 0; i < FRAMES; i++) {
                apart[c][i] = (float)(c * 100 + i);
            }
        }
        float *together = exactly(FRAMES * 4 * channels);
        audio_interleave((const float *const *)apart, channels, together, FRAMES);
        audio_deinterleave(together, channels, back, FRAMES);
        for (uint32_t c = 0; c < channels; c++) {
            CHECK(together[c] == (float)(c * 100), "first frame of %u channels", channels);
            CHECK(memcmp(apart[c], back[c], FRAMES * 4) == 0, "channel %u of %u", c, channels);
            free(apart[c]);
            free(back[c]);
        }
        free(together);
    }
}

// --- descriptions -------------------------------------------------------------------------------

static struct audio_description pcm(uint32_t flags, uint32_t bytes, uint32_t bits,
                                    uint32_t channels)
{
    const uint32_t frame = flags & AUDIO_FLAG_NON_INTERLEAVED ? bytes : bytes * channels;
    return (struct audio_description){
        48000, AUDIO_ID_LINEAR_PCM, flags, frame, 1, frame, channels, bits, 0};
}

static void check_descriptions(void)
{
    enum {
        PACKED_INT = AUDIO_FLAG_SIGNED_INTEGER | AUDIO_FLAG_PACKED,
        PACKED_FLOAT = AUDIO_FLAG_FLOAT | AUDIO_FLAG_PACKED,
    };
    struct audio_format f;
    struct audio_description d = pcm(PACKED_INT, 2, 16, 2);
    CHECK(audio_format_read(&d, &f) && f.encoding == AUDIO_SIGNED && f.bytes == 2 &&
              f.channels == 2 && f.frame_bytes == 4 && f.interleaved,
          "16-bit stereo");
    d = pcm(PACKED_FLOAT | AUDIO_FLAG_NON_INTERLEAVED, 4, 32, 6);
    CHECK(audio_format_read(&d, &f) && f.encoding == AUDIO_FLOAT && f.frame_bytes == 4 &&
              f.channels == 6 && !f.interleaved,
          "six channels of floats apart");
    d = pcm(AUDIO_FLAG_SIGNED_INTEGER | AUDIO_FLAG_ALIGNED_HIGH, 4, 24, 2);
    CHECK(audio_format_read(&d, &f) && f.aligned_high && f.bits == 24 && f.bytes == 4, "24 in 32");
    d = pcm(AUDIO_FLAG_SIGNED_INTEGER | 24u << AUDIO_FLAG_FRACTION_SHIFT, 4, 32, 2);
    CHECK(audio_format_read(&d, &f) && f.fraction == 24, "8.24");

    static const struct {
        const char *what;
        uint32_t flags, bytes, bits;
    } wrong[] = {
        {"more bits than bytes", PACKED_INT, 2, 24},
        {"packed with a gap", PACKED_INT, 4, 24},
        {"a float of 16 bits", AUDIO_FLAG_FLOAT, 2, 16},
        {"a float of 32 bits in 8 bytes", AUDIO_FLAG_FLOAT, 8, 32},
        {"an integer of 64 bits", AUDIO_FLAG_SIGNED_INTEGER, 8, 64},
        {"4 bits", AUDIO_FLAG_SIGNED_INTEGER, 1, 4},
        {"no bits", AUDIO_FLAG_SIGNED_INTEGER, 2, 0},
        {"a point left of the number", AUDIO_FLAG_SIGNED_INTEGER | 16u << 7, 2, 16},
        {"a float with a point", AUDIO_FLAG_FLOAT | 1u << 7, 4, 32},
    };
    for (size_t i = 0; i < sizeof wrong / sizeof *wrong; i++) {
        d = pcm(wrong[i].flags, wrong[i].bytes, wrong[i].bits, 2);
        CHECK(!audio_format_read(&d, &f), "accepted: %s", wrong[i].what);
    }
    const struct audio_description good = pcm(PACKED_INT, 2, 16, 2);
#define REFUSED(field, value)                                                                      \
    do {                                                                                           \
        d = good;                                                                                  \
        d.field = value;                                                                           \
        CHECK(!audio_format_read(&d, &f), "accepted: %s = %s", #field, #value);                    \
    } while (0)
    REFUSED(sample_rate, -1);
    REFUSED(sample_rate, (double)NAN);
    REFUSED(sample_rate, (double)INFINITY);
    REFUSED(format_id, 0x61616320); // 'aac '
    REFUSED(channels_per_frame, 0);
    REFUSED(channels_per_frame, 3);
    REFUSED(channels_per_frame, 0xffffffff);
    REFUSED(frames_per_packet, 2);
    REFUSED(bytes_per_packet, 8);
    REFUSED(bytes_per_frame, 0);

    // Anything that is accepted is complete, can be described, and is read back the same.
    unsigned accepted = 0;
    for (unsigned i = 0; i < 2000000; i++) {
        const uint32_t channels = any() % 9;
        const uint32_t bytes = any() % 9;
        const uint32_t frame = any() % 4 ? bytes * channels : bytes;
        static const uint32_t ids[] = {AUDIO_ID_LINEAR_PCM, AUDIO_ID_ULAW, AUDIO_ID_ALAW, 0};
        d = (struct audio_description){
            any(), ids[any() % 4], any() & (any() & 1 ? 0xffffffff : 0x7f),          frame, 1,
            frame, channels,       any() % 5 * 8 + (any() % 4 == 0 ? any() % 8 : 0), 0};
        d.sample_rate = any() % 200000;
        if (!audio_format_read(&d, &f)) {
            continue;
        }
        accepted++;
        struct audio_format again;
        const struct audio_description out = audio_format_describe(&f);
        const bool same = audio_format_read(&out, &again) && again.encoding == f.encoding &&
                          again.bytes == f.bytes && again.bits == f.bits &&
                          again.fraction == f.fraction && again.big_endian == f.big_endian &&
                          again.aligned_high == f.aligned_high &&
                          again.interleaved == f.interleaved && again.channels == f.channels &&
                          again.frame_bytes == f.frame_bytes && again.rate == f.rate;
        CHECK(same, "a description of flags %x, %u bits is not read back", d.format_flags,
              d.bits_per_channel);
        CHECK(f.frame_bytes == f.bytes * (f.interleaved ? f.channels : 1), "size of a frame");
    }
    CHECK(accepted > 1000, "only %u descriptions were accepted", accepted);
}

int main(void)
{
    check_round_trip();
    check_forms();
    const struct audio_kernels *forms[4];
    const size_t count = audio_kernels_all(forms);
    printf("audiocore_convert:");
    for (size_t i = 0; i < count; i++) {
        printf(" %s", forms[i]->name);
    }
    printf(": %lu checks, %lu failed\n", checks, failures);

    // From here on nothing depends on which forms this processor has.
    checks = 0;
    state = 0x2545f4914f6cdd1d;
    check_formats();
    check_g711();
    check_interleave();
    check_descriptions();
    printf("audiocore_convert: %lu checks, %lu failed\n", checks, failures);
    return failures != 0;
}
