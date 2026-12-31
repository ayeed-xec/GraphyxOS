// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// The script of WS-11. At its end everything must be as if nothing had happened on the way: the
// picture, the windows as each program believes them, which program is active, the cursor; and no
// program waits.

#include <string.h>

#include "programs.h"

#define A (&P[0])
#define B (&P[1])

// The server's word for each of a program's windows, against the program's.
static void belief_check(struct program *p)
{
    for (size_t i = 0; i < PROGRAM_WINDOWS; i++) {
        const struct ws_window_info *belief = ws_client_window(p->client, p->windows[i]);
        if (belief == NULL)
            continue;
        uint32_t serial;
        struct ws_message answer = {0};
        CHECK(ws_client_request(p->client, WS_MSG_QUERY_WINDOW, belief->window, &serial) == WS_OK);
        carry();
        CHECK(ws_client_take_reply(p->client, serial, &answer));
        CHECK(answer.type == WS_MSG_WINDOW_INFO);
        const struct ws_window_info *info = &answer.u.info;
        CHECK(info->client == belief->client);
        CHECK(info->pid == p->pid);
        CHECK(memcmp(&info->bounds, &belief->bounds, sizeof info->bounds) == 0);
        CHECK(info->level == belief->level && info->alpha == belief->alpha);
        CHECK(info->flags == belief->flags && info->on_screen == belief->on_screen);
    }
}

uint64_t script_play(void)
{
    struct program_surface *a[3][2];
    struct program_surface *b[2][2];
    programs_start();
    for (size_t i = 0; i < 3; i++) {
        A->windows[i] = program_window(A);
        a[i][0] = program_surface(A, 20, 16);
        a[i][1] = program_surface(A, 20, 16);
        // The programs' windows lie between each other by their levels: a restart keeps the
        // order of one program's windows, but not that of two programs'.
        program_change(A, op_level(A->windows[i], i == 1 ? 2 : 0));
        program_change(A, op_bounds(A->windows[i], 3 + (int32_t)i * 9, 4 + (int32_t)i * 6, 20, 16));
        program_change(A, op_order(A->windows[i], WS_PLACE_ABOVE, 0));
    }
    program_draw(A, A->windows[0], a[0], 0xFFA00000u, 0);
    for (size_t i = 0; i < 2; i++) {
        B->windows[i] = program_window(B);
        b[i][0] = program_surface(B, 14, 14);
        b[i][1] = program_surface(B, 14, 14);
        program_change(B, op_level(B->windows[i], i == 0 ? 1 : 3));
        program_change(B, op_bounds(B->windows[i], 10 + (int32_t)i * 30, 20, 14, 14));
        program_change(B, op_flags(B->windows[i], i == 0 ? WS_WINDOW_SHADOW : WS_WINDOW_OPAQUE));
        program_change(B, op_order(B->windows[i], WS_PLACE_BELOW, 0));
        program_draw(B, B->windows[i], b[i], 0x80008000u >> i, 0);
    }
    CHECK(ws_client_activate(A->client, true) == WS_OK);
    CHECK(ws_client_set_key_window(A->client, A->windows[0]) == WS_OK);
    struct program_surface *hand = program_surface(A, 8, 8);
    for (size_t i = 0; i < 64; i++)
        hand->pixels[i] = 0xFF00FFFFu;
    struct ws_cursor cursor = {WS_CURSOR_SURFACE, hand->number, 1, 2, 3};
    CHECK(ws_client_set_cursor(A->client, &cursor) == WS_OK);

    // Both draw at their own pace, each window with two surfaces in turn.
    for (uint32_t frame = 1; frame < 7; frame++) {
        for (size_t i = 0; i < 3; i++)
            program_draw(A, A->windows[i], a[i], 0xFFA00000u + (uint32_t)i * 90, frame);
        if (frame % 2 == 0)
            program_draw(B, B->windows[0], b[0], 0x80008000u, frame / 2);
        pointer(20 + frame, 20);
        refresh();
        if (frame == 2) {
            // A click on B makes it active; then A ends a window and goes on.
            pointer(45, 25);
            button(0, true);
            carry();
            button(0, false);
        }
        if (frame == 3) {
            program_change(A, op_order(A->windows[0], WS_PLACE_ABOVE, A->windows[2]));
            program_change(A, op_alpha(A->windows[2], 0.5f));
        }
    }
    CHECK(ws_client_set_cursor(B->client, &(struct ws_cursor){.shape = WS_CURSOR_HIDDEN}) == WS_OK);
    program_change(A, op_destroy(A->windows[2]));
    program_surface_end(A, a[2][0]);
    program_surface_end(A, a[2][1]);
    program_commit(A);
    CHECK(ws_client_window(A->client, A->windows[2]) == NULL);
    A->windows[3] = program_window(A);
    program_change(A, op_bounds(A->windows[3], 40, 2, 20, 16));
    program_change(A, op_order(A->windows[3], WS_PLACE_ABOVE, 0));
    a[2][0] = program_surface(A, 20, 16);
    a[2][1] = program_surface(A, 20, 16);
    program_draw(A, A->windows[3], a[2], 0xFF3030F0u, 0);
    program_draw(A, A->windows[3], a[2], 0xFF3030F0u, 1);
    program_change(A, op_order(A->windows[1], WS_PLACE_OUT, 0));
    program_commit(A);
    // Nobody knows whether the click came through, or a wish of before: who is active now is said.
    CHECK(ws_client_activate(B->client, false) == WS_OK);
    CHECK(ws_client_activate(A->client, true) == WS_OK);
    UNTIL(all_ready() && all_ended() && A->active && !B->active);
    trouble_over();
    pointer(30, 30);
    UNTIL(server_idle());

    server_check((const struct ws_cursor[PROGRAMS]){cursor, {.shape = WS_CURSOR_HIDDEN}});
    belief_check(A);
    belief_check(B);
    CHECK(A->downs == 0 && B->downs == 0 && B->entered == 0);
    uint32_t serial;
    struct ws_message answer = {0};
    CHECK(ws_client_request(A->client, WS_MSG_LIST_WINDOWS, 1, &serial) == WS_OK);
    carry();
    CHECK(ws_client_take_reply(A->client, serial, &answer) && answer.u.reply.value == 5);
    // Every surface that no window shows is free again.
    for (size_t i = 0; i < 2; i++) {
        size_t in_use = 0;
        for (size_t k = 0; k < PROGRAM_SURFACES; k++) {
            uint32_t number = P[i].surfaces[k].number;
            in_use += number != 0 && !ws_client_surface_free(P[i].client, number);
        }
        CHECK(in_use == (i == 0 ? 4 : 2)); // three windows and the cursor; two windows
    }
    uint64_t sum = server_picture();
    programs_stop();
    return sum;
}
