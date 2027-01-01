// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// The budgets of Docs/design/WINDOWSERVER.md, through both halves, without sanitizers. What the
// machine does beside them (copying a message, looking up a client) is in the times. The host's
// ways between processes are not. The times are printed; a run fails only when one is ten times
// over, so that a slow machine does not fail it.

#include <time.h>

#include "wires.h"

#define ROUNDS 201

static double now_ms(void)
{
    struct timespec t;
    timespec_get(&t, TIME_UTC);
    return (double)t.tv_sec * 1e3 + (double)t.tv_nsec / 1e6;
}

static int compare(const void *a, const void *b)
{
    const double *x = a;
    const double *y = b;
    return (*x > *y) - (*x < *y);
}

static void tell(const char *what, double *times, int count, double allowed)
{
    qsort(times, (size_t)count, sizeof *times, compare);
    double median = times[count / 2];
    printf("skylight_joined bench: %-52s median %8.4f ms, worst %8.4f ms (allowed %.1f)\n", what,
           median, times[count - 1], allowed);
    CHECK(median <= allowed * 3); // a busy machine passes, work without a bound does not
}

static struct program_surface shared; // one memory for all windows: only their number counts here

static ws_window_id window_make(struct program *p, struct ws_rect bounds, uint32_t flags)
{
    ws_window_id window = program_window(p);
    program_change(p,
                   (struct ws_op){.kind = WS_OP_SET_BOUNDS, .window = window, .u.bounds = bounds});
    program_change(p, op_flags(window, flags));
    program_change(p, op_surface(window, shared.number, shared.width, shared.height));
    program_change(p, op_order(window, WS_PLACE_ABOVE, 0));
    program_commit(p);
    return window;
}

static void surface_make(struct program *p, uint32_t width, uint32_t height, uint32_t pixel)
{
    struct program_surface *surface = program_surface(p, width, height);
    for (size_t i = 0; i < (size_t)width * height; i++)
        surface->pixels[i] = pixel;
    shared = *surface;
}

static void bench_display(void)
{
    double times[ROUNDS];
    programs_start();
    static const struct ws_display display = {1, {0, 0, 1710, 1112}, 2, 60000};
    machine_displays(&display, 1, WS_OK);
    surface_make(&P[0], 680, 520, 0xFF402010u);
    ws_window_id window = 0;
    // The scene of skylight_composite's bench.c: every other window is half see-through.
    for (int i = 0; i < 30; i++) {
        struct ws_rect bounds = {i % 6 * 285 - 15, i / 6 * 222 - 10, 340, 260};
        window = window_make(&P[0], bounds, i % 2 == 0 ? WS_WINDOW_OPAQUE : 0);
        program_change(&P[0], op_alpha(window, i % 2 == 0 ? 1.0f : 0.5f));
        program_commit(&P[0]);
    }
    UNTIL(all_ended());
    // Its whole picture is new, on a display of which all must be drawn again.
    for (int i = 0; i < 21; i++) {
        M.forget_buffers = true;
        program_change(&P[0], op_surface(window, shared.number, shared.width, shared.height));
        program_commit(&P[0]);
        carry();
        M.now = ws_server_wake_time(M.server);
        double start = now_ms();
        CHECK(ws_server_compose(M.server, M.now) == WS_OK);
        times[i] = now_ms() - start;
        UNTIL(all_ended());
    }
    tell("a full 1710x1112 display at scale 2, 30 windows", times, 21, 8);
    M.forget_buffers = false;
    M.buffers_in_turn = true;
    for (int i = 0; i < 12; i++) {
        program_change(&P[0], op_surface(window, shared.number, shared.width, shared.height));
        program_commit(&P[0]);
        UNTIL(all_ended());
    }
    for (int i = 0; i < ROUNDS; i++) {
        struct ws_op op = op_surface(window, shared.number, shared.width, shared.height);
        op.u.contents.damage = (struct ws_rect){0, 0, 200, 40}; // 100 by 20 points
        program_change(&P[0], op);
        program_commit(&P[0]);
        carry();
        M.now = ws_server_wake_time(M.server);
        double start = now_ms();
        CHECK(ws_server_compose(M.server, M.now) == WS_OK);
        times[i] = now_ms() - start;
        UNTIL(all_ended());
    }
    tell("100x20 points of damage, 30 windows", times, ROUNDS, 0.2);
    programs_stop();
}

static void bench_changes(void)
{
    static double times[ROUNDS];
    static ws_window_id window[500];
    programs_start();
    static const struct ws_display display = {1, {0, 0, 1710, 1112}, 1, 60000};
    machine_displays(&display, 1, WS_OK);
    surface_make(&P[0], 100, 80, 0xFF402010u);
    for (int i = 0; i < 500; i++) {
        struct ws_rect bounds = {i % 25 * 64, i / 25 * 50, 100, 80};
        window[i] = window_make(&P[0], bounds, WS_WINDOW_OPAQUE);
    }
    UNTIL(all_ended());
    for (int round = 0; round < ROUNDS; round++) {
        double start = now_ms();
        for (int i = 0; i < 100; i++) {
            int at = (round * 100 + i) % 500;
            program_change(&P[0], op_bounds(window[at], at % 25 * 64 + round % 7,
                                            at / 25 * 50 + round % 5, 100, 80));
        }
        program_commit(&P[0]);
        carry(); // both halves, and the answer
        times[round] = now_ms() - start;
        UNTIL(all_ended());
    }
    tell("a commit of 100 changes with 500 windows", times, ROUNDS, 1);

    for (int i = 0; i < ROUNDS; i++) {
        double start = now_ms();
        pointer(100 + i % 3 * 300, 100 + i);
        carry();
        times[i] = now_ms() - start;
    }
    CHECK(P[0].events >= ROUNDS);
    tell("input until the program has it, 500 windows", times, ROUNDS, 1);

    // The server dies: until the picture is there again, without the wait for the refresh.
    size_t restores = P[0].restores;
    for (int i = 0; i < 21; i++) {
        double start = now_ms();
        trouble = (struct trouble){FAULT_SERVER_DIES, carried + 1, 0};
        program_change(&P[0], op_level(window[0], i));
        program_commit(&P[0]);
        UNTIL(all_ready() && all_ended());
        times[i] = now_ms() - start;
    }
    CHECK(P[0].restores == restores + 21);
    tell("restart and restore of 500 windows", times, 21, 100);
    trouble.fault = FAULT_NONE;
    picture_check();

    // A program with 500 windows dies.
    double start = now_ms();
    peer_disconnect(program_peer(&P[0]));
    M.now = ws_server_wake_time(M.server);
    CHECK(ws_server_compose(M.server, M.now) == WS_OK);
    times[0] = now_ms() - start;
    tell("500 windows gone after their program dies", times, 1, 10);
    programs_stop();
}

// In the machine's time, that goes from refresh to refresh: nothing here depends on this computer.
static void bench_presented(void)
{
    static double times[ROUNDS];
    programs_start();
    surface_make(&P[0], 10, 10, 0xFF402010u);
    ws_window_id window = window_make(&P[0], (struct ws_rect){0, 0, 10, 10}, 0);
    UNTIL(all_ended());
    for (int i = 0; i < ROUNDS; i++) {
        // At any moment between two refreshes.
        uint64_t committed = M.now + (uint64_t)i * 7919 % 1000 * (REFRESH_NS / 1000);
        while (ws_server_wake_time(M.server) != 0)
            refresh();
        committed = M.now + (uint64_t)i * 7919 % 1000 * (REFRESH_NS / 1000);
        M.now = committed;
        program_change(&P[0], op_surface(window, shared.number, 10, 10));
        program_commit(&P[0]);
        carry();
        while (!all_ended() && M.now < committed + 10 * REFRESH_NS) {
            refresh();
            carry();
        }
        CHECK(all_ended());
        times[i] = (double)(M.now - committed) / 1e6;
    }
    qsort(times, ROUNDS, sizeof times[0], compare);
    printf("skylight_joined bench: %-52s median %8.4f ms, worst %8.4f ms (allowed 25.0, 34.0)\n",
           "commit until PRESENTED at 60 Hz", times[ROUNDS / 2], times[ROUNDS - 1]);
    CHECK(times[ROUNDS / 2] <= 25.5 && times[ROUNDS - 1] <= 34);
    programs_stop();
}

int main(void)
{
    bench_display();
    bench_changes();
    bench_presented();
    printf("skylight_joined bench: %lu failed\n", failures);
    return failures != 0;
}
