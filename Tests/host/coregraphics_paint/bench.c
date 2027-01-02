// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// How long the places of 1024 by 1024 pixels take.

#define _POSIX_C_SOURCE 200809L

#include <stdio.h>
#include <time.h>

#include "paint/place.h"

enum { SIDE = 1024, RUNS = 30 };

static double now(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (double)t.tv_sec * 1e3 + (double)t.tv_nsec / 1e6;
}

int main(void)
{
    static const char *const names[] = {"linear", "rings", "two circles", "around"};
    static double row[SIDE];
    const struct point zero = {0, 0}, middle = {512, 512}, side = {400, 500}, far = {1024, 1024};
    const struct affine *m = &affine_identity;
    struct place places[4];
    double sum = 0;

    if (!place_linear(&places[0], m, zero, far, false, false) ||
        !place_circles(&places[1], m, middle, 0, middle, 512, false, false) ||
        !place_circles(&places[2], m, side, 10, middle, 512, false, false) ||
        !place_around(&places[3], m, middle, 0))
        return 1;
    for (int i = 0; i < 4; i++) {
        double best = 1e30;

        for (int run = 0; run < RUNS; run++) {
            double start = now(), time;

            for (int y = 0; y < SIDE; y++) {
                place_row(&places[i], y, 0, SIDE, row);
                sum += row[y] >= 0 ? row[y] : 0;
            }
            time = now() - start;
            best = time < best ? time : best;
        }
        printf("%-12s %6.2f ms\n", names[i], best);
    }
    return sum > 0 ? 0 : 1;
}
