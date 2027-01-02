// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// Timing of the path module: flattening and stroking 1000 cubics, with and without dashes, and
// building 100000 lines. It reports numbers and never fails the test.

#define _POSIX_C_SOURCE 200809L

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <time.h>

#include "path/path.h"

enum { RUNS = 101, CURVES = 1000, LINES = 100000 };

static double now_ns(void)
{
    struct timespec ts;
    if (clock_gettime(CLOCK_MONOTONIC, &ts) != 0)
        return 0;
    return (double)ts.tv_sec * 1e9 + (double)ts.tv_nsec;
}

struct total {
    double sum; // keeps the work from being left out
    long lines;
};

static bool total_point(void *context, struct point p)
{
    struct total *t = context;
    t->sum += p.x + p.y;
    t->lines++;
    return true;
}

static bool total_close(void *context)
{
    struct total *t = context;
    t->lines++;
    return true;
}

static int by_value(const void *a, const void *b)
{
    double x = *(const double *)a, y = *(const double *)b;
    return (x > y) - (x < y);
}

static double median(double times[RUNS])
{
    qsort(times, RUNS, sizeof *times, by_value);
    return times[RUNS / 2];
}

static double random_to(double size)
{
    static uint64_t state = 88172645463325252ULL;
    state ^= state << 13;
    state ^= state >> 7;
    state ^= state << 17;
    return (double)(state >> 40) / 16777216.0 * size;
}

int main(void)
{
    struct path curves, lines;
    path_init(&curves);
    path_init(&lines);
    for (int i = 0; i < CURVES; i++) {
        double x = random_to(1000), y = random_to(1000), v[6];
        for (int j = 0; j < 6; j++)
            v[j] = random_to(200) - 100;
        if (!path_move(&curves, NULL, x, y) ||
            !path_cubic(&curves, NULL, x + v[0], y + v[1], x + v[2], y + v[3], x + v[4], y + v[5]))
            return 0;
    }

    static double times[RUNS];
    struct total flat = {0}, t = {0};
    struct path_sink sink = {&flat, total_point, total_point, NULL, total_close};
    for (int run = 0; run < RUNS; run++) {
        flat = (struct total){0};
        double start = now_ns();
        path_flatten(&curves, NULL, 0.1, &sink);
        times[run] = now_ns() - start;
    }
    flat.lines -= CURVES; // the moves
    double ns = median(times);
    printf("bench path: flatten 1000 cubics    %8.1f us  %6.2f ns a line  (%ld lines)\n", ns / 1000,
           ns / (double)flat.lines, flat.lines);

    static const double dash[2] = {6, 3};
    for (int dashed = 0; dashed < 2; dashed++) {
        struct stroke_style style = {.width = 2, .miter_limit = 10};
        style.dash = dashed ? dash : NULL;
        style.dash_count = dashed ? 2 : 0;
        sink.context = &t;
        for (int run = 0; run < RUNS; run++) {
            t = (struct total){0};
            double start = now_ns();
            if (!path_stroke(&curves, &style, NULL, 0.1, &sink))
                return 0;
            times[run] = now_ns() - start;
        }
        ns = median(times);
        printf("bench path: stroke 1000 cubics%s %8.1f us  %6.2f ns a flattened line  "
               "%6.2f ns an outline point (%ld)\n",
               dashed ? " 6,3" : "    ", ns / 1000, ns / (double)flat.lines, ns / (double)t.lines,
               t.lines);
    }

    for (int run = 0; run < RUNS; run++) {
        path_destroy(&lines);
        double start = now_ns();
        bool built = path_move(&lines, NULL, 0, 0);
        for (int i = 0; i < LINES; i++)
            built = built && path_line(&lines, NULL, i, run);
        times[run] = now_ns() - start;
        if (!built)
            return 0;
    }
    ns = median(times);
    printf("bench path: build 100000 lines     %8.1f us  %6.2f ns a line  (sum %g)\n", ns / 1000,
           ns / (double)LINES, flat.sum + t.sum);
    path_destroy(&curves);
    path_destroy(&lines);
    return 0;
}
