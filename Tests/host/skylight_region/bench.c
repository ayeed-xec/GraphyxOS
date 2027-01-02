// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

/*
 * Timing benchmark for ws_region: 28 adds of rectangles already inside a 40x40
 * rectangle, the case the review showed turning a small area into a redraw 50 times
 * larger. It reports numbers, and fails only when something that it times does.
 */
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <time.h>

#include "ws_region.h"

#define RUNS 100u

static double now_ms(void)
{
    struct timespec ts;
    if (clock_gettime(CLOCK_MONOTONIC, &ts) != 0)
        return 0.0;
    return (double)ts.tv_sec * 1000.0 + (double)ts.tv_nsec / 1e6;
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

int main(void)
{
    double times[RUNS];
    size_t count = 0;
    uint64_t area = 0;
    for (unsigned run = 0; run < RUNS; run++) {
        struct ws_region r = {0};
        struct ws_rect big = {10, 10, 40, 40};
        if (ws_region_add(&r, big) != WS_OK) {
            printf("bench: add failed\n");
            return 1;
        }
        double start = now_ms();
        for (int i = 0; i < 28; i++) {
            struct ws_rect small = {12 + i, 11 + i, 4, 3};
            if (ws_region_add(&r, small) != WS_OK) {
                printf("bench: add failed\n");
                return 1;
            }
        }
        double end = now_ms();
        times[run] = end - start;
        if (run == 0) {
            count = r.count;
            area = ws_region_area(&r);
        }
        ws_region_free(&r);
    }
    sort_times(times, RUNS);
    double median = (times[RUNS / 2u - 1u] + times[RUNS / 2u]) / 2.0;
    printf("bench region: 28 adds inside one 40x40 rectangle  median %8.4f ms  worst %8.4f ms  "
           "rects %zu  area %llu (was %llu)\n",
           median, times[RUNS - 1u], count, (unsigned long long)area,
           (unsigned long long)(40u * 40u));
    return 0;
}
