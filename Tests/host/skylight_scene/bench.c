// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

/*
 * Timing benchmark for the window scene: the review's reproduction (1024 one-point
 * windows on a 3840x2160 display), a client leaving with 3000 windows, visibility
 * reports for 4096 windows, and one small change beside 4096 windows. It reports
 * numbers, and fails only when something that it times does.
 */
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "ws_region.h"
#include "ws_scene.h"

// The scene and region objects are compiled here so the benchmark can read the
// collected damage count as the review did.
#include "ws_book.c"
#include "ws_cover.c"
#include "ws_region.c"
#include "ws_scene.c"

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

static struct ws_rect R(int x, int y, int w, int h) {
    struct ws_rect r = {x, y, w, h};
    return r;
}

static struct ws_op
op_bounds(ws_window_id id, struct ws_rect r)
{
    struct ws_op op;
    memset(&op, 0, sizeof op);
    op.kind = WS_OP_SET_BOUNDS;
    op.window = id;
    op.u.bounds = r;
    return op;
}

static struct ws_op op_level(ws_window_id id, int32_t level)
{
    struct ws_op op;
    memset(&op, 0, sizeof op);
    op.kind = WS_OP_SET_LEVEL;
    op.window = id;
    op.u.level = level;
    return op;
}

static struct ws_op op_order(ws_window_id id, uint32_t place, ws_window_id relative)
{
    struct ws_op op;
    memset(&op, 0, sizeof op);
    op.kind = WS_OP_ORDER;
    op.window = id;
    op.u.order.place = place;
    op.u.order.relative = relative;
    return op;
}

static void apply(struct ws_scene *s, ws_client_id client, const struct ws_op *ops, size_t n)
{
    size_t failed = 123456;
    enum ws_status st = ws_scene_apply(s, client, ops, n, &failed);
    if (st != WS_OK) {
        printf("bench: commit failed at %zu\n", failed);
        exit(1);
    }
}

static struct ws_scene *scene_with_rect(struct ws_rect display)
{
    struct ws_scene *s = ws_scene_create(1);
    if (s == NULL) {
        printf("bench: out of memory\n");
        exit(1);
    }
    if (ws_scene_set_displays(s, &display, 1) != WS_OK) {
        printf("bench: displays refused\n");
        exit(1);
    }
    return s;
}

static void clear_damage(struct ws_scene *s)
{
    struct ws_region r = {0};
    if (ws_scene_take_damage(s, &r) == WS_OK)
        ws_region_free(&r);
}

// The review's reproduction: one client with 1024 windows on a 3840x2160 display, 512
// one-pixel rows crossing 512 one-pixel columns.
static void bench_crossing(void)
{
    enum { ROWS = 512, COLS = 512, N = ROWS + COLS };
    struct ws_scene *s = scene_with_rect(R(0, 0, 3840, 2160));
    ws_window_id *ids = xalloc(N * sizeof *ids);
    struct ws_op *ops = xalloc(N * sizeof *ops);
    for (int i = 0; i < N; i++) {
        if (ws_scene_window_create(s, 1, &ids[i]) != WS_OK) {
            printf("bench: create failed\n");
            exit(1);
        }
    }
    for (int i = 0; i < ROWS; i++)
        ops[i] = op_bounds(ids[i], R(0, i * 4, 3840, 1));
    for (int j = 0; j < COLS; j++)
        ops[ROWS + j] = op_bounds(ids[ROWS + j], R(j * 7, 0, 1, 2160));
    clear_damage(s);

    double start = now_ms();
    apply(s, 1, ops, N);
    double end = now_ms();
    printf("bench scene: 1024 crossing windows, set bounds (off screen)  %9.3f ms  "
           "collected damage %zu rects\n",
           end - start, s->damage.count);

    for (int i = 0; i < N; i++)
        ops[i] = op_order(ids[i], WS_PLACE_ABOVE, 0);
    start = now_ms();
    apply(s, 1, ops, N);
    end = now_ms();
    printf("bench scene: 1024 crossing windows, order in               %9.3f ms  "
           "collected damage %zu rects\n",
           end - start, s->damage.count);

    struct ws_region out = {0};
    start = now_ms();
    if (ws_scene_take_damage(s, &out) != WS_OK) {
        printf("bench: take damage failed\n");
        exit(1);
    }
    end = now_ms();
    printf("bench scene: 1024 crossing windows, take damage            %9.3f ms  "
           "%zu rects\n",
           end - start, out.count);
    ws_region_free(&out);
    ws_scene_destroy(s);
    free(ids);
    free(ops);
}

// ws_scene_client_gone with 3000 windows of the leaving client on screen.
static void bench_client_gone(void)
{
    enum { N = 3000 };
    struct ws_scene *s = scene_with_rect(R(0, 0, 3840, 2160));
    ws_window_id *ids = xalloc(N * sizeof *ids);
    struct ws_op *ops = xalloc(N * sizeof *ops);
    for (int i = 0; i < N; i++) {
        if (ws_scene_window_create(s, 2, &ids[i]) != WS_OK) {
            printf("bench: create failed\n");
            exit(1);
        }
        ops[i] = op_bounds(ids[i], R((i % 60) * 10, (i / 60) * 10, 30, 30));
    }
    apply(s, 2, ops, N);
    for (int i = 0; i < N; i++)
        ops[i] = op_order(ids[i], WS_PLACE_ABOVE, 0);
    apply(s, 2, ops, N);
    clear_damage(s);

    double start = now_ms();
    ws_scene_client_gone(s, 2);
    double end = now_ms();
    printf("bench scene: client gone with 3000 windows                 %9.3f ms  "
           "collected damage %zu rects\n",
           end - start, s->damage.count);
    ws_scene_destroy(s);
    free(ids);
    free(ops);
}

// Draining the visibility reports of 4096 windows on screen.
static void bench_visibility(void)
{
    enum { N = 4096 };
    struct ws_scene *s = scene_with_rect(R(0, 0, 512, 512));
    ws_window_id *ids = xalloc(N * sizeof *ids);
    struct ws_op *ops = xalloc(N * 2 * sizeof *ops);
    for (int i = 0; i < N; i++) {
        if (ws_scene_window_create(s, 1, &ids[i]) != WS_OK) {
            printf("bench: create failed\n");
            exit(1);
        }
        ops[2 * i] = op_bounds(ids[i], R((i % 64) * 8, (i / 64) * 8, 1, 1));
        ops[2 * i + 1] = op_order(ids[i], WS_PLACE_ABOVE, 0);
    }
    apply(s, 1, ops, N * 2);
    clear_damage(s);

    size_t reports = 0;
    ws_window_id id = 0;
    bool vis = false;
    double start = now_ms();
    ws_scene_update_visibility(s);
    while (ws_scene_next_visibility(s, &id, &vis))
        reports++;
    double end = now_ms();
    printf("bench scene: drain visibility of 4096 windows              %9.3f ms  "
           "%zu reports\n",
           end - start, reports);
    ws_scene_destroy(s);
    free(ids);
    free(ops);
}

// One client's single change beside another client's 4096 windows: another client
// changes one window's level 20 times, reporting median and worst.
static void bench_commit_beside(void)
{
    enum { N = 4096, RUNS = 20 };
    struct ws_scene *s = scene_with_rect(R(0, 0, 512, 512));
    ws_window_id *ids = xalloc(N * sizeof *ids);
    struct ws_op *ops = xalloc(N * sizeof *ops);
    for (int i = 0; i < N; i++) {
        if (ws_scene_window_create(s, 1, &ids[i]) != WS_OK) {
            printf("bench: create failed\n");
            exit(1);
        }
        ops[i] = op_bounds(ids[i], R((i % 64) * 8, (i / 64) * 8, 1, 1));
    }
    apply(s, 1, ops, N);
    for (int i = 0; i < N; i++)
        ops[i] = op_order(ids[i], WS_PLACE_ABOVE, 0);
    apply(s, 1, ops, N);
    ws_window_id other = 0;
    if (ws_scene_window_create(s, 2, &other) != WS_OK) {
        printf("bench: create failed\n");
        exit(1);
    }
    struct ws_op one = op_bounds(other, R(100, 100, 5, 5));
    apply(s, 2, &one, 1);
    one = op_order(other, WS_PLACE_ABOVE, 0);
    apply(s, 2, &one, 1);
    clear_damage(s);

    double times[RUNS];
    for (int k = 0; k < RUNS; k++) {
        struct ws_op change = op_level(other, 7 + k);
        double start = now_ms();
        apply(s, 2, &change, 1);
        double end = now_ms();
        times[k] = end - start;
    }
    for (int i = 1; i < RUNS; i++) {
        double v = times[i];
        int j = i;
        while (j > 0 && times[j - 1] > v) {
            times[j] = times[j - 1];
            j--;
        }
        times[j] = v;
    }
    printf("bench scene: one change beside 4096 windows                median %8.3f ms  "
           "worst %8.3f ms\n",
           (times[RUNS / 2 - 1] + times[RUNS / 2]) / 2.0, times[RUNS - 1]);
    ws_scene_destroy(s);
    free(ids);
    free(ops);
}

// New contents for one window, as a program that draws does it in each frame, beside the
// windows of 15 others.
static void bench_frame_beside(void)
{
    enum { CLIENTS = 15, EACH = 1024 };
    const int runs = 1000;
    struct ws_op *ops = xalloc(EACH * 2 * sizeof *ops);
    for (int others = 0; others < 2; others++) {
        struct ws_scene *s = scene_with_rect(R(0, 0, 512, 512));
        ws_window_id own = 0;
        for (ws_client_id c = 2; others && c < 2 + CLIENTS; c++) {
            for (int i = 0; i < EACH; i++) {
                if (ws_scene_window_create(s, c, &own) != WS_OK)
                    exit(1);
                ops[2 * i] = op_bounds(own, R(i % 512, (int)c, 1, 1));
                ops[2 * i + 1] = op_order(own, WS_PLACE_ABOVE, 0);
            }
            apply(s, c, ops, EACH * 2);
        }
        if (ws_scene_window_create(s, 1, &own) != WS_OK)
            exit(1);
        struct ws_op frame = {.kind = WS_OP_SET_SURFACE, .window = own};
        frame.u.contents.width = frame.u.contents.height = 100;
        double start = now_ms();
        for (int i = 0; i < runs; i++) {
            frame.u.contents.surface = 1 + (uint32_t)i % 2;
            apply(s, 1, &frame, 1);
            ws_client_id client;
            uint32_t surface;
            while (ws_scene_next_released(s, &client, &surface))
                continue;
        }
        double end = now_ms();
        printf("bench scene: a frame's commit beside %5d windows          %9.6f ms\n",
               others ? CLIENTS * EACH : 0, (end - start) / runs);
        ws_scene_destroy(s);
    }
    free(ops);
}

int main(void)
{
    bench_crossing();
    bench_client_gone();
    bench_visibility();
    bench_commit_beside();
    bench_frame_beside();
    return 0;
}
