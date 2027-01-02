// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

/*
 * Timing benchmark for the software compositor: 1710x1112 points at scale 2, median
 * and worst of 100 runs beside the design's budgets. It reports numbers, and fails
 * only when something that it times does.
 */
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "ws_composite.h"
#include "ws_region.h"

#define RUNS 100u
#define DISPLAY_W 1710
#define DISPLAY_H 1112
#define SCALE 2u
#define TARGET_W (DISPLAY_W * SCALE)
#define TARGET_H (DISPLAY_H * SCALE)

static double now_ms(void)
{
    struct timespec ts;
    if (clock_gettime(CLOCK_MONOTONIC, &ts) != 0)
        return 0.0;
    return (double)ts.tv_sec * 1000.0 + (double)ts.tv_nsec / 1e6;
}

static void *xalloc(size_t bytes)
{
    void *p = malloc(bytes);
    if (p == NULL) {
        printf("bench: out of memory\n");
        exit(1);
    }
    return p;
}

static void sort_times(double *a, size_t n)
{
    for (size_t i = 1; i < n; i++) {
        double v = a[i];
        size_t j = i;
        while (j > 0 && a[j - 1] > v) {
            a[j] = a[j - 1];
            j--;
        }
        a[j] = v;
    }
}

static void bench_scene_runs(const char *name, const struct ws_image *target,
                             struct ws_rect display, uint32_t scale, const struct ws_layer *layers,
                             size_t layer_count, struct ws_rect *damage, size_t damage_count,
                             uint32_t background, double goal_ms, unsigned runs)
{
    struct ws_region region = {damage, damage_count, damage_count};
    double times[RUNS];
    struct ws_composite_stats stats = {0, 0};
    if (runs > RUNS)
        runs = RUNS;
    for (unsigned i = 0; i < runs; i++) {
        stats = (struct ws_composite_stats){0, 0};
        double start = now_ms();
        enum ws_status status = ws_composite(target, display, scale, layers, layer_count, &region,
                                             background, &stats, NULL);
        double end = now_ms();
        if (status != WS_OK) {
            printf("bench %s: status %d\n", name, (int)status);
            exit(1);
        }
        times[i] = end - start;
    }
    sort_times(times, runs);
    double median = (times[runs / 2u - 1u] + times[runs / 2u]) / 2.0;
    double worst = times[runs - 1u];
    printf("bench %-42s median %8.3f ms  worst %8.3f ms  goal %.1f ms  "
           "written %llu blended %llu\n",
           name, median, worst, goal_ms, (unsigned long long)stats.pixels_written,
           (unsigned long long)stats.pixels_blended);
}

static void bench_scene(const char *name, const struct ws_image *target, struct ws_rect display,
                        uint32_t scale, const struct ws_layer *layers, size_t layer_count,
                        struct ws_rect *damage, size_t damage_count, uint32_t background,
                        double goal_ms)
{
    bench_scene_runs(name, target, display, scale, layers, layer_count, damage, damage_count,
                     background, goal_ms, RUNS);
}

static struct ws_image make_image(uint32_t width, uint32_t height, uint32_t value)
{
    struct ws_image img;
    img.width = width;
    img.height = height;
    img.row_bytes = (size_t)width * 4u;
    size_t bytes = img.row_bytes * (size_t)height;
    img.pixels = xalloc(bytes);
    memset(img.pixels, (int)(value & 0xffu), bytes);
    return img;
}

static void bench_one_opaque(const struct ws_image *target, struct ws_rect display)
{
    struct ws_image image = make_image(TARGET_W, TARGET_H, 0x11u);
    struct ws_layer layer = {0};
    layer.bounds = display;
    layer.image = image;
    layer.alpha = 1.0f;
    layer.opaque = true;
    struct ws_rect damage = display;
    bench_scene("one opaque window over all", target, display, SCALE, &layer, 1, &damage, 1,
                0xff000000u, 8.0);
    free(image.pixels);
}

struct thirty_scene {
    struct ws_layer layers[30];
    struct ws_image images[30];
    struct ws_rect display;
};

static void make_thirty(struct thirty_scene *s, struct ws_rect display)
{
    memset(s, 0, sizeof(*s));
    s->display = display;
    for (unsigned i = 0; i < 30u; i++) {
        struct ws_layer *layer = &s->layers[i];
        unsigned col = i % 6u;
        unsigned row = i / 6u;
        layer->bounds.x = (int32_t)(col * 285u) - 15;
        layer->bounds.y = (int32_t)(row * 222u) - 10;
        layer->bounds.width = 340;
        layer->bounds.height = 260;
        uint32_t width = (uint32_t)layer->bounds.width * SCALE;
        uint32_t height = (uint32_t)layer->bounds.height * SCALE;
        s->images[i] = make_image(width, height, i * 17u + 3u);
        layer->image = s->images[i];
        if (i % 2u == 0u) {
            layer->alpha = 1.0f;
            layer->opaque = true;
        }
        else {
            layer->alpha = 0.5f;
            layer->opaque = false;
        }
    }
}

static void free_thirty(struct thirty_scene *s)
{
    for (unsigned i = 0; i < 30u; i++)
        free(s->images[i].pixels);
}

static void bench_thirty(const struct ws_image *target, struct ws_rect display)
{
    struct thirty_scene s;
    make_thirty(&s, display);
    struct ws_rect whole = display;
    bench_scene("30 windows, half see-through, all damaged", target, display, SCALE, s.layers, 30,
                &whole, 1, 0xff000000u, 8.0);
    struct ws_rect small = {800, 500, 100, 20};
    bench_scene("30 windows, 100x20 points damaged", target, display, SCALE, s.layers, 30, &small,
                1, 0xff000000u, 0.2);
    free_thirty(&s);
}

static void bench_lines(const struct ws_image *target, struct ws_rect display)
{
    struct ws_image vertical = make_image(SCALE, TARGET_H, 0x33u);
    struct ws_image horizontal = make_image(TARGET_W, SCALE, 0x55u);
    size_t count = 4096u;
    struct ws_layer *layers = xalloc(count * sizeof(*layers));
    memset(layers, 0, count * sizeof(*layers));
    for (size_t i = 0; i < count; i++) {
        struct ws_layer *layer = &layers[i];
        if (i < count / 2u) {
            uint32_t pos = (uint32_t)(i % 855u) * 2u;
            layer->bounds = (struct ws_rect){(int32_t)pos, display.y, 1, display.height};
            layer->image = vertical;
        }
        else {
            uint32_t pos = (uint32_t)((i - count / 2u) % 556u) * 2u;
            layer->bounds = (struct ws_rect){display.x, (int32_t)pos, display.width, 1};
            layer->image = horizontal;
        }
        layer->alpha = 1.0f;
        layer->opaque = true;
    }
    struct ws_rect whole = display;
    bench_scene("4096 crossing one-point lines", target, display, SCALE, layers, count, &whole, 1,
                0xff000000u, 68.0);
    free(layers);
    free(vertical.pixels);
    free(horizontal.pixels);
}

// The review's reproduction: 330 opaque 1x1-point windows in front of 3766 see-through
// one-point columns over the whole display.
static void bench_pieces(const struct ws_image *target, struct ws_rect display)
{
    enum { OPAQUE = 330, COLUMNS = 3766, COUNT = OPAQUE + COLUMNS };
    struct ws_image point;
    point.width = SCALE;
    point.height = SCALE;
    point.row_bytes = (size_t)SCALE * 4u;
    point.pixels = xalloc(point.row_bytes * SCALE);
    uint32_t *point_px = point.pixels;
    for (unsigned i = 0; i < SCALE * SCALE; i++)
        point_px[i] = 0xff111111u;
    struct ws_image column;
    column.width = SCALE;
    column.height = (uint32_t)display.height * SCALE;
    column.row_bytes = (size_t)SCALE * 4u;
    column.pixels = xalloc(column.row_bytes * (size_t)column.height);
    uint32_t *column_px = column.pixels;
    for (uint32_t i = 0; i < column.width * column.height; i++)
        column_px[i] = 0x80402010u;
    struct ws_layer *layers = xalloc(COUNT * sizeof(*layers));
    memset(layers, 0, COUNT * sizeof(*layers));
    for (unsigned i = 0; i < OPAQUE; i++) {
        struct ws_layer *layer = &layers[i];
        layer->bounds =
            (struct ws_rect){(int32_t)((i * 37u + 11u) % (unsigned)display.width),
                             (int32_t)((i * 53u + 17u) % (unsigned)display.height), 1, 1};
        layer->image = point;
        layer->alpha = 1.0f;
        layer->opaque = true;
    }
    for (unsigned i = 0; i < COLUMNS; i++) {
        struct ws_layer *layer = &layers[OPAQUE + i];
        layer->bounds = (struct ws_rect){(int32_t)((i * 7u) % (unsigned)display.width), display.y,
                                         1, display.height};
        layer->image = column;
        layer->alpha = 0.5f;
        layer->opaque = false;
    }
    struct ws_rect whole = display;
    bench_scene_runs("330 opaque points, 3766 see-through columns", target, display, SCALE, layers,
                     COUNT, &whole, 1, 0xff000000u, 8.0, 3u);
    free(layers);
    free(column.pixels);
    free(point.pixels);
}

int main(void)
{
    struct ws_rect display = {0, 0, DISPLAY_W, DISPLAY_H};
    struct ws_image target;
    target.width = TARGET_W;
    target.height = TARGET_H;
    target.row_bytes = (size_t)TARGET_W * 4u;
    size_t bytes = target.row_bytes * (size_t)TARGET_H;
    target.pixels = xalloc(bytes);
    memset(target.pixels, 0x5a, bytes);

    bench_one_opaque(&target, display);
    bench_thirty(&target, display);
    bench_pieces(&target, display);
    bench_lines(&target, display);

    free(target.pixels);
    return 0;
}
