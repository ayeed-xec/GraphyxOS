// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// A window server with a display in its memory: three buffers in turn, at 60 Hz.

#include <mach/mk_timer.h>
#include <signal.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "IOSurfaceConnection.h"
#include "programs.h"
#include "roles.h"
#include "ws_port_server.h"

#define BUFFERS 3
#define REFRESH UINT64_C(16666666)

static struct {
    struct role role;
    struct ws_port_server *port;
    struct ws_server *logic;
    uint32_t pixels[BUFFERS][DISPLAY_WIDTH * DISPLAY_HEIGHT];
    uint32_t frames;
    uint32_t turns;
    uint64_t named; // the refresh that the last frame is for
    uint64_t shown;
    mach_port_t refresh;
    uint64_t refresh_at;
    mach_port_t asker; // a send-once right that waits for its answer
    bool end;
} S;

static bool begin_frame(void *context, uint32_t display, struct ws_image *out, uint32_t *age)
{
    (void)context;
    (void)display;
    *out = (struct ws_image){S.pixels[S.frames % BUFFERS], DISPLAY_WIDTH, DISPLAY_HEIGHT,
                             DISPLAY_WIDTH * 4};
    *age = S.frames >= BUFFERS ? BUFFERS : 0;
    return true;
}

static void end_frame(void *context, uint32_t display, uint64_t vsync_ns,
                      const struct ws_region *drawn)
{
    (void)context;
    (void)display;
    (void)drawn;
    if (vsync_ns == 0)
        return;
    S.frames++;
    S.named = vsync_ns;
}

static void refresh_ready(void *context, mach_msg_header_t *message)
{
    (void)context;
    (void)message;
    const uint64_t time = S.refresh_at;
    S.refresh_at = 0;
    uint64_t shown = 0;
    if (S.named != S.shown && S.named <= time + REFRESH / 2)
        shown = S.shown = S.named;
    ws_server_vsync(S.logic, 1, time, shown);
}

static void refresh_set(void)
{
    if (S.refresh_at != 0 || (S.named == S.shown && !ws_server_wants_vsync(S.logic, 1)))
        return;
    uint64_t now = ws_port_now();
    S.refresh_at = now - now % REFRESH + REFRESH;
    mk_timer_arm(S.refresh, ws_port_ticks(S.refresh_at));
}

static void control_ready(void *context, mach_msg_header_t *message)
{
    (void)context;
    const struct control *what = (const struct control *)message;
    if (message->msgh_id != CONTROL_ID || message->msgh_size != sizeof *what)
        return;
    struct ws_input input = {.time_ns = what->time_ns != 0 ? what->time_ns : ws_port_now()};
    switch (what->kind) {
    case CONTROL_POINTER:
        input.type = WS_INPUT_POINTER;
        input.x = what->x;
        input.y = what->y;
        CHECK(ws_server_input(S.logic, &input) == WS_OK);
        break;
    case CONTROL_BUTTON:
        input.type = WS_INPUT_BUTTON;
        input.button = (uint16_t)what->button;
        input.down = what->down != 0;
        CHECK(ws_server_input(S.logic, &input) == WS_OK);
        break;
    case CONTROL_KEY:
        input.type = WS_INPUT_KEY;
        input.key_code = (uint16_t)what->x;
        input.modifiers = (uint32_t)what->y;
        input.repeat = what->button != 0;
        input.down = what->down != 0;
        CHECK(ws_server_input(S.logic, &input) == WS_OK);
        break;
    case CONTROL_DIE:
        kill(getpid(), SIGKILL);
        break;
    case CONTROL_ASK: // answered after the turn, for this may be within a frame
        if (S.asker != MACH_PORT_NULL)
            ws_port_release(S.asker);
        S.asker = message->msgh_remote_port;
        message->msgh_remote_port = MACH_PORT_NULL;
        break;
    case CONTROL_END:
        S.end = true;
        break;
    default:
        break;
    }
}

static void state_tell(void)
{
    if (S.asker == MACH_PORT_NULL)
        return;
    struct ws_port_server_counts counts = ws_port_server_count(S.port);
    struct state state = {.header = {.msgh_bits = MACH_MSGH_BITS(MACH_MSG_TYPE_MOVE_SEND_ONCE, 0),
                                     .msgh_size = sizeof state,
                                     .msgh_remote_port = S.asker,
                                     .msgh_id = CONTROL_ID},
                          .epoch = S.role.epoch,
                          .idle = ws_server_wake_time(S.logic) == 0,
                          .turns = S.turns,
                          .frames = S.frames,
                          .connections = (uint32_t)counts.connections,
                          .programs = (uint32_t)counts.programs,
                          .surfaces = (uint32_t)counts.surfaces,
                          .mapped = counts.mapped,
                          .names = names_count(),
                          .footprint = footprint(),
                          .picture = S.frames == 0 ? 0
                                                   : picture_sum(S.pixels[(S.frames - 1) % BUFFERS],
                                                                 DISPLAY_WIDTH * DISPLAY_HEIGHT)};
    S.asker = MACH_PORT_NULL;
    if (mach_msg(&state.header, MACH_SEND_MSG | MACH_SEND_TIMEOUT, sizeof state, 0, MACH_PORT_NULL,
                 0, MACH_PORT_NULL) != MACH_MSG_SUCCESS)
        mach_msg_destroy(&state.header);
}

int server_main(void)
{
    const mach_port_t self = mach_task_self();
    S.role = role_take(true);
    S.refresh = mk_timer_create();
    CHECK(S.refresh != MACH_PORT_NULL);
    // Whatever the first call of these makes, it has made: the connection to IOSurface.kext, and
    // what libdispatch keeps for a process that calls a driver.
    struct IOSurfaceInfo none;
    CHECK(connection_look_up(kIOSurfaceMethodLookup, 0, &none) != KERN_SUCCESS);
    names_count();
    const uint32_t before = names_count();
    struct ws_port_server_config config = {
        .server = {.epoch = S.role.epoch, .background = 0xFF204060u, .seal = seal_plain},
        .service = S.role.service,
        .admits = admits_all};
    struct ws_port_server_host host = {NULL, begin_frame, end_frame};
    S.port = ws_port_server_create(&config, &host);
    CHECK(S.port != NULL);
    if (S.port == NULL)
        return 1;
    S.logic = ws_port_server_logic(S.port);
    const struct ws_display display = {
        .id = 1, .bounds = {0, 0, DISPLAY_WIDTH, DISPLAY_HEIGHT}, .scale = 1, .refresh_mhz = 60000};
    CHECK(ws_server_set_displays(S.logic, &display, 1, ws_port_now()) == WS_OK);
    CHECK(ws_port_server_add_source(S.port, S.role.control, WS_PORT_SOURCE_INPUT, control_ready,
                                    NULL));
    CHECK(
        ws_port_server_add_source(S.port, S.refresh, WS_PORT_SOURCE_DISPLAY, refresh_ready, NULL));
    while (!S.end) {
        if (++S.turns == S.role.die_at)
            kill(getpid(), SIGKILL);
        ws_port_server_turn(S.port, true);
        refresh_set();
        state_tell();
    }
    ws_port_server_destroy(S.port);
    CHECK(names_count() == before);
    // The kernel gives the service's port back to process 1.
    mach_port_mod_refs(self, S.role.service, MACH_PORT_RIGHT_RECEIVE, -1);
    mach_port_mod_refs(self, S.role.control, MACH_PORT_RIGHT_RECEIVE, -1);
    return failures != 0;
}
