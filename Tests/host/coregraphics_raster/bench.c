// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// How long the rasteriser takes for fixed scenes on a target of 1024 by 1024 pixels, with a
// receiver that only counts. The star and the spiral are those of
// Tests/probes/coregraphics/speed/main.c. A covered pixel is one that a span reported.

#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <time.h>

#include "raster/clip.h"
#include "raster/raster.h"

#define SIDE 1024
#define PI 3.14159265358979323846
#define BUDGET 200000000u // nanoseconds for one scene

static const struct pixel_box target = {0, 0, SIDE, SIDE};
static struct raster *raster;
static struct path_sink sink;
static struct clip *round_clip;
static uint8_t scratch[SIDE];

struct count {
    uint64_t pixels, spans;
};

static void count_span(void *context, const struct span *span)
{
    struct count *c = context;
    c->pixels += (uint64_t)span->length;
    c->spans++;
}

static void clip_then_count(void *context, const struct span *span)
{
    clip_span(round_clip, span, scratch, count_span, context);
}

static uint32_t state;

static uint32_t next(void)
{
    state = state * 1664525u + 1013904223u;
    return state >> 8;
}

static double spread(double limit)
{
    return (double)(next() & 0xffff) * limit / 65536.0;
}

static void check(bool ok)
{
    if (!ok) {
        fprintf(stderr, "coregraphics_raster bench: a call failed\n");
        exit(1);
    }
}

static uint64_t now(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (uint64_t)t.tv_sec * 1000000000u + (uint64_t)t.tv_nsec;
}

static void move(double x, double y)
{
    check(sink.move(sink.context, (struct point){x, y}));
}

static void line(double x, double y)
{
    check(sink.line(sink.context, (struct point){x, y}));
}

static void begin(void)
{
    check(raster_begin(raster, target, true));
}

static void finish(enum fill_rule rule, struct count *c)
{
    check(sink.close(sink.context));
    check(raster_sweep(raster, rule, count_span, c));
}

// ---- the scenes ----

static void full_rect(struct count *c)
{
    raster_rect((struct box){0, 0, SIDE, SIDE}, target, true, count_span, c);
}

static void full_rect_lines(struct count *c)
{
    begin();
    move(0, 0);
    line(SIDE, 0);
    line(SIDE, SIDE);
    line(0, SIDE);
    finish(FILL_WINDING, c);
}

static void small_rects(struct count *c)
{
    for (int i = 0; i < 10000; i++) {
        const double x = spread(SIDE - 8), y = spread(SIDE - 8);
        raster_rect((struct box){x, y, x + 8, y + 8}, target, true, count_span, c);
    }
}

static void small_rects_lines(struct count *c)
{
    for (int i = 0; i < 10000; i++) {
        const double x = spread(SIDE - 8), y = spread(SIDE - 8);
        begin();
        move(x, y);
        line(x + 8, y);
        line(x + 8, y + 8);
        line(x, y + 8);
        finish(FILL_WINDING, c);
    }
}

static struct point unit[200];

static void circles(struct count *c, int count, double radius, int sides)
{
    for (int i = 0; i < count; i++) {
        const double x = radius + spread(SIDE - 2 * radius);
        const double y = radius + spread(SIDE - 2 * radius);
        begin();
        for (int k = 0; k < sides; k++) {
            const struct point p = unit[k * (200 / sides)];
            if (k == 0)
                move(x + radius * p.x, y + radius * p.y);
            else
                line(x + radius * p.x, y + radius * p.y);
        }
        finish(FILL_WINDING, c);
    }
}

static void circles_4(struct count *c)
{
    circles(c, 2000, 4, 66);
}

static void circles_32(struct count *c)
{
    circles(c, 200, 32, 100);
}

static void circles_400(struct count *c)
{
    circles(c, 2, 400, 200);
}

static struct point star[200], spiral[10001];

static void polygon(const struct point *points, int count, enum fill_rule rule, struct count *c)
{
    begin();
    move(points[0].x, points[0].y);
    for (int i = 1; i < count; i++)
        line(points[i].x, points[i].y);
    finish(rule, c);
}

static void star_winding(struct count *c)
{
    polygon(star, 200, FILL_WINDING, c);
}

static void star_even_odd(struct count *c)
{
    polygon(star, 200, FILL_EVEN_ODD, c);
}

static void noisy_spiral(struct count *c)
{
    polygon(spiral, 10001, FILL_WINDING, c);
}

static void round_rect_path(void)
{
    static const double corners[4][2] = {{922, 922}, {102, 922}, {102, 102}, {922, 102}};
    begin();
    for (int i = 0; i < 4; i++)
        for (int k = 0; k <= 50; k++) {
            const struct point p = unit[(i * 50 + k) % 200];
            const double x = corners[i][0] + 40 * p.x, y = corners[i][1] + 40 * p.y;
            if (i == 0 && k == 0)
                move(x, y);
            else
                line(x, y);
        }
    check(sink.close(sink.context));
}

static void make_round_clip(struct count *c)
{
    (void)c;
    struct clip *box = clip_create(target);
    check(box != NULL);
    round_rect_path();
    struct clip *made =
        clip_intersect_raster(box, raster, FILL_WINDING, (struct box){0, 0, SIDE, SIDE});
    check(made != NULL);
    clip_release(box);
    clip_release(round_clip);
    round_clip = made;
}

static void clipped_fill(struct count *c)
{
    const struct pixel_box box = clip_box(round_clip);
    raster_rect((struct box){0, 0, SIDE, SIDE}, box, true, clip_then_count, c);
}

static void run(const char *name, void (*scene)(struct count *), int shapes)
{
    const uint64_t start = now();
    uint64_t best = UINT64_MAX;
    struct count c = {0, 0};
    do {
        c = (struct count){0, 0};
        state = 12345;
        const uint64_t before = now();
        scene(&c);
        const uint64_t taken = now() - before;
        best = taken < best ? taken : best;
    } while (now() - start < BUDGET);
    printf("  %-22s %10.1f ns/shape", name, (double)best / shapes);
    if (c.pixels > 0)
        printf(" %8.4f ns/pixel %8.1f pixels/shape %7.1f spans/shape",
               (double)best / (double)c.pixels, (double)c.pixels / shapes,
               (double)c.spans / shapes);
    printf("\n");
}

int main(void)
{
    raster = raster_create();
    check(raster != NULL);
    sink = raster_sink(raster);
    for (int i = 0; i < 200; i++) {
        const double angle = 2 * PI * i / 200;
        unit[i] = (struct point){cos(angle), sin(angle)};
        const double step = 2 * PI * ((i * 79) % 200) / 200;
        star[i] = (struct point){512 + 500 * cos(step), 512 + 500 * sin(step)};
    }
    state = 12345;
    spiral[0] = (struct point){522, 512};
    for (int i = 1; i <= 10000; i++) {
        const double angle = i * 0.02, radius = 10 + i * 0.049 + spread(6) - 3;
        spiral[i] = (struct point){512 + radius * cos(angle), 512 + radius * sin(angle)};
    }

    run("rect-full", full_rect, 1);
    run("rect-full-lines", full_rect_lines, 1);
    run("rect-8x8", small_rects, 10000);
    run("rect-8x8-lines", small_rects_lines, 10000);
    run("circle-r4", circles_4, 2000);
    run("circle-r32", circles_32, 200);
    run("circle-r400", circles_400, 2);
    run("star-winding", star_winding, 1);
    run("star-even-odd", star_even_odd, 1);
    run("spiral-10k", noisy_spiral, 1);
    run("clip-round-rect-make", make_round_clip, 1);
    run("clip-round-rect-fill", clipped_fill, 1);

    clip_release(round_clip);
    raster_destroy(raster);
    return 0;
}
