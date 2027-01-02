// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// The window server on the machine's own display (ADR-656, ADR-657), and two programs with windows
// that somebody looks at (scene.h).

#include <signal.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

#include "programs.h"
#include "roles.h"
#include "scene.h"
#include "ws_port_device.h"
#include "ws_port_displays.h"

#define BACKGROUND 0xFF204060u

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

// The framebuffer as a server has it that is not ended yet.
static struct ws_device *display_hold(void)
{
    struct ws_devices *devices = ws_devices_create();
    struct ws_device *device = NULL;
    CHECK(devices != NULL && ws_devices_next(devices, &device) && device != NULL);
    enum ws_device_opening opening = WS_DEVICE_HELD;
    int tries = 0;
    while (device != NULL && opening == WS_DEVICE_HELD && tries < 1000) {
        if (tries++ > 0)
            usleep(1000);
        opening = ws_device_open(device);
    }
    CHECK(opening == WS_DEVICE_OPENED);
    printf("display: held, after %d tries\n", tries);
    ws_devices_destroy(devices);
    return device;
}

int display_server_main(void)
{
    const mach_port_t self = mach_task_self();
    const struct role role = role_take(true);
    // The first message to a driver makes the system's libraries take rights of their own.
    ws_port_displays_destroy(ws_port_displays_create());
    names_count();
    const uint32_t before = names_count();
    S.displays = ws_port_displays_create();
    CHECK(S.displays != NULL);
    if (S.displays == NULL)
        return 1;
    const struct ws_port_server_config config = {
        .server = {.epoch = role.epoch, .background = BACKGROUND, .seal = seal_plain},
        .service = role.service,
        .admits = admits_all};
    const struct ws_port_server_host host = ws_port_displays_host(S.displays);
    struct ws_port_server *port = ws_port_server_create(&config, &host);
    CHECK(port != NULL);
    if (port == NULL)
        return 1;
    // Every other server finds it in use, and gets it a little later without being told.
    struct ws_device *held = role.epoch % 2 == 0 ? display_hold() : NULL;
    CHECK(ws_port_displays_start(S.displays, port));
    if (held != NULL) {
        CHECK(ws_port_displays_count(S.displays) == 0);
        const uint64_t from = ws_port_now();
        while (ws_port_now() - from < 50000000) { // the timer ends each turn
            ws_port_server_turn(port, true);
            ws_port_displays_settle(S.displays);
        }
        CHECK(ws_port_displays_count(S.displays) == 0);
        ws_device_close(held);
    }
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

// ---- the programs ----

static struct ws_rect mode(int32_t width, int32_t height)
{
    struct ws_rect screen = {0};
    CHECK(control_send(programs_control(),
                       (struct control){.kind = CONTROL_MODE, .x = width, .y = height}));
    for (int i = 0; i < 500 && (screen.width != width || screen.height != height); i++) {
        scene_stay(10);
        screen = scene_size();
    }
    CHECK(screen.width == width && screen.height == height);
    return screen;
}

static void server_kill(void)
{
    const size_t before = P[0].restores;
    CHECK(control_send(programs_control(), (struct control){.kind = CONTROL_DIE}));
    UNTIL(!all_ready() || P[0].restores != before); // the next one may be there already
}

static int play(bool modes)
{
    programs_connect();
    struct ws_rect screen = scene_display();
    if (screen.width == 0)
        return 1;
    if (modes)
        screen = mode(1280, 800);
    scene_start(screen);
    scene_look(1, screen, 2);

    // Only parts are drawn from now on, in buffers of which each lacks something else.
    for (int i = 0; i < 20; i++) {
        scene_small.x += 13;
        scene_small.y += 7;
        scene_paint(1, 3, scene_small);
        UNTIL(all_ended());
    }
    scene_look(1, screen, 3);

    // The server dies. Neither program draws again, and the picture is there again.
    server_kill();
    scene_look(1, screen, 3);

    program_change(&P[1], op_order(P[1].windows[0], WS_PLACE_OUT, 0));
    program_commit(&P[1]);
    if (modes) {
        const uint64_t from = ws_port_now();
        const uint32_t count = scene_flip(screen, SCENE_MS);
        printf("display: %u pictures in %llu ms\n", count,
               (unsigned long long)(ws_port_now() - from) / 1000000);
        for (int i = 0; i < 6; i++) {
            const bool large = i % 2 == 0;
            // One more frame is on its way when the mode changes.
            scene_paint(0, 4, screen);
            screen = mode(large ? 1920 : 800, large ? 1080 : 600);
            scene_paint(0, 5 + (uint32_t)i, screen);
            if (i < 2)
                scene_look(5 + (uint32_t)i, screen, 0);
        }
    }
    scene_paint(0, 8, screen);
    scene_look(8, screen, 0);
    // Killed while it draws, and with a mode that the next one has to find.
    for (uint32_t i = 0; i < 6; i++) {
        for (uint32_t k = 0; k <= i; k++)
            scene_paint(0, 20 + i + k, screen);
        server_kill();
        if (i % 2 == 0)
            UNTIL(all_ready());
    }
    scene_paint(0, 9, screen);
    UNTIL(all_ready() && all_ended());
    const struct ws_rect after = scene_size();
    printf("display: %d x %d after the servers\n", after.width, after.height);
    if (after.width != screen.width || after.height != screen.height) {
        screen = after;
        scene_paint(0, 9, screen);
    }
    scene_look(9, screen, 0);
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
