// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2026 The GRAPHYX Authors

// libaac against packets with choices drawn by lot, whose sound is worked out here by the formulas
// of ISO 14496-3 as they stand; then cookies, and damage.

#include "encoder.h"

#include <stdio.h>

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

static double circle[8192]; // a cosine in as many steps as the formula can need

static double kaiser(uint32_t half, double alpha, uint32_t n)
{
    static double sums[2][1025];
    double *sum = sums[half == 128];
    if (sum[half] == 0) {
        double all = 0;
        for (uint32_t i = 0; i <= half; i++) {
            const double x = CIRCLE / 2 * alpha * sqrt(1 - pow(2.0 * i / half - 1, 2));
            double term = 1, value = 1;
            for (int k = 1; k < 60; k++) {
                term *= x * x / 4 / k / k;
                value += term;
            }
            all += value;
            sum[i] = all;
        }
    }
    return sqrt(sum[n] / sum[half]);
}

static double rise(uint32_t curve, uint32_t half, uint32_t n)
{
    return curve == 0 ? sin(CIRCLE / 4 * (n + 0.5) / half) : kaiser(half, half == 128 ? 6 : 4, n);
}

// 4.6.11.3: what one packet gives, 2,048 samples of which the second half waits for the next one.
static void expect_sound(const struct plan *p, const double *lines, uint32_t last_curve,
                         double *out)
{
    memset(out, 0, 2048 * sizeof *out);
    const uint32_t half = p->sequence == 2 ? 128 : 1024, whole = 2 * half;
    for (uint32_t w = 0; w < p->windows; w++) {
        const uint32_t at = p->sequence == 2 ? 448 + w * 128 : 0;
        for (uint32_t n = 0; n < whole; n++) {
            double sum = 0;
            for (uint32_t k = 0; k < half; k++) {
                const uint32_t steps = (2 * n + 1 + half) * (2 * k + 1); // of 4 * whole
                sum += lines[w * 128 + k] * circle[steps % (4 * whole) * (2048 / whole)];
            }
            double window;
            const uint32_t left = w == 0 ? last_curve : p->curve;
            if (n < half) {
                window = p->sequence != 3 ? rise(left, half, n)
                         : n < 448        ? 0
                         : n < 576        ? rise(left, 128, n - 448)
                                          : 1;
            }
            else {
                const uint32_t m = whole - 1 - n;
                window = p->sequence != 1 ? rise(p->curve, half, m)
                         : m < 448        ? 0
                         : m < 576        ? rise(p->curve, 128, m - 448)
                                          : 1;
            }
            out[at + n] += sum * window * 2 / whole / 32768;
        }
    }
}

static struct audio_aac *make(const struct audio_aac_info *info)
{
    struct audio_aac *aac = NULL;
    const size_t size = audio_aac_size(info);
    void *memory = aligned_alloc(64, (size + 63) / 64 * 64);
    if (memory != NULL) {
        aac = audio_aac_init(memory, info);
    }
    else {
        abort();
    }
    return aac;
}

// From memory that ends where the packet does.
static size_t decode(struct audio_aac *aac, const uint8_t *bytes, size_t size, float *samples,
                     bool *whole)
{
    uint8_t *exact = malloc(size > 0 ? size : 1);
    if (exact == NULL) {
        abort();
    }
    memcpy(exact, bytes, size);
    const size_t used = audio_aac_decode(aac, exact, size, samples, whole);
    free(exact);
    return used;
}

static const struct rate *rate_of(uint32_t hertz)
{
    const struct rate *rate = rates;
    while (rate->hertz != hertz) {
        rate++;
    }
    return rate;
}

static struct pen pen;
static struct sound sounds[AUDIO_AAC_CHANNELS];

static void check_sound(void)
{
    static double before[AUDIO_AAC_CHANNELS][1024], now[2048];
    static float samples[1024 * AUDIO_AAC_CHANNELS];
    for (uint32_t round = 0; round < 13 + 7; round++) {
        struct audio_aac_info info = {.object = AUDIO_AAC_LOW,
                                      .rate = rates[round % 13].hertz,
                                      .config = round < 13 ? 1 + round % 2 : round - 12};
        CHECK(audio_aac_complete(&info), "config %u", info.config);
        struct audio_aac *aac = make(&info);
        memset(before, 0, sizeof before);
        memset(sounds, 0, sizeof sounds);
        for (uint32_t k = 0; k < (round < 13 ? 12 : 3); k++) {
            uint32_t curves[AUDIO_AAC_CHANNELS];
            for (uint32_t c = 0; c < info.channels; c++) {
                curves[c] = sounds[c].plan.curve;
            }
            bool whole;
            const size_t size = draw_packet(&pen, &info, &rates[round % 13], sounds);
            CHECK(decode(aac, pen.bytes, size, samples, &whole) == size && whole,
                  "packet %u of round %u", k, round);
            for (uint32_t c = 0; c < info.channels; c++) {
                double worst = 0, loudest = 1e-3;
                expect_sound(&sounds[c].plan, sounds[c].lines, curves[c], now);
                for (uint32_t i = 0; i < 1024; i++) {
                    const double expected = now[i] + before[c][i];
                    const double wrong = fabs(expected - (double)samples[i * info.channels + c]);
                    worst = wrong > worst ? wrong : worst;
                    loudest = fabs(expected) > loudest ? fabs(expected) : loudest;
                }
                memcpy(before[c], now + 1024, sizeof before[c]);
                CHECK(worst < loudest * 2e-6, "packet %u, channel %u of round %u: %g of %g", k, c,
                      round, worst, loudest);
            }
        }
        free(aac);
    }
}

// Noise has the loudness that the packet says, in the band that it says.
static void check_noise(void)
{
    struct audio_aac_info info = {.object = AUDIO_AAC_LOW, .rate = 44100, .config = 2};
    static float samples[2048];
    const struct rate *rate = rate_of(44100);
    audio_aac_complete(&info);
    struct audio_aac *aac = make(&info);
    for (uint32_t same = 0; same < 2; same++) {
        pen.at = 0;
        put(&pen, 1, 3);
        put(&pen, 0, 4);
        put(&pen, 1, 1);
        put(&pen, 0, 4);
        put(&pen, 30, 6);
        put(&pen, 0, 1);
        put(&pen, same * 2, 2);
        for (uint32_t c = 0; c < 2; c++) {
            put(&pen, 150, 8);
            put(&pen, 0, 4);
            put(&pen, 29, 5);
            put(&pen, 13, 4);
            put(&pen, 1, 5);
            put(&pen, 256 - 60 + 48 - 4 * c, 9);
            put(&pen, 0, 3);
        }
        put(&pen, 7, 3);
        double energy[2] = {0}, product = 0;
        bool whole;
        for (uint32_t k = 0; k < 40; k++) {
            CHECK(decode(aac, pen.bytes, (pen.at + 7) / 8, samples, &whole) == (pen.at + 7) / 8 &&
                      whole,
                  "a packet of noise");
            for (uint32_t i = 0; i < 1024 && k > 0; i++) {
                energy[0] += (double)samples[2 * i] * samples[2 * i];
                energy[1] += (double)samples[2 * i + 1] * samples[2 * i + 1];
                product += (double)samples[2 * i] * samples[2 * i + 1];
            }
        }
        // Lines with a sum of squares E give a packet of samples with one of E / 2,048.
        const double expected = pow(2, 48 / 2.0) * 39 / 2048 / 32768 / 32768;
        CHECK(fabs(energy[0] / expected - 1) < 0.1 && fabs(energy[0] / energy[1] - 4) < 0.5,
              "loudness %g, not %g; the other %g", energy[0], expected, energy[1]);
        const double like = product / sqrt(energy[0] * energy[1]);
        CHECK(same != 0 ? like > 0.999 : fabs(like) < 0.2, "the two channels: %f", like);
    }
    CHECK(rate->long_ends[30] > rate->long_ends[29], "the band has lines");
    free(aac);

    with_noise = true;
    for (uint32_t k = 0; k < 200; k++) {
        static float many[1024 * AUDIO_AAC_CHANNELS];
        bool whole;
        if (k % 20 == 0) {
            memset(sounds, 0, sizeof sounds);
            info.config = 1 + k / 20 % 7;
            audio_aac_complete(&info);
            aac = make(&info);
        }
        const size_t size = draw_packet(&pen, &info, rate, sounds);
        CHECK(decode(aac, pen.bytes, size, many, &whole) == size && whole, "with noise %u", k);
        if (k % 20 == 19) {
            free(aac);
        }
    }
    with_noise = false;
}

static void check_cookies(void)
{
    static const struct {
        uint8_t bytes[40];
        uint32_t count, rate, whole_rate, channels;
    } good[] = {
        {{0x12, 0x10}, 2, 44100, 44100, 2},
        {{0x11, 0xb0}, 2, 48000, 48000, 6},
        {{0x15, 0x88}, 2, 8000, 8000, 1},
        {{0x17, 0x80, 0x2b, 0x11, 0x10}, 5, 22050, 22050, 2}, // a rate in full
        {{0x13, 0x90, 0x56, 0xe5, 0xa0}, 5, 22050, 44100, 2}, // and more behind it
        {{0x2b, 0x92, 0x08, 0x00}, 4, 22050, 44100, 2},
        // In the descriptors of an MPEG-4 file, with sizes of four bytes and of one
        {{3, 0x80, 0x80, 0x80, 0x22, 0, 1, 0, 4, 0x80, 0x80, 0x80, 0x14, 0x40, 0x15, 0, 0, 0,
          0, 0,    0,    0,    0,    0, 0, 0, 5, 0x80, 0x80, 0x80, 2,    0x12, 0x10, 6, 1, 2},
         36,
         44100,
         44100,
         2},
        {{3, 24, 0, 1, 0xe0, 0, 2, 1, 'x', 0, 3, 4, 17, 0x40, 0x15,
          0, 0,  0, 0, 0,    0, 0, 0, 0,   0, 0, 5, 2,  0x12, 0x10},
         30,
         44100,
         44100,
         2},
    };
    struct audio_aac_info info;
    for (size_t i = 0; i < sizeof good / sizeof *good; i++) {
        CHECK(
            audio_aac_read_info(good[i].bytes, good[i].count, &info) && info.rate == good[i].rate &&
                info.whole_rate == good[i].whole_rate && info.channels == good[i].channels,
            "cookie %zu: %u Hz, %u Hz, %u channels", i, info.rate, info.whole_rate, info.channels);
    }

    // Channels one by one: two at the front, one behind, and the low one.
    pen.at = 0;
    put(&pen, 2, 5);
    put(&pen, 4, 4);
    put(&pen, 0, 4 + 3);
    put(&pen, 0, 4);
    put(&pen, 1, 2);
    put(&pen, 4, 4);
    put(&pen, 1, 4);
    put(&pen, 0, 4);
    put(&pen, 1, 4);
    put(&pen, 1, 2);
    put(&pen, 0, 3 + 4 + 3);
    put(&pen, 1, 1);
    put(&pen, 0, 4 + 1 + 4 + 4);
    while (pen.at % 8 != 0) {
        put(&pen, 0, 1);
    }
    put(&pen, 2, 8);
    put(&pen, 0x4142, 16);
    CHECK(audio_aac_read_info(pen.bytes, pen.at / 8, &info) && info.channels == 4 &&
              info.element_count == 3 && info.elements[0] == 1 && info.elements[1] == 0 &&
              info.elements[2] == 3,
          "channels one by one: %u", info.channels);
    for (size_t size = 0; size < pen.at / 8; size++) {
        CHECK(!audio_aac_read_info(pen.bytes, size, &info), "cut to %zu bytes", size);
    }

    static const uint8_t bad[][3] = {
        {0x0a, 0x10}, // the main kind
        {0x12, 0x14}, // packets of 960 frames
        {0x16, 0x90}, // no such rate
        {0x12, 0x40}, // no such channels
        {0xf8, 0xe8}, // one of the newer kinds
    };
    for (size_t i = 0; i < sizeof bad / sizeof *bad; i++) {
        CHECK(!audio_aac_read_info(bad[i], 3, &info), "bad cookie %zu", i);
    }
}

static void check_damaged(void)
{
    struct audio_aac_info info = {.object = AUDIO_AAC_LOW, .rate = 48000, .config = 2};
    static float samples[2048];
    bool whole;
    audio_aac_complete(&info);
    struct audio_aac *aac = make(&info);
    with_noise = true;
    for (uint32_t k = 0; k < 400; k++) {
        memset(sounds, 0, sizeof sounds);
        const size_t size = draw_packet(&pen, &info, rate_of(48000), sounds);
        CHECK(decode(aac, pen.bytes, lot((uint32_t)size), samples, &whole) <= size && !whole,
              "a packet that is cut off");
        for (uint32_t i = 0; i < 4; i++) {
            pen.bytes[lot((uint32_t)size)] = (uint8_t)lot(256);
        }
        CHECK(decode(aac, pen.bytes, size, samples, &whole) <= size, "a damaged packet");
    }
    // Silence follows two that are lost.
    decode(aac, pen.bytes, 0, samples, &whole);
    decode(aac, pen.bytes, 0, samples, &whole);
    double sum = 0;
    for (uint32_t i = 0; i < 2048; i++) {
        sum += fabs((double)samples[i]);
    }
    CHECK(!whole && sum == 0, "nothing is left after two lost packets");

    // Two packets in a row, as in some ADTS files
    memset(sounds, 0, sizeof sounds);
    const size_t size = draw_packet(&pen, &info, rate_of(48000), sounds);
    uint8_t *both = malloc(2 * size);
    if (both == NULL) {
        abort();
    }
    memcpy(both, pen.bytes, size);
    memcpy(both + size, pen.bytes, size);
    CHECK(audio_aac_decode(aac, both, 2 * size, samples, &whole) == size && whole,
          "the first of two packets");
    free(both);
    free(aac);
}

// Packets that aac_fuzz found, each behind two bytes with its length. All of them can be read, and
// the filters of the last one turn its values into more than a float holds.
static const uint8_t too_loud[] = {
    0x00, 0x3e, 0x6d, 0xe1, 0xdf, 0xeb, 0xf5, 0xf8, 0x71, 0x78, 0x78, 0x7e, 0xb6, 0x1f, 0xf9, 0xe8,
    0x7e, 0x77, 0xf0, 0x73, 0x73, 0x7f, 0x77, 0x61, 0xa5, 0xea, 0xc3, 0xee, 0x5e, 0xd9, 0xf2, 0x76,
    0x93, 0xcb, 0xbb, 0xfb, 0x77, 0xfa, 0x4f, 0xa2, 0xfd, 0x5f, 0xa3, 0xf9, 0x2e, 0xf0, 0x33, 0x7f,
    0x50, 0x4e, 0x8f, 0x03, 0x6d, 0x20, 0xe4, 0xb4, 0x45, 0x12, 0xe8, 0x9a, 0x01, 0xfb, 0x85, 0x5e,
    0x01, 0x5a, 0x13, 0x36, 0x12, 0xa8, 0xc9, 0x34, 0x4d, 0x08, 0x83, 0xeb, 0xff, 0xff, 0x6f, 0xff,
    0x4f, 0xeb, 0xfe, 0x3f, 0xf8, 0xfb, 0x18, 0x1f, 0xd4, 0x0d, 0x0d, 0x0d, 0x0d, 0x0d, 0x0d, 0x0d,
    0x91, 0x91, 0x91, 0x91, 0x91, 0x91, 0x91, 0x91, 0x91, 0x91, 0x91, 0x91, 0x91, 0x91, 0x91, 0x0d,
    0x0d, 0x0d, 0x0d, 0x0d, 0x0d, 0x9f, 0x81, 0x78, 0xb9, 0x1e, 0x7f, 0x00, 0x00, 0x00, 0x1f, 0x7f,
    0xe9, 0xfe, 0x3a, 0xfd, 0x7c, 0x3e, 0x9b, 0xe7, 0xc0, 0x1e, 0x7f, 0xa8, 0xe7, 0x9f, 0xac, 0xc7,
    0x7f, 0xe9, 0xfe, 0x3a, 0xfd, 0x7c, 0x3e, 0xbc, 0xaa, 0x9b, 0xe7, 0xc0, 0xe7, 0xc0, 0xc0, 0x34,
    0xff, 0xf2, 0x9e, 0x1f, 0x8d, 0x1a, 0xbf, 0x7e, 0xb9, 0xf5, 0x1f, 0x6a, 0xed, 0x25, 0x08, 0x07,
    0xeb, 0x3a, 0xfd, 0x7c, 0x3e, 0xba, 0xbc, 0x7b, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xf4,
    0x9f, 0x81, 0x78, 0xb9, 0x1e, 0x7f, 0xa8, 0xac, 0xc7, 0x7f, 0xe9, 0xfe, 0x3a, 0xfd, 0x7c, 0x3e,
    0x9b, 0xe7, 0xc0, 0x1e, 0x7f, 0xa8, 0xe7, 0x9f, 0xac, 0xc7, 0x7f, 0xe9, 0xfe, 0xf9, 0x01, 0x7c,
    0x3e, 0xbc, 0xaa, 0x9b, 0xe7, 0xc0, 0xe7, 0xc0, 0xc0, 0xe7, 0xc0, 0x1f, 0x8d, 0x1a, 0xbf, 0x7e,
    0xb9, 0xf5, 0x1f, 0x6a, 0xed, 0x25, 0x08, 0x07, 0xeb, 0x3a, 0xfd, 0x7c, 0x3e, 0xba, 0xbc, 0x7b,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xf4, 0x9f, 0x81, 0x78, 0xb9, 0x1e, 0x7f, 0xa8, 0x9f,
    0xac, 0xc7, 0x7f, 0xe9, 0xfe, 0x3a, 0xfd, 0x7c, 0x3e, 0x9b, 0xe7, 0xc0, 0x1e, 0x7f, 0xa8, 0xe7,
    0x9f, 0xac, 0xc7, 0x7f, 0x04, 0x00, 0x00, 0x00, 0x7c, 0x3e, 0xbc, 0xaa, 0x9b, 0xe7, 0xe7, 0xc0,
};

static void check_too_loud(void)
{
    struct audio_aac_info info = {.object = AUDIO_AAC_LOW, .rate = 11025, .config = 1};
    static float samples[1024];
    bool whole = true;
    audio_aac_complete(&info);
    struct audio_aac *aac = make(&info);
    for (size_t at = 0; at + 2 <= sizeof too_loud;) {
        size_t size = (size_t)too_loud[at] << 8 | too_loud[at + 1];
        at += 2;
        size = size < sizeof too_loud - at ? size : sizeof too_loud - at;
        decode(aac, too_loud + at, size, samples, &whole);
        bool finite = true;
        for (uint32_t i = 0; i < 1024; i++) {
            finite &= isfinite(samples[i]) != 0;
        }
        CHECK(finite, "numbers from a packet that is too loud");
        at += size;
    }
    CHECK(!whole, "a packet that is too loud counts as damaged");
    free(aac);
}

int main(void)
{
    for (uint32_t i = 0; i < 8192; i++) {
        circle[i] = cos(CIRCLE * i / 8192);
    }
    check_sound();
    check_noise();
    check_cookies();
    check_damaged();
    check_too_loud();
    printf("aac: %lu checks, %lu failed\n", checks, failures);
    return failures != 0;
}
