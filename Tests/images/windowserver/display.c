// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// The window server on the machine's own display (ADR-656, ADR-657): two programs with windows,
// whose pixels are the patterns that Tests/boot/display/look.c finds again on the screen. A line
// "display: look ..." says what must be there until "display: next".

#include <signal.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

#include "../display/pattern.h"
#include "programs.h"
#include "roles.h"
#include "ws_port_displays.h"

#define BACKGROUND 0xFF204060u
#define PICTURE_MS 4000

// ---- the server ----

static struct {
    struct ws_port_displays *displays;
    struct ws_server *logic;
    bool end;
} S;

static void control_ready(void *context, mach_msg_header_t *message)
{
    (void)context;
    const struct control *what = (const struct control *)message;
    if (message->msgh_id != CONTROL_ID || message->msgh_size != sizeof *what)
        return;
    switch (what->kind) {
    case CONTROL_MODE:
        CHECK(ws_port_displays_set_mode(S.displays, 1, (uint32_t)what->x, (uint32_t)what->y));
        break;
    case CONTROL_DIE:
        kill(getpid(), SIGKILL);
        break;
    case CONTROL_END:
        S.end = true;
        break;
    default:
        break;
    }
}

int display_server_main(void)
{
    const mach_port_t self = mach_task_self();
    const struct role role = role_take(true);
    names_count();
    const uint32_t before = names_count();
    S.displays = ws_port_displays_create();
    CHECK(S.displays != NULL);
    if (S.displays == NULL)
        return 1;
    const struct ws_port_server_config config = {
        .server = {.epoch = role.epoch, .background = BACKGROUND, .seal = seal_plain},
        .service = role.service};
    const struct ws_port_server_host host = ws_port_displays_host(S.displays);
    struct ws_port_server *port = ws_port_server_create(&config, &host);
    CHECK(port != NULL && ws_port_displays_start(S.displays, port));
    if (port == NULL)
        return 1;
    S.logic = ws_port_server_logic(port);
    CHECK(ws_port_server_add_source(port, role.control, WS_PORT_SOURCE_INPUT, control_ready, NULL));
    while (!S.end) {
        ws_port_server_turn(port, true);
        ws_port_displays_settle(S.displays);
    }
    CHECK(ws_port_displays_count(S.displays) == 1);
    ws_port_server_destroy(port);
    ws_port_displays_destroy(S.displays);
    CHECK(names_count() == before);
    mach_port_mod_refs(self, role.service, MACH_PORT_RIGHT_RECEIVE, -1);
    mach_port_mod_refs(self, role.control, MACH_PORT_RIGHT_RECEIVE, -1);
    return failures != 0;
}

// ---- the programs: P[0] has the window that is as large as the display, P[1] a small one ----

static struct program_surface *shown[PROGRAMS];
static struct ws_rect small = {101, 67, 211, 97};

static struct ws_rect size_ask(void)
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

// A window shows a picture as the screen has it at that place.
static void paint(size_t program, uint32_t picture, struct ws_rect at)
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

// For a while, in which the programs go on.
static void stay(uint32_t milliseconds)
{
    const uint64_t end = ws_port_now() + milliseconds * UINT64_C(1000000);
    while (ws_port_now() < end)
        refresh();
}

static void look(uint32_t picture, struct ws_rect screen, uint32_t other)
{
    UNTIL(all_ready() && all_ended());
    printf("display: look %u %d %d", picture, screen.width, screen.height);
    if (other != 0)
        printf(" %u %d %d %d %d", other, small.x, small.y, small.width, small.height);
    printf("\n");
    fflush(stdout);
    stay(PICTURE_MS);
    printf("display: next\n");
    fflush(stdout);
}

// Two pictures in turn, each for one frame. Nobody may see a part of both.
static uint32_t flip(struct ws_rect screen, uint32_t milliseconds)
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
    paint(0, 1, screen);
    program_surface_end(p, pair[0]);
    program_surface_end(p, pair[1]);
    return count;
}

static struct ws_rect mode(int32_t width, int32_t height)
{
    struct ws_rect screen = {0};
    CHECK(control_send(programs_control(),
                       (struct control){.kind = CONTROL_MODE, .x = width, .y = height}));
    for (int i = 0; i < 500 && (screen.width != width || screen.height != height); i++) {
        stay(10);
        screen = size_ask();
    }
    CHECK(screen.width == width && screen.height == height);
    return screen;
}

static void server_kill(void)
{
    CHECK(control_send(programs_control(), (struct control){.kind = CONTROL_DIE}));
    UNTIL(!all_ready());
}

static int play(bool modes)
{
    static const struct ws_cursor none = {.shape = WS_CURSOR_HIDDEN};
    struct ws_rect screen = {0};
    programs_connect();
    // The display may come after the server.
    for (int i = 0; i < 3000 && screen.width == 0; i++) {
        screen = size_ask();
        stay(10);
    }
    CHECK(screen.width > 0);
    printf("display: the server has a display of %d x %d\n", screen.width, screen.height);
    if (screen.width == 0)
        return 1;
    if (modes)
        screen = mode(1280, 800);
    for (size_t i = 0; i < PROGRAMS; i++) {
        P[i].windows[0] = program_window(&P[i]);
        CHECK(ws_client_set_cursor(P[i].client, &none) == WS_OK);
        paint(i, (uint32_t)i + 1, i == 0 ? screen : small);
        program_change(&P[i], op_order(P[i].windows[0], WS_PLACE_ABOVE, 0));
        program_commit(&P[i]);
        UNTIL(all_ended());
    }
    look(1, screen, 2);

    // Only parts are drawn from now on, in buffers of which each lacks something else.
    for (int i = 0; i < 20; i++) {
        small.x += 13;
        small.y += 7;
        paint(1, 3, small);
        UNTIL(all_ended());
    }
    look(1, screen, 3);

    // The server dies. Neither program draws again, and the picture is there again.
    server_kill();
    look(1, screen, 3);

    program_change(&P[1], op_order(P[1].windows[0], WS_PLACE_OUT, 0));
    program_commit(&P[1]);
    if (modes) {
        const uint64_t from = ws_port_now();
        const uint32_t count = flip(screen, PICTURE_MS);
        printf("display: %u pictures in %llu ms\n", count,
               (unsigned long long)(ws_port_now() - from) / 1000000);
        for (int i = 0; i < 6; i++) {
            const bool large = i % 2 == 0;
            // One more frame is on its way when the mode changes.
            paint(0, 4, screen);
            screen = mode(large ? 1920 : 800, large ? 1080 : 600);
            paint(0, 5 + (uint32_t)i, screen);
            if (i < 2)
                look(5 + (uint32_t)i, screen, 0);
        }
    }
    paint(0, 8, screen);
    look(8, screen, 0);
    // Killed while it draws, and with a mode that the next one has to find.
    for (uint32_t i = 0; i < 6; i++) {
        for (uint32_t k = 0; k <= i; k++)
            paint(0, 20 + i + k, screen);
        server_kill();
        if (i % 2 == 0)
            UNTIL(all_ready());
    }
    paint(0, 9, screen);
    UNTIL(all_ready() && all_ended());
    const struct ws_rect after = size_ask();
    printf("display: %d x %d after the servers\n", after.width, after.height);
    if (after.width != screen.width || after.height != screen.height) {
        screen = after;
        paint(0, 9, screen);
    }
    look(9, screen, 0);
    programs_stop();
    return failures != 0;
}

int display_single_main(void)
{
    return play(false);
}

int display_modes_main(void)
{
    return play(true);
}
