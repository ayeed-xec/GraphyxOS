// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// The converter between rates, measured: sines go through it, and what comes out is taken apart
// into the sine and the rest. Docs/spec/audio.md says what each quality has to reach.

#include <math.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "audio_rate.h"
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

static void *memory(size_t bytes)
{
    void *made = aligned_alloc(64, (bytes + 63) / 64 * 64);
    if (made == NULL) {
        abort();
    }
    return made;
}

static struct audio_rate *make(double from, double to, enum audio_quality quality,
                               uint32_t channels)
{
    const size_t size = audio_rate_size(from, to, quality, channels);
    if (size == 0) {
        printf("no converter from %f to %f\n", from, to);
        abort();
    }
    return audio_rate_init(memory(size), from, to, quality, channels);
}

static double decibels(double ratio)
{
    return 20 * log10(ratio + 1e-20);
}

struct measure {
    double gain;  // dB
    double rest;  // dB below the sine that went in
    double angle; // of the sine that came out, in radians: 0 is on time
};

enum { RESULTS = 2048 };

// A sine of `frequency`, in cycles for each sample of the source.
static struct measure measure(double from, double to, enum audio_quality quality, double frequency)
{
    struct audio_rate *rate = make(from, to, quality, 1);
    const size_t skip = (size_t)(2 * audio_rate_ahead(rate) * to / from) + 1;
    const size_t room = skip + RESULTS;
    const size_t frames = audio_rate_needs(rate, room);
    float *source = memory(frames * sizeof *source), *target = memory(room * sizeof *target);
    for (size_t i = 0; i < frames; i++) {
        source[i] = (float)(0.5 * sin(2 * M_PI * frequency * (double)i));
    }
    size_t used;
    CHECK(audio_rate_run(rate, source, frames, &used, target, room) == room && used == frames,
          "all of it");

    // Least squares for a sine, a cosine and a level.
    const double turn = 2 * M_PI * frequency * from / to;
    double a[3][4] = {{0}};
    for (size_t i = skip; i < room; i++) {
        const double terms[4] = {sin(turn * (double)i), cos(turn * (double)i), 1, target[i]};
        for (int r = 0; r < 3; r++) {
            for (int c = 0; c < 4; c++) {
                a[r][c] += terms[r] * terms[c];
            }
        }
    }
    for (int p = 0; p < 3; p++) {
        for (int r = 0; r < 3; r++) {
            const double times = r == p ? 0 : a[r][p] / a[p][p];
            for (int c = p; c < 4; c++) {
                a[r][c] -= times * a[p][c];
            }
        }
    }
    const double s = a[0][3] / a[0][0], k = a[1][3] / a[1][1], level = a[2][3] / a[2][2];
    double rest = 0;
    for (size_t i = skip; i < room; i++) {
        const double off =
            target[i] - s * sin(turn * (double)i) - k * cos(turn * (double)i) - level;
        rest += off * off + level * level;
    }
    free(source);
    free(target);
    free(rate);
    return (struct measure){decibels(hypot(s, k) / 0.5),
                            decibels(sqrt(rest / (double)RESULTS) / (0.5 * M_SQRT1_2)),
                            atan2(k, s)};
}

// How much comes out, on average, for a sine that the lower rate cannot hold.
static double leak(double from, double to, enum audio_quality quality, double frequency)
{
    struct audio_rate *rate = make(from, to, quality, 1);
    const size_t skip = (size_t)(2 * audio_rate_ahead(rate) * to / from) + 1;
    const size_t room = skip + 512;
    const size_t frames = audio_rate_needs(rate, room);
    float *source = memory(frames * sizeof *source), *target = memory(room * sizeof *target);
    for (size_t i = 0; i < frames; i++) {
        source[i] = (float)(0.5 * sin(2 * M_PI * frequency * (double)i));
    }
    size_t used;
    audio_rate_run(rate, source, frames, &used, target, room);
    double sum = 0;
    for (size_t i = skip; i < room; i++) {
        sum += (double)target[i] * (double)target[i];
    }
    free(source);
    free(target);
    free(rate);
    return decibels(sqrt(sum / 512) / (0.5 * M_SQRT1_2));
}

static const struct {
    const char *name;
    double pass;
    double stop;
    double ripple;
} wanted[] = {
    {"low", 0.40, 80, 0.1},
    {"medium", 0.45, 100, 0.01},
    {"high", 0.4535, 120, 0.001},
    {"max", 0.4583, 140, 0.001},
};

static void check_quality(void)
{
    static const double pairs[][2] = {
        {44100, 48000}, {48000, 44100}, {48000, 96000},   {192000, 44100},
        {8000, 48000},  {44100, 47999}, {48000, 32000.5},
    };
    printf("%-18s %-8s %10s %10s %10s\n", "rates", "quality", "ripple dB", "rest dB", "leak dB");
    for (size_t p = 0; p < sizeof pairs / sizeof *pairs; p++) {
        const double from = pairs[p][0], to = pairs[p][1], lower = to < from ? to / from : 1;
        for (int q = AUDIO_QUALITY_LOW; q <= AUDIO_QUALITY_MAX; q++) {
            double ripple = 0, rest = -400, late = 0, leaks = -400;
            for (int i = 1; i <= 8; i++) {
                const double frequency = wanted[q].pass * lower * i / 8.0;
                const struct measure m = measure(from, to, (enum audio_quality)q, frequency);
                ripple = fmax(ripple, fabs(m.gain));
                rest = fmax(rest, m.rest);
                late = fmax(late, fabs(m.angle));
            }
            for (int i = 0; lower < 1 && i < 6; i++) {
                const double frequency = 0.5 * lower * 1.0001 + (0.499 - 0.5 * lower) * i / 5.0;
                leaks = fmax(leaks, leak(from, to, (enum audio_quality)q, frequency));
            }
            CHECK(ripple <= wanted[q].ripple, "ripple of %g dB", ripple);
            CHECK(rest <= -wanted[q].stop, "the rest at %g dB", rest);
            CHECK(leaks <= -wanted[q].stop, "a leak at %g dB", leaks);
            CHECK(late < 1e-5, "%g radians late", late);
            char name[40], leaked[16] = "-";
            snprintf(name, sizeof name, "%g to %g", from, to);
            if (lower < 1) {
                snprintf(leaked, sizeof leaked, "%.1f", leaks);
            }
            printf("%-18s %-8s %10.6f %10.1f %10s\n", name, wanted[q].name, ripple, rest, leaked);
        }
    }
}

static uint64_t state = 0x9e3779b97f4a7c15;
static uint32_t any(void)
{
    state ^= state << 13;
    state ^= state >> 7;
    state ^= state << 17;
    return (uint32_t)(state >> 16);
}

static void fill(float *samples, size_t count)
{
    for (size_t i = 0; i < count; i++) {
        samples[i] = (float)(any() & 0xffffff) / 0x1p23f - 1.0f;
    }
}

static void check_forms(void)
{
    enum { TAPS = 272, CHANNELS = 5 };
    const struct audio_kernels *forms[4];
    const size_t count = audio_kernels_all(forms);
    float *row = memory((TAPS + 1) * sizeof *row);
    fill(row, TAPS + 1);
    for (size_t taps = 16; taps <= TAPS; taps += 16) {
        for (uint32_t channels = 1; channels <= CHANNELS; channels++) {
            const size_t stride = taps + any() % 7;
            // Of the exact size, so that the sanitizer sees a read behind it.
            float *history = malloc(((channels - 1) * stride + taps) * sizeof *history);
            if (history == NULL) {
                abort();
            }
            fill(history, (channels - 1) * stride + taps);
            bool same = true;
            float want[CHANNELS], fine[CHANNELS], got[CHANNELS];
            forms[0]->filter(history, stride, channels, row + 1, taps, want);
            forms[0]->filter_fine(history, stride, channels, row + 1, taps, fine);
            for (size_t i = 1; i < count; i++) {
                forms[i]->filter(history, stride, channels, row + 1, taps, got);
                same = same && memcmp(want, got, channels * sizeof *got) == 0;
                forms[i]->filter_fine(history, stride, channels, row + 1, taps, got);
                same = same && memcmp(fine, got, channels * sizeof *got) == 0;
            }
            CHECK(same, "%zu factors, %u channels", taps, channels);
            free(history);
        }
    }
    free(row);
}

// The same sound in one call and in calls of any length, with several channels.
static void check_calls(void)
{
    static const double pairs[][2] = {{44100, 48000}, {96000, 11025}, {48000, 44099.7},
                                      {8000, 192000}, {48000, 48000}, {1, 256},
                                      {256, 1}};
    for (size_t p = 0; p < sizeof pairs / sizeof *pairs; p++) {
        const double from = pairs[p][0], to = pairs[p][1];
        for (uint32_t channels = 1; channels <= 3; channels++) {
            enum { FRAMES = 9000 };
            struct audio_rate *rate = make(from, to, AUDIO_QUALITY_LOW, channels);
            const size_t room = (size_t)((double)FRAMES * to / from) + 2;
            float *source = memory(FRAMES * channels * sizeof *source);
            float *one = memory(room * channels * sizeof *one);
            float *two = memory(room * channels * sizeof *two);
            fill(source, FRAMES * channels);

            size_t used;
            const size_t made = audio_rate_run(rate, source, FRAMES, &used, one, room);
            CHECK(used == FRAMES, "%g to %g takes all", from, to);
            CHECK(made == 0 || (audio_rate_needs(rate, 1) > 0), "it stops for want of sound");
            // A result is made when the filter has all of its samples.
            const double last = ((double)FRAMES - audio_rate_ahead(rate)) * to / from;
            CHECK(fabs((double)made - fmax(last, 0)) <= 1 + 1e-6, "%g to %g: %zu frames, not %g",
                  from, to, made, last);

            audio_rate_reset(rate);
            size_t taken = 0, done = 0;
            bool exact = true;
            while (taken < FRAMES) {
                const size_t ask = any() % 400;
                const size_t needs = audio_rate_needs(rate, ask);
                const size_t give = needs < FRAMES - taken ? needs : FRAMES - taken;
                const size_t space = ask < room - done ? ask : room - done;
                const size_t some = audio_rate_run(rate, source + taken * channels, give, &used,
                                                   two + done * channels, space);
                exact = exact && used == give && (give < needs || space < ask || some == ask);
                taken += used;
                done += some;
                if (needs > 1 && give == needs) { // one less would not have been enough
                    exact = exact && audio_rate_needs(rate, 0) == 0;
                }
            }
            CHECK(exact, "%g to %g: needs", from, to);
            CHECK(done <= made && memcmp(one, two, done * channels * sizeof *one) == 0 &&
                      made - done <= 400,
                  "%g to %g, %u channels: cut into calls", from, to, channels);
            free(source);
            free(one);
            free(two);
            free(rate);
        }
    }
}

static void check_needs(void)
{
    struct audio_rate *rate = make(44100, 48000, AUDIO_QUALITY_MEDIUM, 1);
    float source[700] = {0}, target[512];
    size_t used;
    const size_t needs = audio_rate_needs(rate, 512);
    CHECK(needs <= 700, "%zu", needs);
    CHECK(audio_rate_run(rate, source, needs - 1, &used, target, 512) == 511, "one too few");
    CHECK(audio_rate_needs(rate, 1) == 1, "one more");
    CHECK(audio_rate_run(rate, source, 1, &used, target, 512) == 1, "the last");
    CHECK(audio_rate_run(rate, source, 0, &used, target, 512) == 0 && used == 0, "nothing");
    CHECK(audio_rate_run(rate, source, 700, &used, target, 0) == 0 && used == 0, "no room");
    free(rate);
}

// A steady level stays what it is, and an hour later a result is still on time.
static void check_level(void)
{
    static const double pairs[][2] = {{44100, 48000}, {48000, 44100}, {48000, 47999.5}};
    for (size_t p = 0; p < sizeof pairs / sizeof *pairs; p++) {
        struct audio_rate *rate = make(pairs[p][0], pairs[p][1], AUDIO_QUALITY_HIGH, 1);
        float source[2048], target[2400];
        for (size_t i = 0; i < 2048; i++) {
            source[i] = 0.5f;
        }
        size_t used;
        const size_t made = audio_rate_run(rate, source, 2048, &used, target, 2400);
        float worst = 0;
        for (size_t i = 400; i < made; i++) {
            worst = fmaxf(worst, fabsf(target[i] - 0.5f));
        }
        CHECK(made > 1000 && worst < 0x1p-21f, "a level is off by %g", (double)worst);
        free(rate);
    }
}

static void check_refusals(void)
{
    static const double pairs[][2] = {{0, 48000},        {48000, 0},   {-1, 1},  {NAN, 48000},
                                      {48000, INFINITY}, {48000, 187}, {1, 257}, {3072001, 48000}};
    for (size_t p = 0; p < sizeof pairs / sizeof *pairs; p++) {
        CHECK(audio_rate_size(pairs[p][0], pairs[p][1], AUDIO_QUALITY_LOW, 1) == 0, "%g to %g",
              pairs[p][0], pairs[p][1]);
    }
    CHECK(audio_rate_size(44100, 48000, AUDIO_QUALITY_LOW, 0) == 0, "no channels");
    CHECK(audio_rate_size(44100, 48000, AUDIO_QUALITY_LOW, 1025) == 0, "1025 channels");
    CHECK(audio_rate_size(44100, 48000, (enum audio_quality)4, 1) == 0, "no such quality");
}

int main(void)
{
    check_forms();
    check_refusals();
    check_needs();
    check_level();
    check_calls();
    check_quality();
    printf("audiocore_rate: %lu checks, %lu failed\n", checks, failures);
    return failures != 0;
}
