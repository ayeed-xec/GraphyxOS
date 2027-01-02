// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// How fast the loops of libaudiocore are: for each form that this processor has, the best of many
// rounds over 512 stereo frames, which is what a program hands over at a time.

#include <stdio.h>
#include <stdlib.h>
#include <time.h>

#include "audio_convert.h"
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

static const struct {
    const char *name;
    void (*run)(void);
} rows[] = {
    {"16 bits to float", load16},        {"24 bits to float", load24},
    {"32 bits to float", load32},        {"float to 16 bits", store16},
    {"float to 24 bits", store24},       {"float to 24 in 32", store32},
    {"two channels beside", interleave}, {"two channels apart", deinterleave},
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

    printf("million samples a second  ");
    for (size_t i = 0; i < count; i++) {
        printf("%10s", forms[i]->name);
    }
    printf("\n");
    for (size_t row = 0; row < sizeof rows / sizeof *rows; row++) {
        printf("%-26s", rows[row].name);
        for (size_t i = 0; i < count; i++) {
            form = forms[i];
            for (size_t k = 0; k < sizeof bytes; k++) {
                bytes[k] = (uint8_t)(k * 167);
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
    printf("audiocore_bench: done\n");
    return 0;
}
