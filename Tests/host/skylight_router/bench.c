// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

/*
 * Timing benchmark for the input router: ws_router_windows_gone with a queue holding
 * 3900 events of one window, the case the review found quadratic in the queue. It
 * reports numbers, and fails only when something that it times does.
 */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "ws_router.h"

#define RUNS 20u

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

static struct ws_input ptr(double x, double y, double dx, double dy, uint64_t t)
{
    struct ws_input in;
    memset(&in, 0, sizeof(in));
    in.type = WS_INPUT_POINTER;
    in.x = x;
    in.y = y;
    in.delta_x = dx;
    in.delta_y = dy;
    in.time_ns = t;
    return in;
}

static uint64_t ms(uint64_t n)
{
    return n * UINT64_C(1000000);
}

int main(void)
{
    enum { PAIRS = 1300 };
    static const struct ws_rect r1 = {0, 0, 100, 100};
    struct ws_target ts[1] = {{1, 1, r1, false}};
    struct ws_event ev[8];
    double times[RUNS];
    size_t pending = 0;
    size_t left = 0;
    for (unsigned run = 0; run < RUNS; run++) {
        struct ws_router *r = ws_router_create(NULL);
        if (r == NULL) {
            printf("bench: out of memory\n");
            return 1;
        }
        if (ws_router_activate(r, 1, 1) != WS_OK) {
            printf("bench: activate failed\n");
            return 1;
        }
        struct ws_input in = ptr(10, 10, 10, 10, 1000);
        if (ws_router_input(r, &in, ts, 1) != WS_OK) {
            printf("bench: input failed\n");
            return 1;
        }
        while (ws_router_next(r, 1, &ev[0]))
            ;
        for (int i = 0; i < PAIRS; i++) {
            in = ptr(500, 500, 490, 490, ms(10 + (uint64_t)i * 2));
            if (ws_router_input(r, &in, ts, 1) != WS_OK) {
                printf("bench: input failed\n");
                return 1;
            }
            in = ptr(10, 10, -490, -490, ms(11 + (uint64_t)i * 2));
            if (ws_router_input(r, &in, ts, 1) != WS_OK) {
                printf("bench: input failed\n");
                return 1;
            }
        }
        pending = ws_router_pending(r, 1);
        double start = now_ms();
        ws_router_windows_gone(r, 1, &(ws_window_id){1}, 1);
        double end = now_ms();
        times[run] = end - start;
        left = ws_router_pending(r, 1);
        ws_router_destroy(r);
    }
    sort_times(times, RUNS);
    printf("bench router: window gone, %zu queued events  median %8.3f ms  worst %8.3f ms  "
           "left %zu\n",
           pending, (times[RUNS / 2u - 1u] + times[RUNS / 2u]) / 2.0, times[RUNS - 1u], left);
    return 0;
}
