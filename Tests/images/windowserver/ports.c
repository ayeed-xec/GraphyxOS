// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// The world of the joined script (Tests/host/skylight_joined) in a booted system: both programs
// here, each with a connection of its own, and the server in another process, that may die.

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "programs.h"
#include "roles.h"
#include "ws_port_client.h"
#include "ws_port_message.h"

mach_port_t (*service_find)(void);
static struct role role;
static struct ws_port_client *clients[PROGRAMS];
static struct state last;

static struct {
    bool is;
    size_t program;
    size_t restores; // of the other one, when it began
} held;

void program_hold(size_t program)
{
    held.program = program;
    held.restores = P[1 - program].restores;
    held.is = true;
}

// A right as bootstrap_look_up gives one. The port is the same whichever server has it.
static mach_port_t find_service(void *context)
{
    (void)context;
    if (service_find != NULL)
        return service_find();
    if (mach_port_mod_refs(mach_task_self(), role.service, MACH_PORT_RIGHT_SEND, 1) != KERN_SUCCESS)
        return MACH_PORT_NULL;
    return role.service;
}

static struct ws_port_client *client_new(void)
{
    struct ws_port_client *client =
        ws_port_client_create(&(struct ws_port_client_config){NULL, find_service});
    if (client == NULL)
        abort();
    return client;
}

void programs_connect(void)
{
    if (role.service == MACH_PORT_NULL && service_find == NULL)
        role = role_take(false);
    for (size_t i = 0; i < PROGRAMS; i++) {
        clients[i] = client_new();
        P[i].pid = (uint32_t)getpid();
        P[i].client = ws_port_client_logic(clients[i]);
    }
}

mach_port_t programs_control(void)
{
    return role.control;
}

void programs_start(void)
{
    programs_connect();
    pointer(DISPLAY_WIDTH - 1, DISPLAY_HEIGHT - 1);
}

void programs_stop(void)
{
    for (size_t i = 0; i < PROGRAMS; i++)
        ws_port_client_destroy(clients[i]);
    programs_forget();
}

void carry(void)
{
    bool more = true;
    while (more) {
        more = false;
        for (size_t i = 0; i < PROGRAMS; i++) {
            if (held.is && held.program == i) {
                if (P[1 - i].restores == held.restores)
                    continue;
                held.is = false;
            }
            enum ws_client_state before = ws_client_state(P[i].client);
            more = ws_port_client_turn(clients[i]) || more;
            if (before != WS_CLIENT_READY && ws_client_state(P[i].client) == WS_CLIENT_READY)
                P[i].restores++;
            program_read(&P[i]);
        }
    }
}

void refresh(void)
{
    for (int i = 0; i < 4; i++) {
        usleep(4000);
        carry();
    }
}

void pointer(double x, double y)
{
    control_send(role.control,
                 (struct control){.kind = CONTROL_POINTER, .x = (int32_t)x, .y = (int32_t)y});
}

void button(uint16_t number, bool down)
{
    control_send(role.control,
                 (struct control){.kind = CONTROL_BUTTON, .button = number, .down = down});
}

struct ws_port_memory *(*memory_other)(uint32_t width, uint32_t height, uint32_t **pixels);

void *memory_new(uint32_t width, uint32_t height, uint32_t **pixels)
{
    static bool other;
    struct ws_port_memory *memory;
    other = !other && memory_other != NULL;
    if (other) {
        memory = memory_other(width, height, pixels);
    }
    else {
        memory = ws_port_memory_create((size_t)width * height * sizeof **pixels);
        if (memory != NULL)
            *pixels = ws_port_memory_address(memory);
    }
    if (memory == NULL)
        abort();
    return memory;
}

void memory_free(void *memory)
{
    (void)memory; // the client half let it go, with the surface
}

void trouble_over(void)
{
    mach_port_t launchd = MACH_PORT_NULL;
    CHECK(task_get_bootstrap_port(mach_task_self(), &launchd) == KERN_SUCCESS);
    struct {
        mach_msg_header_t header;
        mach_msg_max_trailer_t trailer;
    } m = {.header = {.msgh_bits =
                          MACH_MSGH_BITS(MACH_MSG_TYPE_MOVE_SEND, MACH_MSG_TYPE_MAKE_SEND_ONCE),
                      .msgh_size = sizeof m.header,
                      .msgh_remote_port = launchd,
                      .msgh_local_port = mig_get_reply_port(),
                      .msgh_id = TROUBLE_OVER_ID}};
    CHECK(mach_msg(&m.header, MACH_SEND_MSG | MACH_RCV_MSG, sizeof m.header, sizeof m,
                   m.header.msgh_local_port, 0, MACH_PORT_NULL) == MACH_MSG_SUCCESS);
    UNTIL(all_ready());
    // What a program believes can be of the server before. The cursor and the activity follow the
    // windows in messages of their own, and an answer comes after all that was sent before it.
    for (size_t i = 0; i < PROGRAMS; i++) {
        uint32_t serial = 0;
        struct ws_message answer = {0};
        CHECK(ws_client_request(P[i].client, WS_MSG_LIST_WINDOWS, 0, &serial) == WS_OK);
        UNTIL(ws_client_take_reply(P[i].client, serial, &answer));
        CHECK(answer.type == WS_MSG_REPLY && answer.u.reply.status == WS_OK);
    }
    UNTIL(all_ready() && all_ended() && P[0].active && !P[1].active);
}

bool server_idle(void)
{
    return state_ask(role.control, &last, 1000) && last.idle;
}

uint64_t server_picture(void)
{
    return state_ask(role.control, &last, 5000) ? last.picture : 0;
}

void server_check(const struct ws_cursor cursors[PROGRAMS])
{
    (void)cursors; // the picture has the one that is seen
    CHECK(state_ask(role.control, &last, 5000));
    CHECK(last.connections == PROGRAMS && last.programs == 1);
}

int programs_main(void)
{
    role = role_take(false);
    names_count();
    const uint32_t before = names_count();
    uint64_t picture = script_play();
    CHECK(picture == SCRIPT_PICTURE);
    if (picture != SCRIPT_PICTURE)
        printf("windowserver: the picture is %016llx\n", (unsigned long long)picture);
    CHECK(names_count() == before);
    fflush(stdout);
    return failures != 0;
}

// ---- times ----

#define SAMPLES 400

static int by_size(const void *a, const void *b)
{
    const uint64_t x = *(const uint64_t *)a;
    const uint64_t y = *(const uint64_t *)b;
    return (x > y) - (x < y);
}

static void times_tell(const char *what, uint64_t *times, size_t count)
{
    qsort(times, count, sizeof *times, by_size);
    printf("windowserver: %-42s median %7.1f us, 99%% %7.1f us, worst %8.1f us\n", what,
           (double)times[count / 2] / 1000, (double)times[count * 99 / 100] / 1000,
           (double)times[count - 1] / 1000);
}

// Turns program 0 until it has a notice of a type, sleeping while there is none.
static bool notice_wait(uint16_t type, struct ws_message *out)
{
    const uint64_t end = ws_port_now() + UINT64_C(5000000000);
    while (ws_port_now() < end) {
        while (ws_client_next_notice(P[0].client, out)) {
            if (out->type == type)
                return true;
        }
        if (!ws_port_client_turn(clients[0]))
            message_wait(ws_port_client_port(clients[0]), 100);
    }
    return false;
}

int latency_main(void)
{
    static uint64_t times[SAMPLES];
    struct program *p = &P[0];
    struct ws_message message;
    role = role_take(false);
    programs_start();
    p->windows[0] = program_window(p);
    struct program_surface *pair[2] = {program_surface(p, 40, 30), program_surface(p, 40, 30)};
    program_change(p, op_bounds(p->windows[0], 0, 0, 40, 30));
    program_change(p, op_order(p->windows[0], WS_PLACE_ABOVE, 0));
    program_draw(p, p->windows[0], pair, 0xFF808080u, 0);
    UNTIL(all_ended());
    pointer(10, 10);
    refresh();

    for (size_t i = 0; i < SAMPLES; i++) {
        uint32_t serial;
        uint64_t start = ws_port_now();
        CHECK(ws_client_request(p->client, WS_MSG_QUERY_WINDOW, p->windows[0], &serial) == WS_OK);
        while (!ws_client_take_reply(p->client, serial, &message)) {
            if (!ws_port_client_turn(clients[0]))
                message_wait(ws_port_client_port(clients[0]), 1000);
        }
        times[i] = ws_port_now() - start;
    }
    times_tell("a request until its reply", times, SAMPLES);

    for (size_t i = 0; i < SAMPLES; i++) {
        uint64_t start = ws_port_now();
        CHECK(control_send(
            role.control,
            (struct control){.kind = CONTROL_BUTTON, .down = i % 2 == 0, .time_ns = start}));
        do
            CHECK(notice_wait(WS_MSG_EVENT, &message));
        while (message.type == WS_MSG_EVENT && message.u.event.type != WS_EVENT_MOUSE_DOWN &&
               message.u.event.type != WS_EVENT_MOUSE_UP && failures == 0);
        times[i] = ws_port_now() - start;
    }
    times_tell("input until the program has it", times, SAMPLES);

    for (size_t i = 0; i < 60; i++) {
        program_draw(p, p->windows[0], pair, 0xFF808080u, (uint32_t)i + 1);
        uint64_t start = ws_port_now();
        CHECK(notice_wait(WS_MSG_PRESENTED, &message));
        times[i] = ws_port_now() - start;
        p->commit_count = 0;
    }
    times_tell("a commit until PRESENTED, at 60 Hz", times, 60);

    // The end of a connection until a new one is READY, with the same server.
    for (size_t i = 0; i < 60; i++) {
        uint64_t start = ws_port_now();
        struct ws_port_client *client = client_new();
        while (ws_client_state(ws_port_client_logic(client)) != WS_CLIENT_READY) {
            if (!ws_port_client_turn(client))
                message_wait(ws_port_client_port(client), 100);
        }
        times[i] = ws_port_now() - start;
        ws_port_client_destroy(client);
    }
    times_tell("a new connection until it is READY", times, 60);
    programs_stop();
    fflush(stdout);
    return failures != 0;
}
