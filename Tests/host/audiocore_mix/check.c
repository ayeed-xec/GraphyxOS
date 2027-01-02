// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// Mixing, volume, tails and dither of libaudiocore against the same sums done one sample at a time,
// and the noise of the dither against what a triangle has.

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "audio_convert.h"
#include "audio_mix.h"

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
static float any_sample(void)
{
    return (float)(any() & 0xffffff) / 0x1p23f - 1.0f;
}

static float *samples(size_t count)
{
    float *memory = malloc(count ? count * sizeof(float) : 1);
    if (memory == NULL) {
        abort();
    }
    return memory;
}

static void check_gain(void)
{
    struct audio_gain gain;
    audio_gain_init(&gain, 1.0f);
    CHECK(audio_gain_is_one(&gain), "one");
    audio_gain_move(&gain, 0.5f, 4);
    CHECK(audio_gain_now(&gain) == 1.0f && !audio_gain_is_one(&gain), "a move begins where it is");
    float line[8] = {1, 1, 1, 1, 1, 1, 1, 1};
    audio_scale(line, 1, 8, &gain);
    static const float want[8] = {0.875f, 0.75f, 0.625f, 0.5f, 0.5f, 0.5f, 0.5f, 0.5f};
    CHECK(memcmp(line, want, sizeof want) == 0, "a straight line");

    audio_gain_move(&gain, 1.0f, 4);
    float two[4] = {1, 1, 1, 1};
    audio_scale(two, 2, 2, &gain);
    CHECK(two[0] == 0.625f && two[1] == 0.625f && two[2] == 0.75f && two[3] == 0.75f,
          "channels move together");
    audio_gain_move(&gain, 0.0f, 3);
    CHECK(audio_gain_now(&gain) == 0.75f, "a move in the middle of a move has no step");

    audio_gain_move(&gain, NAN, 0);
    CHECK(audio_gain_now(&gain) == 0.0f, "no number");
    audio_gain_move(&gain, -1.0f, 0);
    CHECK(audio_gain_now(&gain) == 0.0f, "below 0");
}

// However the sound is cut, the sum is that of one sample after the other.
static void check_mix(void)
{
    enum { FRAMES = 700 };
    for (uint32_t channels = 1; channels <= 8; channels++) {
        for (unsigned round = 0; round < 60; round++) {
            const size_t count = FRAMES * channels;
            float *source = samples(count), *sum = samples(count), *want = samples(count);
            for (size_t i = 0; i < count; i++) {
                source[i] = any_sample();
                sum[i] = want[i] = any_sample();
            }
            const float from = round % 3 ? (float)(any() % 1000) / 500.0f : 1.0f;
            const float to = round % 4 ? (float)(any() % 1000) / 500.0f : (float)(round % 8 == 0);
            const uint32_t way = round % 5 ? any() % 900 : 0;
            struct audio_gain gain;
            audio_gain_init(&gain, from);
            audio_gain_move(&gain, to, way);

            for (size_t i = 0; i < FRAMES; i++) {
                const float now =
                    i + 1 < way ? from + (to - from) * ((float)(i + 1) / (float)way) : to;
                for (uint32_t c = 0; c < channels; c++) {
                    want[i * channels + c] += source[i * channels + c] * now;
                }
            }
            for (size_t at = 0; at < FRAMES;) {
                size_t some = any() % 97;
                some = some > FRAMES - at ? FRAMES - at : some;
                audio_mix(sum + at * channels, source + at * channels, channels, some, &gain);
                at += some;
            }
            double worst = 0;
            for (size_t i = 0; i < count; i++) {
                worst = fmax(worst, fabs((double)sum[i] - (double)want[i]));
            }
            CHECK(worst <= 0x1p-23, "%u channels, %g to %g in %u: off by %g", channels,
                  (double)from, (double)to, way, worst);
            free(source);
            free(sum);
            free(want);
        }
    }
}

static void check_nonsense(void)
{
    static const float source[] = {NAN,       -NAN, INFINITY, -INFINITY, 1e38f, -1e38f,
                                   0x1p-149f, 0.5f, 63.0f,    -65.0f,    1.0f};
    static const float want[] = {0, 0, 64, -64, 64, -64, 0x1p-149f, 0.5f, 63, -64, 1};
    enum { COUNT = sizeof source / sizeof *source };
    for (size_t first = 0; first < COUNT; first++) {
        float sum[COUNT] = {0};
        struct audio_gain gain;
        audio_gain_init(&gain, 1.0f);
        audio_mix(sum, source + first, 1, COUNT - first, &gain);
        CHECK(memcmp(sum, want + first, (COUNT - first) * sizeof(float)) == 0, "any bits");
    }
    float sum[40];
    float bad[40];
    for (size_t i = 0; i < 40; i++) {
        sum[i] = 0.25f;
        const uint32_t bits = any();
        memcpy(&bad[i], &bits, 4);
    }
    struct audio_gain gain;
    audio_gain_init(&gain, 0.0f);
    audio_mix(sum, bad, 2, 20, &gain);
    bool same = true;
    for (size_t i = 0; i < 40; i++) {
        same = same && sum[i] == 0.25f;
    }
    CHECK(same, "nothing is added at volume 0");
}

static void check_tail(void)
{
    const float last[2] = {1.0f, -0.5f};
    float sum[2 * 100] = {0};
    uint32_t place = 0;
    for (size_t at = 0; at < 100; at += 10) {
        place = audio_mix_tail(sum + 2 * at, last, 2, 10, place);
    }
    CHECK(place == AUDIO_TAIL, "the tail ends");
    bool falls = sum[0] < 1.0f && sum[0] > 0.98f;
    for (size_t i = 1; i < 100; i++) {
        falls =
            falls && (i < AUDIO_TAIL ? sum[2 * i - 2] - sum[2 * i] == 1.0f / 64 : sum[2 * i] == 0);
        falls = falls && sum[2 * i + 1] == -0.5f * sum[2 * i];
    }
    CHECK(falls, "a straight line to 0 that stays there");
}

static void check_dither(void)
{
    enum { COUNT = 1 << 18 };
    static float line[COUNT];
    static int16_t whole[COUNT];
    const struct audio_format format = {.encoding = AUDIO_SIGNED, .bytes = 2, .bits = 16};
    const double step = 1.0 / 32768;
    uint32_t place = 12345;
    for (int part = 0; part <= 8; part++) {
        const float value = (float)(100 + part / 8.0) * (float)step;
        for (size_t i = 0; i < COUNT; i++) {
            line[i] = value;
        }
        audio_dither(line, COUNT, 16, &place);
        audio_from_float(&format, line, whole, COUNT);
        double mean = 0, square = 0, next = 0, before = 0;
        for (size_t i = 0; i < COUNT; i++) {
            const double error = whole[i] - (double)value / step;
            mean += error;
            square += error * error;
            next += error * before;
            before = error;
        }
        mean /= (double)COUNT;
        square /= (double)COUNT;
        next /= (double)COUNT;
        // For any sound: no error in the mean, always a quarter of a step squared, and nothing that
        // ties one sample to the next. The limits are five deviations of this many samples.
        CHECK(fabs(mean) < 0.005, "%d/8 of a step: the mean is off by %g", part, mean);
        CHECK(fabs(square - 0.25) < 0.0035, "%d/8 of a step: the noise is %g", part, square);
        CHECK(fabs(next) < 0.0025, "%d/8 of a step: neighbours go together by %g", part, next);
    }

    // However it is cut.
    float one[300] = {0}, two[300] = {0};
    uint32_t a = 7, b = 7;
    audio_dither(one, 300, 16, &a);
    for (size_t at = 0; at < 300;) {
        size_t some = 1 + any() % 20;
        some = some > 300 - at ? 300 - at : some;
        audio_dither(two + at, some, 16, &b);
        at += some;
    }
    CHECK(a == b && memcmp(one, two, sizeof one) == 0, "the noise depends on the cut");
}

static void check_peaks(void)
{
    const float line[] = {0.1f, -0.9f, -0.3f, 0.2f, 0.25f, 0.5f};
    float peaks[3];
    audio_peaks(line, 2, 3, peaks);
    CHECK(peaks[0] == 0.3f && peaks[1] == 0.9f, "two channels");
    audio_peaks(line, 3, 2, peaks);
    CHECK(peaks[0] == 0.2f && peaks[1] == 0.9f && peaks[2] == 0.5f, "three channels");
    audio_peaks(line, 2, 0, peaks);
    CHECK(peaks[0] == 0.0f && peaks[1] == 0.0f, "no frames");
}

int main(void)
{
    check_gain();
    check_mix();
    check_nonsense();
    check_tail();
    check_dither();
    check_peaks();
    printf("audiocore_mix: %lu checks, %lu failed\n", checks, failures);
    return failures != 0;
}
