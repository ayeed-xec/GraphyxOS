// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// WS-11: two programs and the server play one script, and the server dies before any one of its
// messages. At the end everything must be as if nothing had happened: the picture, the windows as
// each program believes them, which program is active, the cursor; and no program waits.

#include "programs.h"

#define A (&P[0])
#define B (&P[1])

static size_t script_messages;

static uint64_t picture(void)
{
    uint64_t sum = UINT64_C(14695981039346656037);
    const struct machine_display *d = &M.displays[0];
    size_t count = (size_t)d->display.bounds.width * (size_t)d->display.bounds.height;
    for (size_t i = 0; i < count && d->last != 0; i++)
        sum = (sum ^ d->buffers[d->last - 1].pixels[i]) * UINT64_C(1099511628211);
    return sum;
}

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
        CHECK(info->client == p->peer->id && info->client == belief->client);
        CHECK(info->pid == p->pid);
        CHECK(memcmp(&info->bounds, &belief->bounds, sizeof info->bounds) == 0);
        CHECK(info->level == belief->level && info->alpha == belief->alpha);
        CHECK(info->flags == belief->flags && info->on_screen == belief->on_screen);
    }
}

static uint64_t play(void)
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
    // The script is over. What follows only looks.
    script_messages = carried;
    struct trouble during = trouble;
    trouble.fault = FAULT_NONE;
    pointer(30, 30);
    UNTIL(ws_server_wake_time(M.server) == 0);

    // As ws_server.h says of any moment, and as the programs believe.
    picture_check();
    carry();
    belief_check(A);
    belief_check(B);
    CHECK(M.active == A->peer->id);
    CHECK(memcmp(&A->peer->cursor, &cursor, sizeof cursor) == 0);
    CHECK(B->peer->cursor.shape == WS_CURSOR_HIDDEN);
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
    uint64_t sum = picture();
    programs_stop();
    trouble = during;
    return sum;
}

int main(void)
{
    static const char *const names[FAULTS] = {"none", "server dies", "connection breaks",
                                              "connection stale", "server dies twice"};
    uint64_t expected = play();
    CHECK(expected == play()); // the script is the same each time
    size_t messages = script_messages;
    CHECK(messages > 150);
    for (trouble.fault = FAULT_SERVER_DIES; trouble.fault < FAULTS; trouble.fault++) {
        size_t stops = 0;
        for (trouble.at = 1; trouble.at <= messages; trouble.at++) {
            trouble.also = trouble.at + 1 + trouble.at * 7 % 37;
            unsigned long before = failures;
            CHECK(play() == expected);
            stops++;
            if (failures != before) {
                fprintf(stderr, "with: %s, before message %zu\n", names[trouble.fault], trouble.at);
                if (failures > 20)
                    return 1;
            }
        }
        printf("%s: before each of %zu messages\n", names[trouble.fault], stops);
    }
    printf("skylight_joined: %lu checks, %lu failed\n", checks, failures);
    return failures != 0;
}
