// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// Time of each loop on a 1024 x 1024 BGRA surface, a span a row, in nanoseconds a pixel; and the
// solid fill beside memset of the same rows.

#define _POSIX_C_SOURCE 200809L

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "blend.h"
#include "kernels.h"

enum { SIDE = 1024, RUNS = 40 };

static uint8_t mask[SIDE];

static double now(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (double)t.tv_sec * 1e9 + (double)t.tv_nsec;
}

enum form { SCALAR, TABLE, CHOSEN, MEMSET };

static void paint_all(enum form form, const struct blend_kernels *kernels,
                      struct blend_paint *paint, struct span span)
{
    for (span.y = 0; span.y < SIDE; span.y++) {
        const struct surface *surface = paint->surface;

        if (form == SCALAR)
            blend_span_scalar(paint, &span);
        else if (form == TABLE)
            blend_span_with(kernels, paint, &span);
        else if (form == CHOSEN)
            blend_span(paint, &span);
        else
            memset(surface->bytes + (size_t)span.y * surface->row, span.y, surface->row);
    }
}

// The same with a row of pixels.
static double measure_row(enum form form, const struct blend_kernels *kernels,
                          const struct surface *surface, struct span span,
                          const struct blend_row *row)
{
    double best = 1e30;

    for (int run = 0; run < (form == SCALAR ? 3 : RUNS); run++) {
        double start = now(), time;

        for (span.y = 0; span.y < SIDE; span.y++)
            if (form == SCALAR)
                blend_row_scalar(surface, BLEND_NORMAL, &span, row);
            else
                blend_row_with(kernels, surface, BLEND_NORMAL, &span, row);
        time = now() - start;
        best = time < best ? time : best;
    }
    return best / (SIDE * SIDE);
}

// The best of several runs, in nanoseconds a pixel.
static double measure(enum form form, const struct blend_kernels *kernels,
                      struct blend_paint *paint, struct span span)
{
    double best = 1e30;

    for (int run = 0; run < (form == SCALAR ? 3 : RUNS); run++) {
        double start = now(), time;
        paint_all(form, kernels, paint, span);
        time = now() - start;
        best = time < best ? time : best;
    }
    return best / (SIDE * SIDE);
}

int main(void)
{
    struct surface surface = {
        malloc(4 * SIDE * SIDE), 4 * SIDE, SIDE, SIDE, PIXEL_RGBA8, {2, 1, 0, 3}};
    const double color[3] = {0.2, 0.5, 0.9};
    static const struct {
        const char *name;
        enum blend_mode mode;
        double alpha;
        int coverage; // -1 for a mask
    } cases[] = {
        {"normal, opaque, full coverage", BLEND_NORMAL, 1, 255},
        {"normal, half alpha, full coverage", BLEND_NORMAL, 0.5, 255},
        {"normal, opaque, constant coverage", BLEND_NORMAL, 1, 100},
        {"normal, opaque, mask", BLEND_NORMAL, 1, -1},
        {"copy, full coverage", BLEND_COPY, 0.5, 255},
        {"copy, mask", BLEND_COPY, 0.5, -1},
        {"clear, full coverage", BLEND_CLEAR, 1, 255},
    };
    struct {
        const char *name;
        enum form form;
        const struct blend_kernels *kernels;
    } forms[4] = {{"scalar", SCALAR, NULL}};
    int form_count = 1;
    struct blend_paint paint = {&surface, {{0}, 0}, BLEND_COPY};
    struct span row = {0, 0, SIDE, 255, NULL};
    double fill, set;

    if (!surface.bytes)
        return 1;
    memset(surface.bytes, 77, 4 * SIDE * SIDE);
    for (int i = 0; i < SIDE; i++)
        mask[i] = (uint8_t)(i * 37);
#if defined(__x86_64__)
    forms[form_count].name = "sse2";
    forms[form_count].form = TABLE;
    forms[form_count++].kernels = &blend_kernels_sse2;
    if (blend_has_avx2()) {
        forms[form_count].name = "avx2";
        forms[form_count].form = TABLE;
        forms[form_count++].kernels = &blend_kernels_avx2;
    }
#elif defined(__aarch64__)
    forms[form_count].name = "neon";
    forms[form_count].form = TABLE;
    forms[form_count++].kernels = &blend_kernels_neon;
#endif

    printf("%-36s", "ns a pixel");
    for (int f = 0; f < form_count; f++)
        printf("%9s", forms[f].name);
    printf("\n");
    for (size_t i = 0; i < sizeof cases / sizeof cases[0]; i++) {
        struct span span = row;

        paint.mode = cases[i].mode;
        paint.source = blend_source_make(&surface, color, cases[i].alpha);
        if (cases[i].coverage < 0)
            span.mask = mask;
        else
            span.coverage = (uint8_t)cases[i].coverage;
        printf("%-36s", cases[i].name);
        for (int f = 0; f < form_count; f++)
            printf("%9.4f", measure(forms[f].form, forms[f].kernels, &paint, span));
        printf("\n");
    }

    static uint8_t pixels[4 * SIDE];
    for (int i = 0; i < 4; i++) { // opaque or not, full coverage or a mask
        struct blend_row colors = {pixels, NULL, i < 2};
        struct span span = row;

        for (size_t p = 0; p < sizeof pixels; p++)
            pixels[p] = (uint8_t)(colors.opaque ? p % 4 == 3 ? 255 : p * 7
                                  : p % 4 == 3  ? 200
                                                : p * 7 % 200);
        if (i % 2)
            span.mask = mask;
        printf("row of pixels, %-21s", i == 0   ? "opaque"
                                       : i == 1 ? "opaque, mask"
                                       : i == 2 ? "full coverage"
                                                : "mask");
        for (int f = 0; f < form_count; f++)
            printf("%9.4f", measure_row(forms[f].form, forms[f].kernels, &surface, span, &colors));
        printf("\n");
    }

    paint.mode = BLEND_NORMAL;
    paint.source = blend_source_make(&surface, color, 1);
    fill = measure(CHOSEN, NULL, &paint, row);
    set = measure(MEMSET, NULL, &paint, row);
    printf("solid fill %.4f, memset %.4f, ratio %.2f\n", fill, set, fill / set);
    free(surface.bytes);
    return 0;
}
