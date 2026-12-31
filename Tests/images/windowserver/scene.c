// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

#include "scene.h"

#include <stdio.h>

#include "../display/pattern.h"
#include "roles.h"
#include "ws_port_message.h"

static struct program_surface *shown[PROGRAMS];
struct ws_rect scene_small = {101, 67, 211, 97};

struct ws_rect scene_size(void)
{
    uint32_t serial = 0;
    struct ws_message answer = {0};
    P[0].display.id = 0;
    UNTIL(ws_client_state(P[0].client) == WS_CLIENT_READY);
    CHECK(ws_client_request(P[0].client, WS_MSG_LIST_DISPLAYS, 0, &serial) == WS_OK);
    UNTIL(ws_client_take_reply(P[0].client, serial, &answer) || answer.type != 0);
    CHECK(answer.u.reply.status == WS_OK && answer.u.reply.value <= 1);
    if (answer.u.reply.value == 1)
        UNTIL(P[0].display.id != 0);
    return P[0].display.bounds;
}

static struct program_surface *pattern(struct program *p, uint32_t picture, struct ws_rect at)
{
    struct program_surface *surface = program_surface(p, (uint32_t)at.width, (uint32_t)at.height);
    for (uint32_t y = 0; y < surface->height; y++) {
        for (uint32_t x = 0; x < surface->width; x++)
            surface->pixels[y * surface->width + x] =
                0xFF000000u | pattern_pixel(picture, (uint32_t)at.x + x, (uint32_t)at.y + y);
    }
    return surface;
}

void scene_paint(size_t program, uint32_t picture, struct ws_rect at)
{
    struct program *p = &P[program];
    struct program_surface *last = shown[program];
    shown[program] = pattern(p, picture, at);
    program_change(p, op_bounds(p->windows[0], at.x, at.y, at.width, at.height));
    program_change(p, op_surface(p->windows[0], shown[program]->number, shown[program]->width,
                                 shown[program]->height));
    program_commit(p);
    if (last != NULL)
        program_surface_end(p, last);
}

void scene_stay(uint32_t milliseconds)
{
    const uint64_t end = ws_port_now() + milliseconds * UINT64_C(1000000);
    while (ws_port_now() < end)
        refresh();
}

void scene_look(uint32_t picture, struct ws_rect screen, uint32_t other)
{
    UNTIL(all_ready() && all_ended());
    printf("display: look %u %d %d", picture, screen.width, screen.height);
    if (other != 0)
        printf(" %u %d %d %d %d", other, scene_small.x, scene_small.y, scene_small.width,
               scene_small.height);
    printf("\n");
    fflush(stdout);
    scene_stay(SCENE_MS);
    printf("display: next\n");
    fflush(stdout);
}

uint32_t scene_flip(struct ws_rect screen, uint32_t milliseconds)
{
    struct program *p = &P[0];
    struct program_surface *pair[2] = {pattern(p, 6, screen), pattern(p, 7, screen)};
    const uint64_t end = ws_port_now() + milliseconds * UINT64_C(1000000);
    uint32_t count = 0;
    while (ws_port_now() < end && failures == 0) {
        const struct program_surface *next = pair[count % 2];
        program_change(p, op_surface(p->windows[0], next->number, next->width, next->height));
        program_commit(p);
        if (++count == 2) {
            UNTIL(all_ended());
            printf("display: either 6 7 %d %d\n", screen.width, screen.height);
            fflush(stdout);
        }
        UNTIL(all_ended());
    }
    printf("display: next\n");
    fflush(stdout);
    scene_paint(0, 1, screen);
    program_surface_end(p, pair[0]);
    program_surface_end(p, pair[1]);
    return count;
}

struct ws_rect scene_display(void)
{
    struct ws_rect screen = {0};
    for (int i = 0; i < 3000 && screen.width == 0; i++) {
        screen = scene_size();
        scene_stay(10);
    }
    CHECK(screen.width > 0);
    printf("display: the server has a display of %d x %d\n", screen.width, screen.height);
    return screen;
}

void scene_start(struct ws_rect screen)
{
    static const struct ws_cursor none = {.shape = WS_CURSOR_HIDDEN};
    // With nobody active the server shows its own arrow. The next server is told again who is.
    CHECK(ws_client_activate(P[0].client, true) == WS_OK);
    for (size_t i = 0; i < PROGRAMS; i++) {
        P[i].windows[0] = program_window(&P[i]);
        CHECK(ws_client_set_cursor(P[i].client, &none) == WS_OK);
        scene_paint(i, (uint32_t)i + 1, i == 0 ? screen : scene_small);
        program_change(&P[i], op_order(P[i].windows[0], WS_PLACE_ABOVE, 0));
        program_commit(&P[i]);
        UNTIL(all_ended());
    }
}
