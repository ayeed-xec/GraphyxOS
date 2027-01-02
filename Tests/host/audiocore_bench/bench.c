// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// How fast the loops of libaudiocore are: for each form that this processor has, the best of many
// rounds over 512 stereo frames, which is what a program hands over at a time.

#include <stdio.h>
#include <stdlib.h>
#include <time.h>

#include "audio_convert.h"
#include "audio_layout.h"
#include "audio_mix.h"
#include "audio_rate.h"
#include "kernels.h"

enum { SAMPLES = 1024, TIMES = 200, ROUNDS = 200 };

static uint8_t bytes[SAMPLES * 4];
static float floats[SAMPLES], apart[2][SAMPLES / 2];
static const struct audio_kernels *form;

static const struct audio_reader reader = {8, 0xffffff00, 0, 0x1p-31f};
static const struct audio_quantizer to16 = {0x1p15f, -0x8000, 0x7fff, 0, 0};
static const struct audio_quantizer to24 = {0x1p23f, -0x800000, 0x7fffff, 0, 0};

static void load16(void)
{
    form->load16(bytes, floats, SAMPLES, &reader);
}
static void load24(void)
{
    form->load24(bytes, floats, SAMPLES, &reader);
}
static void load32(void)
{
    form->load32(bytes, floats, SAMPLES, &reader);
}
static void store16(void)
{
    form->store16(floats, bytes, SAMPLES, &to16);
}
static void store24(void)
{
    form->store24(floats, bytes, SAMPLES, &to24);
}
static void store32(void)
{
    form->store32(floats, bytes, SAMPLES, &to24);
}
static void interleave(void)
{
    audio_interleave((const float *const[]){apart[0], apart[1]}, 2, floats, SAMPLES / 2);
}
static void deinterleave(void)
{
    audio_deinterleave(floats, 2, (float *const[]){apart[0], apart[1]}, SAMPLES / 2);
}

static float other[SAMPLES * 3];
static struct audio_gain one, half;
static uint32_t place;

static void mix(void)
{
    audio_mix(floats, other, 2, SAMPLES / 2, &one);
}
static void mix_at(void)
{
    audio_mix(floats, other, 2, SAMPLES / 2, &half);
}
static void mix_moving(void)
{
    struct audio_gain gain = one;
    audio_gain_move(&gain, 0.5f, SAMPLES / 2);
    audio_mix(floats, other, 2, SAMPLES / 2, &gain);
}
static void dither(void)
{
    audio_dither(other, SAMPLES, 16, &place);
}

static const float matrix[12] = {1, 0, .7f, 0, .7f, 0, 0, 1, .7f, 0, 0, .7f};
static void one_to_two(void)
{
    audio_matrix_apply(matrix, other, 1, floats, 2, SAMPLES / 2);
}
static void six_to_two(void)
{
    audio_matrix_apply(matrix, other, 6, floats, 2, SAMPLES / 2);
}

static const struct {
    const char *name;
    void (*run)(void);
    bool forms; // whether it has one for each kind of vector
} rows[] = {
    {"16 bits to float", load16, true},
    {"24 bits to float", load24, true},
    {"32 bits to float", load32, true},
    {"float to 16 bits", store16, true},
    {"float to 24 bits", store24, true},
    {"float to 24 in 32", store32, true},
    {"two channels beside", interleave, false},
    {"two channels apart", deinterleave, false},
    {"mix", mix, false},
    {"mix with a volume", mix_at, false},
    {"mix, volume moving", mix_moving, false},
    {"dither", dither, false},
    {"1 channel to 2", one_to_two, false},
    {"6 channels to 2", six_to_two, false},
};

// The rates and qualities of the converter, in how many times faster than the sound it is.
static const struct {
    const char *name;
    double from;
    double to;
    enum audio_quality quality;
} rates[] = {
    {"44.1 to 48, low", 44100, 48000, AUDIO_QUALITY_LOW},
    {"44.1 to 48, medium", 44100, 48000, AUDIO_QUALITY_MEDIUM},
    {"44.1 to 48, high", 44100, 48000, AUDIO_QUALITY_HIGH},
    {"44.1 to 48, max", 44100, 48000, AUDIO_QUALITY_MAX},
    {"48 to 44.1, medium", 48000, 44100, AUDIO_QUALITY_MEDIUM},
    {"96 to 48, medium", 96000, 48000, AUDIO_QUALITY_MEDIUM},
    {"44.1 to 47.999, medium", 44100, 47999, AUDIO_QUALITY_MEDIUM},
};

static double now(void)
{
    struct timespec time;
    clock_gettime(CLOCK_MONOTONIC, &time);
    return (double)time.tv_sec * 1e9 + (double)time.tv_nsec;
}

int main(void)
{
    const struct audio_kernels *forms[4];
    const size_t count = audio_kernels_all(forms);

    audio_gain_init(&one, 1.0f);
    audio_gain_init(&half, 0.5f);
    printf("million samples a second  ");
    for (size_t i = 0; i < count; i++) {
        printf("%10s", forms[i]->name);
    }
    printf("\n");
    for (size_t row = 0; row < sizeof rows / sizeof *rows; row++) {
        printf("%-26s", rows[row].name);
        for (size_t i = 0; i < (rows[row].forms ? count : 1); i++) {
            form = forms[i];
            for (size_t k = 0; k < sizeof bytes; k++) {
                bytes[k] = (uint8_t)(k * 167);
            }
            for (size_t k = 0; k < SAMPLES * 3; k++) {
                other[k] = 0x1p-20f;
            }
            for (size_t k = 0; k < SAMPLES; k++) {
                floats[k] = (float)(int)(k * 7919 % 2000) / 1000.0f - 1.0f;
            }
            double best = 1e30;
            for (int round = 0; round < ROUNDS; round++) {
                const double start = now();
                for (int k = 0; k < TIMES; k++) {
                    rows[row].run();
                    __asm__ volatile("" : : : "memory");
                }
                const double took = now() - start;
                best = took < best ? took : best;
            }
            printf("%10.0f", (double)(SAMPLES * TIMES) * 1e3 / best);
        }
        printf("\n");
    }
    printf("\nstereo, times as fast as the sound\n");
    for (size_t row = 0; row < sizeof rates / sizeof *rates; row++) {
        const double from = rates[row].from, to = rates[row].to;
        const size_t size = audio_rate_size(from, to, rates[row].quality, 2);
        void *memory = aligned_alloc(64, size);
        if (memory == NULL) {
            return 1;
        }
        struct audio_rate *rate = audio_rate_init(memory, from, to, rates[row].quality, 2);
        double best = 1e30;
        for (int round = 0; round < ROUNDS; round++) {
            size_t used, made = 0;
            const double start = now();
            for (int k = 0; k < 20; k++) {
                const size_t needs = audio_rate_needs(rate, SAMPLES / 2);
                for (size_t left = needs; left > 0; left -= used) {
                    made += audio_rate_run(rate, other, left < SAMPLES ? left : SAMPLES, &used,
                                           floats, SAMPLES / 2);
                }
            }
            const double took = (now() - start) / ((double)made / to * 1e9);
            best = took < best ? took : best;
        }
        printf("%-26s%10.0f%10zu KiB\n", rates[row].name, 1 / best, size / 1024);
        free(memory);
    }
    printf("audiocore_bench: done\n");
    return 0;
}
