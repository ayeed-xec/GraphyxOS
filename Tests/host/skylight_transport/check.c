// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// WS-20 against a model of the kernel (kernel.h): programs and a server, each a task, with the real
// halves of SkyLight. Every test ends with the count of rights and memory that are left.

#include <mach/mk_timer.h>
#include <mach/notify.h>
#include <mach_debug/ipc_info.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "kernel.h"
#include "testing.h"
#include "ws_port_client.h"
#include "ws_port_server.h"

#define WIDTH 64
#define HEIGHT 48
#define REFRESH UINT64_C(16666666)
#define PROGRAMS 4

// ---- the server's task ----

static struct {
    int task;
    struct ws_port_server *server; // NULL: dead
    mach_port_t service;
    uint32_t epoch;
    uint32_t pixels[WIDTH * HEIGHT];
    size_t frames;
    uint64_t named; // the last frame's
    uint64_t shown; // the last that was reported
    uint64_t mapped_max;
    size_t names_before; // of its task, with nobody connected
    void (*during)(void);
} S;

static uint32_t next_pid;

static int process_new(uint32_t user)
{
    next_pid++;
    return task_new(next_pid, next_pid + 1000, user);
}

// What a dead process had in its memory: nobody frees it, and it is no leak.
static void *graves[8192];
static size_t grave_count;

static void bury(void *memory)
{
    if (grave_count == sizeof graves / sizeof graves[0])
        abort();
    graves[grave_count++] = memory;
}

static bool begin_frame(void *context, uint32_t display, struct ws_image *out, uint32_t *age)
{
    CHECK(context == &S && display == 1);
    *out = (struct ws_image){S.pixels, WIDTH, HEIGHT, WIDTH * 4};
    *age = S.frames > 0;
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
    if (S.during != NULL)
        S.during();
}

static void seal(void *context, const uint8_t *bytes, size_t length,
                 uint8_t out[WS_WIRE_TOKEN_SIZE])
{
    CHECK(context == &S);
    uint64_t sum = UINT64_C(14695981039346656037);
    for (size_t i = 0; i < length; i++)
        sum = (sum ^ bytes[i]) * UINT64_C(1099511628211);
    for (size_t i = 0; i < WS_WIRE_TOKEN_SIZE; i++)
        out[i] = (uint8_t)(sum >> (i % 8 * 8));
}

static uint32_t kept_out; // a user

static bool admits(uint32_t user)
{
    return user != kept_out;
}

static struct ws_port_server *server_make(void)
{
    struct ws_port_server_config config = {
        .server = {.epoch = S.epoch, .background = 0xFF204060u, .seal = seal},
        .service = S.service,
        .mapped_max = S.mapped_max,
        .admits = admits,
    };
    struct ws_port_server_host host = {&S, begin_frame, end_frame};
    return ws_port_server_create(&config, &host);
}

static void displays_set(void)
{
    struct ws_display display = {
        .id = 1, .bounds = {0, 0, WIDTH, HEIGHT}, .scale = 1, .refresh_mhz = 60000};
    while (ws_server_set_displays(ws_port_server_logic(S.server), &display, 1, time_now()) != WS_OK)
        CHECK(alloc_failed);
}

static void pointer(double x, double y)
{
    task_run(S.task);
    struct ws_input input = {.type = WS_INPUT_POINTER, .time_ns = time_now(), .x = x, .y = y};
    CHECK(ws_server_input(ws_port_server_logic(S.server), &input) == WS_OK);
}

static void server_start(void)
{
    S.task = process_new(88);
    S.epoch++;
    S.frames = 0;
    S.named = 0;
    S.shown = 0;
    task_run(S.task);
    CHECK(mach_port_construct(mach_task_self(),
                              &(mach_port_options_t){.flags = MPO_QLIMIT, .mpl = {64}}, 0,
                              &S.service) == KERN_SUCCESS);
    S.server = server_make();
    CHECK(S.server != NULL);
    displays_set();
    pointer(WIDTH - 1, HEIGHT - 1); // its picture is out of the way there
    S.names_before = task_names(S.task);
}

static void server_kill(void)
{
    task_end(S.task);
    bury(S.server);
    S.server = NULL;
}

static void refresh_say(void)
{
    if (ws_server_wants_vsync(ws_port_server_logic(S.server), 1)) {
        uint64_t shown = S.named != S.shown ? S.named : 0;
        S.shown = S.named;
        ws_server_vsync(ws_port_server_logic(S.server), 1, time_now(), shown);
    }
}

// ---- programs ----

struct program {
    int task;
    uint32_t pid;
    struct ws_port_client *client; // NULL: none, or dead
    size_t presented;
    size_t refused;
    size_t ups;
};
static struct program P[PROGRAMS];

static mach_port_t find_service(void *context)
{
    const struct program *p = context;
    return S.server == NULL ? MACH_PORT_NULL : right_give(S.task, S.service, p->task);
}

static struct ws_client *logic(struct program *p)
{
    task_run(p->task);
    return ws_port_client_logic(p->client);
}

static struct program *program_start(size_t at)
{
    struct program *p = &P[at];
    *p = (struct program){.pid = ++next_pid};
    p->task = task_new(p->pid, p->pid + 1000, 501);
    task_run(p->task);
    p->client = ws_port_client_create(&(struct ws_port_client_config){p, find_service});
    CHECK(p->client != NULL);
    return p;
}

static void program_kill(struct program *p)
{
    task_end(p->task);
    bury(p->client);
    p->client = NULL;
}

static void notices_read(struct program *p)
{
    struct ws_message message;
    while (ws_client_next_notice(logic(p), &message)) {
        p->presented += message.type == WS_MSG_PRESENTED;
        p->refused += message.type == WS_MSG_REPLY;
        p->ups += message.type == WS_MSG_EVENT && message.u.event.type == WS_EVENT_MOUSE_UP;
    }
}

static bool run_loop; // programs have one, which receives for them
static size_t taken, not_taken;

// What a run loop received, in memory that is another message's the next time. NULL: nothing.
static mach_msg_header_t *loop_receive(const struct ws_port_client *client)
{
    static union {
        mach_msg_header_t header;
        uint8_t bytes[sizeof(union ws_port_buffer) + 4096];
    } in;
    memset(&in, 0x5A, sizeof in);
    mach_msg_return_t result =
        mach_msg(&in.header, WS_PORT_RECEIVE_OPTIONS | MACH_RCV_LARGE | MACH_RCV_TIMEOUT, 0,
                 sizeof in, ws_port_client_port(client), 0, MACH_PORT_NULL);
    CHECK((result & ~MACH_MSG_MASK) == MACH_MSG_SUCCESS || result == MACH_RCV_TIMED_OUT ||
          kernel_failed);
    return result == MACH_RCV_TIMED_OUT ? NULL : &in.header;
}

// What CFRunLoop does for a source and a timer, as ws_port_client.h says to use them.
static bool client_turn(struct ws_port_client *client)
{
    if (!run_loop)
        return ws_port_client_turn(client);
    const uint64_t wake = ws_port_client_wake_time(client);
    if (wake != 0 && wake <= time_now() && ws_port_client_turn(client))
        return true;
    mach_msg_header_t *message = loop_receive(client);
    if (message == NULL)
        return false;
    if (ws_port_client_take(client, message))
        taken++;
    else
        not_taken++;
    return true;
}

static bool program_turn(struct program *p)
{
    if (p->client == NULL)
        return false;
    task_run(p->task);
    bool more = client_turn(p->client);
    notices_read(p);
    return more;
}

static bool server_turn(void)
{
    if (S.server == NULL)
        return false;
    task_run(S.task);
    return ws_port_server_turn(S.server, false);
}

static void quiet(void) // until nobody has anything to do now
{
    bool more = true;
    for (int turns = 0; more && turns < 100000; turns++) {
        more = server_turn();
        for (size_t i = 0; i < PROGRAMS; i++)
            more = program_turn(&P[i]) || more;
    }
    CHECK(!more);
}

// Refreshes, and whatever is due before each of them at its time.
static void frames(int count)
{
    for (int i = 0; i < count; i++) {
        const uint64_t refresh = time_now() - time_now() % REFRESH + REFRESH;
        quiet();
        for (;;) {
            uint64_t wake = 0;
            if (S.server != NULL)
                wake = ws_server_wake_time(ws_port_server_logic(S.server));
            if (wake == 0 || wake >= refresh)
                break;
            time_pass(wake > time_now() ? wake - time_now() : 0);
            quiet();
        }
        time_pass(refresh > time_now() ? refresh - time_now() : 0);
        if (S.server != NULL) {
            task_run(S.task);
            refresh_say();
        }
    }
    quiet();
}

static bool ready(struct program *p)
{
    return ws_client_state(logic(p)) == WS_CLIENT_READY;
}

static void until_ready(struct program *p)
{
    for (int i = 0; i < 1000 && !ready(p); i++)
        frames(1);
    CHECK(ready(p));
}

static ws_window_id window_new(struct program *p)
{
    uint32_t serial = 0;
    struct ws_message answer = {0};
    CHECK(ws_client_request(logic(p), WS_MSG_CREATE_WINDOW, 0, &serial) == WS_OK);
    quiet();
    CHECK(ws_client_take_reply(logic(p), serial, &answer) && answer.u.reply.status == WS_OK);
    return answer.u.reply.value;
}

static uint32_t surface_new(struct program *p, uint32_t width, uint32_t height, uint32_t pixel)
{
    uint32_t number = 0;
    task_run(p->task);
    struct ws_port_memory *memory = ws_port_memory_create((size_t)width * height * 4);
    CHECK(memory != NULL);
    if (memory == NULL)
        return 0;
    uint32_t *pixels = ws_port_memory_address(memory);
    for (size_t i = 0; i < (size_t)width * height; i++)
        pixels[i] = pixel;
    CHECK(ws_client_add_surface(logic(p), memory, width, height, width * 4, &number) == WS_OK);
    return number;
}

static void window_show(struct program *p, ws_window_id window, uint32_t surface, int32_t x,
                        int32_t y, int32_t width, int32_t height)
{
    struct ws_op ops[3] = {{.kind = WS_OP_SET_BOUNDS, .window = window},
                           {.kind = WS_OP_SET_SURFACE, .window = window},
                           {.kind = WS_OP_ORDER, .window = window}};
    ops[0].u.bounds = (struct ws_rect){x, y, width, height};
    ops[1].u.contents.surface = surface;
    ops[1].u.contents.width = (uint32_t)width;
    ops[1].u.contents.height = (uint32_t)height;
    ops[1].u.contents.damage = (struct ws_rect){0, 0, width, height};
    ops[2].u.order.place = WS_PLACE_ABOVE;
    for (size_t i = 0; i < 3; i++)
        CHECK(ws_client_change(logic(p), &ops[i]) == WS_OK);
    uint32_t serial;
    CHECK(ws_client_commit(logic(p), &serial) == WS_OK);
}

static void button(bool down)
{
    task_run(S.task);
    struct ws_input input = {.type = WS_INPUT_BUTTON, .time_ns = time_now(), .down = down};
    CHECK(ws_server_input(ws_port_server_logic(S.server), &input) == WS_OK);
}

static struct ws_port_server_counts counts(void)
{
    return ws_port_server_count(S.server);
}

// ---- the world ----

static void world_start(void)
{
    kernel_start();
    memset(P, 0, sizeof P);
    memset(&S, 0, sizeof S);
    next_pid = 100;
    server_start();
}

static void program_stop(struct program *p)
{
    if (p->client == NULL)
        return;
    task_run(p->task);
    ws_port_client_destroy(p->client);
    p->client = NULL;
    CHECK(task_names(p->task) == 0);
    CHECK(task_mappings(p->task) == 0);
}

static void world_stop(void)
{
    for (size_t i = 0; i < PROGRAMS; i++)
        program_stop(&P[i]);
    quiet();
    if (S.server != NULL) {
        CHECK(counts().connections == 0 && counts().programs == 0 && counts().mapped == 0);
        CHECK(task_names(S.task) == S.names_before);
        CHECK(task_mappings(S.task) == 0);
        task_run(S.task);
        ws_port_server_destroy(S.server);
        CHECK(task_names(S.task) == 1); // the service is the caller's
    }
    kernel_stop();
}

// ---- the tests ----

static void t_window(void)
{
    world_start();
    struct program *a = program_start(0);
    CHECK(ws_port_client_status(a->client) == WS_ERR_OFFLINE);
    until_ready(a);
    CHECK(ws_port_client_status(a->client) == WS_OK);
    ws_window_id window = window_new(a);
    uint32_t surface = surface_new(a, 20, 10, 0xFF00FF00u);
    window_show(a, window, surface, 5, 6, 20, 10);
    frames(3);
    CHECK(a->presented == 1 && a->refused == 0);
    CHECK(S.pixels[6 * WIDTH + 5] == 0xFF00FF00u && S.pixels[15 * WIDTH + 24] == 0xFF00FF00u);
    CHECK(S.pixels[16 * WIDTH + 5] == 0xFF204060u && S.pixels[0] == 0xFF204060u);
    CHECK(counts().surfaces == 1 && counts().mapped == 4096);
    CHECK(ws_client_window(logic(a), window)->client != 0);
    // The pid is the kernel's.
    uint32_t serial;
    struct ws_message answer = {0};
    CHECK(ws_client_request(logic(a), WS_MSG_QUERY_WINDOW, window, &serial) == WS_OK);
    quiet();
    CHECK(ws_client_take_reply(logic(a), serial, &answer) && answer.u.info.pid == a->pid);
    program_stop(a);
    frames(2);
    CHECK(S.pixels[6 * WIDTH + 5] == 0xFF204060u);
    world_stop();
}

// Neither end waits for the other: what does not fit is kept, in order.
static void t_full(void)
{
    world_start();
    struct program *a = program_start(0);
    until_ready(a);
    // 200 requests before the server reads any.
    uint32_t serials[200];
    for (size_t i = 0; i < 200; i++)
        CHECK(ws_client_request(logic(a), WS_MSG_CREATE_WINDOW, 0, &serials[i]) == WS_OK);
    uint32_t surface = surface_new(a, 8, 8, 0xFF0000FFu);
    quiet();
    ws_window_id last = 0;
    for (size_t i = 0; i < 200; i++) {
        struct ws_message answer = {0};
        CHECK(ws_client_take_reply(logic(a), serials[i], &answer));
        CHECK(answer.u.reply.status == WS_OK && answer.u.reply.value > last);
        last = answer.u.reply.value;
    }
    CHECK(counts().surfaces == 1 && surface != 0);
    // The program does not read, and the server has more to say than fits. Another one goes on.
    struct program *b = program_start(1);
    until_ready(b);
    window_show(a, last, surface, 0, 0, 8, 8);
    frames(2);
    struct ws_port_client *stopped = a->client;
    a->client = NULL;
    pointer(4, 4);
    for (uint32_t i = 0; i < 2000; i++)
        button(i % 2 == 0);
    window_new(b);
    CHECK(port_messages(a->task, ws_port_client_port(stopped)) == 256);
    a->client = stopped;
    quiet();
    CHECK(a->ups == 1000);
    world_stop();
}

// One that sends without end has one message read for each of the others'.
static void t_turns(void)
{
    world_start();
    struct program *a = program_start(0);
    struct program *b = program_start(1);
    until_ready(a);
    until_ready(b);
    uint32_t serial = 0;
    uint32_t others = 0;
    for (size_t i = 0; i < 16; i++)
        CHECK(ws_client_request(logic(a), WS_MSG_CREATE_WINDOW, 0, &others) == WS_OK);
    CHECK(ws_client_request(logic(b), WS_MSG_CREATE_WINDOW, 0, &serial) == WS_OK);
    server_turn();
    server_turn();
    while (program_turn(b))
        ;
    struct ws_message answer = {0};
    CHECK(ws_client_take_reply(logic(b), serial, &answer) && answer.u.reply.status == WS_OK);
    world_stop();
}

static size_t inputs;
static mach_port_t device;

static void device_ready(void *context, mach_msg_header_t *message)
{
    CHECK(context == &inputs && message->msgh_id == 77);
    struct ws_input input = {.type = WS_INPUT_POINTER, .time_ns = time_now(), .x = 3, .y = 4};
    CHECK(ws_server_input(ws_port_server_logic(S.server), &input) == WS_OK);
    inputs++;
}

static void device_send(void)
{
    mach_msg_header_t message = {.msgh_bits = MACH_MSGH_BITS(MACH_MSG_TYPE_MAKE_SEND, 0),
                                 .msgh_size = sizeof message,
                                 .msgh_remote_port = device,
                                 .msgh_id = 77};
    CHECK(mach_msg(&message, MACH_SEND_MSG | MACH_SEND_TIMEOUT, sizeof message, 0, MACH_PORT_NULL,
                   0, MACH_PORT_NULL) == MACH_MSG_SUCCESS);
}

static size_t completions;

static void completion_ready(void *context, mach_msg_header_t *message)
{
    (void)context;
    (void)message;
    completions++;
}

// Input and due frames come before the next message of a client, and the timer ends a wait.
static void t_sources(void)
{
    world_start();
    task_run(S.task);
    mach_port_t display;
    CHECK(mach_port_allocate(mach_task_self(), MACH_PORT_RIGHT_RECEIVE, &device) == KERN_SUCCESS);
    CHECK(mach_port_allocate(mach_task_self(), MACH_PORT_RIGHT_RECEIVE, &display) == KERN_SUCCESS);
    inputs = 0;
    completions = 0;
    CHECK(ws_port_server_add_source(S.server, device, WS_PORT_SOURCE_INPUT, device_ready, &inputs));
    CHECK(ws_port_server_add_source(S.server, display, WS_PORT_SOURCE_DISPLAY, completion_ready,
                                    NULL));
    struct program *a = program_start(0);
    until_ready(a);
    ws_window_id window = window_new(a);
    uint32_t serial;
    for (size_t i = 0; i < 8; i++)
        CHECK(ws_client_request(logic(a), WS_MSG_CREATE_WINDOW, 0, &serial) == WS_OK);
    task_run(S.task);
    device_send();
    device_send();
    size_t before = port_messages(S.task, S.service);
    CHECK(before == 0);
    server_turn();
    CHECK(inputs == 2);
    // A frame that is due is made without a word from anybody: the wait ends at its time.
    quiet();
    window_show(a, window, surface_new(a, 9, 9, 0xFFFFFFFFu), 1, 1, 9, 9);
    task_run(S.task);
    size_t frames_before = S.frames;
    S.during = device_send;
    for (int i = 0; i < 6 && S.frames == frames_before; i++)
        CHECK(ws_port_server_turn(S.server, true));
    CHECK(S.frames == frames_before + 1);
    S.during = NULL;
    quiet();
    CHECK(inputs == 3 && completions == 0);
    // One that is taken away is not read any more, and the others are.
    task_run(S.task);
    inputs = 0;
    ws_port_server_remove_source(S.server, device);
    ws_port_server_remove_source(S.server, device); // is not there: nothing
    device_send();
    server_turn();
    CHECK(inputs == 0 && port_messages(S.task, device) == 1);
    CHECK(ws_port_server_add_source(S.server, device, WS_PORT_SOURCE_INPUT, device_ready, &inputs));
    server_turn();
    CHECK(inputs == 1 && port_messages(S.task, device) == 0);
    quiet();
    // One that is too long is dropped.
    uint8_t big[WS_PORT_SOURCE_BYTES_MAX + 64] = {0};
    mach_msg_header_t *header = (mach_msg_header_t *)big;
    *header = (mach_msg_header_t){.msgh_bits = MACH_MSGH_BITS(MACH_MSG_TYPE_MAKE_SEND, 0),
                                  .msgh_size = sizeof big,
                                  .msgh_remote_port = display};
    task_run(S.task);
    CHECK(mach_msg(header, MACH_SEND_MSG | MACH_SEND_TIMEOUT, sizeof big, 0, 0, 0, 0) == 0);
    quiet();
    CHECK(completions == 0 && port_messages(S.task, display) == 0);
    task_run(S.task);
    CHECK(mach_port_mod_refs(mach_task_self(), device, MACH_PORT_RIGHT_RECEIVE, -1) == 0);
    CHECK(mach_port_mod_refs(mach_task_self(), display, MACH_PORT_RIGHT_RECEIVE, -1) == 0);
    world_stop();
}

// ---- ends ----

static void picture_make(struct program *a, struct program *b)
{
    until_ready(a);
    until_ready(b);
    window_show(a, window_new(a), surface_new(a, 20, 20, 0xFFAA0000u), 2, 2, 20, 20);
    window_show(b, window_new(b), surface_new(b, 20, 20, 0xFF0000AAu), 30, 20, 20, 20);
    frames(3);
}

static bool picture_right(void)
{
    return S.pixels[5 * WIDTH + 5] == 0xFFAA0000u && S.pixels[25 * WIDTH + 35] == 0xFF0000AAu &&
           S.pixels[45 * WIDTH + 2] == 0xFF204060u;
}

static void t_server_dies(void)
{
    world_start();
    struct program *a = program_start(0);
    struct program *b = program_start(1);
    picture_make(a, b);
    CHECK(picture_right());
    for (int i = 0; i < 3; i++) {
        uint32_t serial;
        CHECK(ws_client_request(logic(a), WS_MSG_CREATE_WINDOW, 0, &serial) == WS_OK);
        server_kill();
        quiet();
        // The program is told, and does not wait.
        struct ws_message answer = {0};
        CHECK(ws_client_take_reply(logic(a), serial, &answer));
        CHECK(answer.u.reply.status == WS_ERR_OFFLINE);
        CHECK(ws_port_client_status(a->client) == WS_ERR_OFFLINE);
        CHECK(ws_port_client_wake_time(a->client) != 0);
        frames(i * 40); // some time without one
        memset(S.pixels, 0, sizeof S.pixels);
        server_start();
        until_ready(a);
        until_ready(b);
        frames(3);
        CHECK(picture_right());
        CHECK(counts().surfaces == 2);
    }
    world_stop();
}

static void t_client_dies(void)
{
    world_start();
    struct program *a = program_start(0);
    struct program *b = program_start(1);
    picture_make(a, b);
    // With messages under way, which are still read.
    uint32_t serial;
    for (size_t i = 0; i < 10; i++)
        CHECK(ws_client_request(logic(a), WS_MSG_CREATE_WINDOW, 0, &serial) == WS_OK);
    program_kill(a);
    frames(3);
    CHECK(S.pixels[5 * WIDTH + 5] == 0xFF204060u && S.pixels[25 * WIDTH + 35] == 0xFF0000AAu);
    CHECK(counts().connections == 1 && counts().surfaces == 1);
    // And one that dies before it was accepted.
    struct program *c = program_start(2);
    program_turn(c);
    CHECK(port_messages(S.task, S.service) == 1);
    program_kill(c);
    quiet();
    CHECK(counts().connections == 1);
    world_stop();
}

// ---- hostile programs ----

// A program that speaks Mach by itself.
static struct {
    int task;
    mach_port_t port; // its own
    mach_port_t service;
    mach_port_t connection; // once accepted
} H;

static void hostile_start(void)
{
    H.task = process_new(501);
    task_run(H.task);
    CHECK(mach_port_allocate(mach_task_self(), MACH_PORT_RIGHT_RECEIVE, &H.port) == 0);
    H.service = right_give(S.task, S.service, H.task);
    H.connection = MACH_PORT_NULL;
}

static struct ws_port_connect connect_message(mach_port_t name, uint32_t how)
{
    return (struct ws_port_connect){
        .header = {.msgh_bits = MACH_MSGH_BITS(MACH_MSG_TYPE_COPY_SEND, 0) | MACH_MSGH_BITS_COMPLEX,
                   .msgh_size = sizeof(struct ws_port_connect),
                   .msgh_remote_port = H.service,
                   .msgh_id = WS_PORT_CONNECT_ID},
        .body = {1},
        .client = {.name = name, .disposition = how & 0xff, .type = MACH_MSG_PORT_DESCRIPTOR},
        .version = WS_PORT_VERSION};
}

static mach_msg_return_t hostile_send(void *message)
{
    mach_msg_header_t *header = message;
    task_run(H.task);
    return mach_msg(header, MACH_SEND_MSG | MACH_SEND_TIMEOUT, header->msgh_size, 0, 0, 0, 0);
}

// What came to the hostile program's port, or a message with id 0.
static union ws_port_buffer got;
static int32_t hostile_receive(void)
{
    task_run(H.task);
    if (mach_msg(&got.header, WS_PORT_RECEIVE_OPTIONS | MACH_RCV_TIMEOUT, 0, sizeof got, H.port, 0,
                 0) != MACH_MSG_SUCCESS)
        return 0;
    return got.header.msgh_id;
}

static void hostile_connect(void)
{
    struct ws_port_connect message = connect_message(H.port, MACH_MSG_TYPE_MAKE_SEND);
    CHECK(hostile_send(&message) == 0);
    quiet();
    CHECK(hostile_receive() == WS_PORT_ACCEPT_ID);
    CHECK(((struct ws_port_accept *)&got)->status == WS_OK);
    H.connection = ws_port_take_right(&got.header);
    CHECK(H.connection != MACH_PORT_NULL);
}

// A service that is no window server.
static mach_port_t find_impostor(void *context)
{
    const struct program *p = context;
    return right_give(H.task, H.port, p->task);
}

static void hostile_stop(void)
{
    CHECK(!task_was_killed(S.task));
    task_end(H.task);
    quiet();
    CHECK(counts().connections == 0);
    CHECK(task_names(S.task) == S.names_before);
    CHECK(task_mappings(S.task) == 0);
}

static void t_hostile_connect(void)
{
    world_start();
    // Rights the server may never send to, nor keep.
    const uint32_t objects[] = {IPC_OTYPE_TASK_CONTROL, IPC_OTYPE_CLOCK, IPC_OTYPE_TIMER,
                                IPC_OTYPE_NAMED_ENTRY, IPC_OTYPE_IOKIT_IDENT};
    for (size_t i = 0; i < sizeof objects / sizeof objects[0]; i++) {
        hostile_start();
        struct ws_port_connect message =
            connect_message(object_new(objects[i]), MACH_MSG_TYPE_MOVE_SEND);
        CHECK(hostile_send(&message) == 0);
        quiet();
        CHECK(counts().connections == 0);
        hostile_stop();
    }
    // Its timer, its service, nothing, a dead one, a send-once right, a right to receive.
    for (int i = 0; i < 6; i++) {
        hostile_start();
        struct ws_port_connect message = connect_message(H.port, MACH_MSG_TYPE_MAKE_SEND);
        mach_port_t other;
        if (i == 0)
            message = connect_message(mk_timer_create(), MACH_MSG_TYPE_MAKE_SEND_ONCE);
        else if (i == 1)
            message = connect_message(H.service, MACH_MSG_TYPE_COPY_SEND);
        else if (i == 2)
            message = connect_message(MACH_PORT_NULL, MACH_MSG_TYPE_COPY_SEND);
        else if (i == 3)
            message = connect_message(MACH_PORT_DEAD, MACH_MSG_TYPE_COPY_SEND);
        else if (i == 4)
            message = connect_message(H.port, MACH_MSG_TYPE_MAKE_SEND_ONCE);
        else {
            CHECK(mach_port_allocate(mach_task_self(), MACH_PORT_RIGHT_RECEIVE, &other) == 0);
            message = connect_message(other, MACH_MSG_TYPE_MOVE_RECEIVE);
        }
        CHECK(hostile_send(&message) == 0);
        quiet();
        CHECK(counts().connections == 0);
        hostile_stop();
    }
    // One port for two connections.
    hostile_start();
    hostile_connect();
    struct ws_port_connect again = connect_message(H.port, MACH_MSG_TYPE_MAKE_SEND);
    CHECK(hostile_send(&again) == 0);
    quiet();
    CHECK(counts().connections == 1);
    // More connections than a program may have: it is told why.
    mach_port_t first = H.port;
    for (int i = 0; i < 8; i++) {
        task_run(H.task);
        CHECK(mach_port_allocate(mach_task_self(), MACH_PORT_RIGHT_RECEIVE, &H.port) == 0);
        if (i < 7) {
            hostile_connect();
            continue;
        }
        struct ws_port_connect message = connect_message(H.port, MACH_MSG_TYPE_MAKE_SEND);
        CHECK(hostile_send(&message) == 0);
        quiet();
        CHECK(hostile_receive() == WS_PORT_ACCEPT_ID);
        CHECK(((struct ws_port_accept *)&got)->status == WS_ERR_LIMIT);
        CHECK(ws_port_take_right(&got.header) == MACH_PORT_NULL);
    }
    CHECK(counts().connections == 8 && first != H.port);
    hostile_stop();
    // Another version of the transport.
    hostile_start();
    struct ws_port_connect other = connect_message(H.port, MACH_MSG_TYPE_MAKE_SEND);
    other.version = 9;
    CHECK(hostile_send(&other) == 0);
    quiet();
    CHECK(hostile_receive() == WS_PORT_ACCEPT_ID);
    CHECK(((struct ws_port_accept *)&got)->status == WS_ERR_VERSION);
    CHECK(((struct ws_port_accept *)&got)->version == WS_PORT_VERSION);
    hostile_stop();
    world_stop();
}

// Somebody else's port: it gets the ACCEPT and nothing more, whatever the program does.
static void t_hostile_victim(void)
{
    world_start();
    hostile_start();
    int victim = process_new(501);
    task_run(victim);
    mach_port_t theirs;
    CHECK(mach_port_allocate(mach_task_self(), MACH_PORT_RIGHT_RECEIVE, &theirs) == 0);
    task_run(H.task);
    struct ws_port_connect message =
        connect_message(right_give(victim, theirs, H.task), MACH_MSG_TYPE_MOVE_SEND);
    CHECK(hostile_send(&message) == 0);
    frames(3);
    CHECK(counts().connections == 1);
    CHECK(port_messages(victim, theirs) == 1);
    // It sends to the port it was given: that is not who said CONNECT.
    task_run(victim);
    CHECK(mach_msg(&got.header, WS_PORT_RECEIVE_OPTIONS | MACH_RCV_TIMEOUT, 0, sizeof got, theirs,
                   0, 0) == 0);
    mach_port_t connection = ws_port_take_right(&got.header);
    mach_msg_header_t hello = {.msgh_bits = MACH_MSGH_BITS(MACH_MSG_TYPE_MOVE_SEND, 0),
                               .msgh_size = sizeof hello,
                               .msgh_remote_port = connection,
                               .msgh_id = WS_PORT_MESSAGE_ID};
    CHECK(mach_msg(&hello, MACH_SEND_MSG | MACH_SEND_TIMEOUT, sizeof hello, 0, 0, 0, 0) == 0);
    quiet();
    CHECK(counts().connections == 0);
    CHECK(port_messages(victim, theirs) == 0);
    task_end(victim);
    hostile_stop();
    world_stop();
}

static size_t hello_bytes(uint8_t bytes[128])
{
    struct ws_message hello = {.type = WS_MSG_HELLO, .serial = 1};
    hello.u.hello.version_min = WS_WIRE_VERSION;
    hello.u.hello.version_max = WS_WIRE_VERSION;
    return ws_wire_encode(&hello, bytes, 128);
}

enum { HOSTILE_MESSAGES = 14 };

static void t_hostile_messages(void)
{
    static union ws_port_buffer m;
    static uint8_t huge[sizeof(union ws_port_buffer) + 4096];
    world_start();
    for (int i = 0; i < HOSTILE_MESSAGES; i++) {
        hostile_start();
        hostile_connect();
        uint8_t bytes[128];
        size_t length = hello_bytes(bytes);
        ws_port_write(&m, H.connection, bytes, length, MACH_PORT_NULL);
        struct ws_port_surface *right = (struct ws_port_surface *)&m;
        bool stays = false;
        switch (i) {
        case 0: // a good one
            stays = true;
            break;
        case 1: // that wants an answer
            m.header.msgh_bits |= MACH_MSGH_BITS(0, MACH_MSG_TYPE_MAKE_SEND_ONCE);
            m.header.msgh_local_port = H.port;
            break;
        case 2:
            m.header.msgh_id = MACH_NOTIFY_NO_SENDERS;
            break;
        case 3: // a dead name that is none
            m.header.msgh_id = MACH_NOTIFY_DEAD_NAME;
            break;
        case 4:
            m.header.msgh_id = WS_PORT_CONNECT_ID;
            break;
        case 5:
            m.header.msgh_size -= 4;
            break;
        case 6: // a right that nobody asked for: the message is good, the right goes
            ws_port_write(&m, H.connection, bytes, length, object_new(IPC_OTYPE_CLOCK));
            stays = true;
            break;
        case 7: // a right to receive
            ws_port_write(&m, H.connection, bytes, length, H.service);
            CHECK(mach_port_allocate(mach_task_self(), MACH_PORT_RIGHT_RECEIVE,
                                     &right->memory.name) == 0);
            right->memory.disposition = MACH_MSG_TYPE_MOVE_RECEIVE;
            break;
        case 8: { // memory in place of a right, and more of it
            struct {
                mach_msg_header_t header;
                mach_msg_body_t body;
                mach_msg_ool_descriptor_t memory[3];
            } *memory = (void *)&m;
            memory->header.msgh_bits |= MACH_MSGH_BITS_COMPLEX;
            memory->header.msgh_size = sizeof *memory;
            memory->body.msgh_descriptor_count = 3;
            for (int k = 0; k < 3; k++)
                memory->memory[k] = (mach_msg_ool_descriptor_t){
                    .type = MACH_MSG_OOL_DESCRIPTOR, .size = 9000, .address = huge};
            break;
        }
        case 9: { // a hundred rights
            struct {
                mach_msg_header_t header;
                mach_msg_body_t body;
                mach_msg_port_descriptor_t rights[100];
            } *rights = (void *)&m;
            rights->header.msgh_bits |= MACH_MSGH_BITS_COMPLEX;
            rights->header.msgh_size = sizeof *rights;
            rights->body.msgh_descriptor_count = 100;
            for (int k = 0; k < 100; k++)
                rights->rights[k] = (mach_msg_port_descriptor_t){
                    .name = H.port,
                    .disposition =
                        k % 2 == 0 ? MACH_MSG_TYPE_MAKE_SEND : MACH_MSG_TYPE_MAKE_SEND_ONCE,
                    .type = MACH_MSG_PORT_DESCRIPTOR};
            break;
        }
        case 10: // longer than any
            memcpy(huge, &m.header, sizeof m.header);
            ((mach_msg_header_t *)huge)->msgh_size = sizeof huge;
            CHECK(hostile_send(huge) == 0);
            m.header.msgh_size = 0;
            break;
        case 11: // complex, with nothing in it
            m.header.msgh_bits |= MACH_MSGH_BITS_COMPLEX;
            memset(&right->body, 0, sizeof right->body);
            break;
        case 12: // two rights
            ws_port_write(&m, H.connection, bytes, length, object_new(IPC_OTYPE_CLOCK));
            right->body.msgh_descriptor_count = 2;
            *(&right->memory + 1) =
                (mach_msg_port_descriptor_t){.name = H.port,
                                             .disposition = MACH_MSG_TYPE_MAKE_SEND,
                                             .type = MACH_MSG_PORT_DESCRIPTOR};
            break;
        default: // nothing at all
            m.header.msgh_size = sizeof m.header;
            break;
        }
        if (m.header.msgh_size != 0)
            CHECK(hostile_send(&m) == 0);
        quiet();
        CHECK(counts().connections == (stays ? 1 : 0));
        int32_t answer = hostile_receive();
        CHECK(stays ? answer == WS_PORT_MESSAGE_ID
                    : answer == MACH_NOTIFY_SEND_ONCE || answer == 0);
        hostile_stop();
    }
    // To the service: nothing but a CONNECT does anything, and one that is too long is no harm.
    hostile_start();
    ws_port_write(&m, H.service, "12345678", 8, object_new(IPC_OTYPE_CLOCK));
    CHECK(hostile_send(&m) == 0);
    mach_msg_header_t *header = (mach_msg_header_t *)huge;
    *header = (mach_msg_header_t){.msgh_bits = MACH_MSGH_BITS(MACH_MSG_TYPE_COPY_SEND, 0),
                                  .msgh_size = sizeof huge,
                                  .msgh_remote_port = H.service};
    CHECK(hostile_send(huge) == 0);
    quiet();
    CHECK(port_messages(S.task, S.service) == 0);
    hostile_connect();
    hostile_stop();
    world_stop();
}

// A program whose every connection takes the place of its last one, and that lets go of none: they
// count against no limit any more, so the server may not keep them.
static void t_hostile_former(void)
{
    static union ws_port_buffer m;
    struct ws_message hello = {.type = WS_MSG_HELLO, .serial = 1};
    hello.u.hello.version_min = WS_WIRE_VERSION;
    hello.u.hello.version_max = WS_WIRE_VERSION;
    world_start();
    hostile_start();
    for (int i = 0; i < 50; i++) {
        uint8_t bytes[128];
        struct ws_message welcome;
        task_run(H.task);
        CHECK(mach_port_allocate(mach_task_self(), MACH_PORT_RIGHT_RECEIVE, &H.port) == 0);
        hostile_connect();
        size_t length = ws_wire_encode(&hello, bytes, sizeof bytes);
        ws_port_write(&m, H.connection, bytes, length, MACH_PORT_NULL);
        CHECK(hostile_send(&m) == 0);
        quiet();
        CHECK(hostile_receive() == WS_PORT_MESSAGE_ID);
        const struct ws_port_content content = ws_port_read(&got.header);
        CHECK(ws_wire_decode(content.bytes, content.length, &welcome) == WS_OK);
        CHECK(welcome.type == WS_MSG_WELCOME);
        hello.u.hello.former_epoch = welcome.u.welcome.epoch;
        hello.u.hello.former_client = welcome.u.welcome.client;
        memcpy(hello.u.hello.former_token, welcome.u.welcome.token, WS_WIRE_TOKEN_SIZE);
        CHECK(counts().connections == 1);
    }
    hostile_stop();
    world_stop();
}

// ---- memory ----

static enum ws_status surface_try(struct program *p, mach_port_t right, uint32_t height,
                                  uint32_t row_bytes)
{
    uint32_t number;
    task_run(p->task);
    struct ws_port_memory *memory = ws_port_memory_create_with_right(right);
    CHECK(ws_client_add_surface(logic(p), memory, 4, height, row_bytes, &number) == WS_OK);
    size_t refused = p->refused;
    quiet();
    if (p->refused != refused)
        return WS_ERR_INVALID;
    CHECK(ws_client_remove_surface(logic(p), number) == WS_OK);
    quiet();
    return WS_OK;
}

static void t_memory(void)
{
    kernel_start();
    memset(P, 0, sizeof P);
    memset(&S, 0, sizeof S);
    S.mapped_max = UINT64_C(20) * 4096;
    next_pid = 100;
    server_start();
    struct program *a = program_start(0);
    until_ready(a);
    CHECK(surface_try(a, memory_new(4096, false, false), 256, 16) == WS_OK);
    CHECK(surface_try(a, memory_new(4096, false, false), 257, 16) != WS_OK); // too small
    CHECK(surface_try(a, memory_new(4096, true, false), 16, 16) != WS_OK);
    CHECK(surface_try(a, memory_new(4096, false, true), 16, 16) != WS_OK);
    CHECK(surface_try(a, object_new(IPC_OTYPE_CLOCK), 16, 16) != WS_OK);
    CHECK(surface_try(a, memory_new_in_pieces(8192), 16, 16) != WS_OK);
    CHECK(counts().mapped == 0 && task_mappings(S.task) == 0);
    // The limit is the program's, in whole pages, and given back.
    uint32_t surfaces[21];
    for (size_t i = 0; i < 21; i++) {
        surfaces[i] = surface_new(a, 4, 4, 0);
        quiet();
        CHECK(a->refused == (i == 20 ? 6 : 5));
    }
    CHECK(counts().mapped == S.mapped_max);
    struct program *b = program_start(1);
    until_ready(b);
    surface_new(b, 4, 4, 0);
    quiet();
    CHECK(b->refused == 0 && counts().programs == 2);
    CHECK(ws_client_remove_surface(logic(a), surfaces[3]) == WS_OK);
    quiet();
    surface_new(a, 4, 4, 0);
    quiet();
    CHECK(a->refused == 6);
    // The program's own memory: held as often as it says.
    task_run(a->task);
    struct ws_port_memory *memory = ws_port_memory_create(1);
    ws_port_memory_retain(memory);
    ws_port_memory_release(memory);
    memset(ws_port_memory_address(memory), 1, 4096);
    ws_port_memory_release(memory);
    ws_port_memory_release(NULL);
    CHECK(ws_port_memory_create(0) == NULL);
    CHECK(ws_port_memory_create(SIZE_MAX) == NULL);
    world_stop();
}

static bool pixel_is(int32_t x, int32_t y, uint32_t pixel)
{
    return S.pixels[(size_t)y * WIDTH + (size_t)x] == pixel;
}

static struct IOSurfaceInfo iosurface_info(uint32_t width, uint32_t height, uint32_t row_bytes)
{
    return (struct IOSurfaceInfo){
        .whole = {.width = width, .height = height, .bytesPerElement = 4, .bytesPerRow = row_bytes},
        .allocSize = (uint64_t)height * row_bytes,
        .pixelFormat = 0x42475241};
}

static uint32_t iosurface_give(struct program *p, mach_port_t right, uint32_t row_bytes)
{
    uint32_t number = 0;
    task_run(p->task);
    struct ws_port_memory *memory = ws_port_memory_create_with_right(right);
    CHECK(ws_client_add_surface(logic(p), memory, 8, 8, row_bytes, &number) == WS_OK);
    return number;
}

static void t_iosurface(void)
{
    const uint32_t green = 0xFF00FF00u;
    world_start();
    struct program *a = program_start(0);
    struct program *b = program_start(1);
    until_ready(a);
    until_ready(b);
    // One surface, in a window of each. Its pixels do not begin where its memory does.
    struct IOSurfaceInfo info = iosurface_info(8, 8, 128);
    info.whole.offset = 256;
    info.allocSize = 256 + 8 * 128;
    task_run(a->task);
    const mach_port_t right = iosurface_new(&info, green, false);
    const mach_port_t given = right_give(a->task, right, b->task);
    const ws_window_id first = window_new(a), second = window_new(b);
    const uint32_t of_a = iosurface_give(a, right, 128), of_b = iosurface_give(b, given, 128);
    task_run(a->task);
    window_show(a, first, of_a, 0, 0, 8, 8);
    task_run(b->task);
    window_show(b, second, of_b, 20, 0, 8, 8);
    frames(3);
    CHECK(pixel_is(3, 3, green) && pixel_is(23, 3, green));
    CHECK(counts().surfaces == 2 && counts().mapped == 2 * 4096);
    // The next server gets both again.
    server_kill();
    memset(S.pixels, 0, sizeof S.pixels);
    S.mapped_max = UINT64_C(20) * 4096;
    server_start();
    until_ready(a);
    until_ready(b);
    frames(3);
    CHECK(pixel_is(3, 3, green) && pixel_is(23, 3, green));
    // The end of one is not the end of the other's.
    program_stop(a);
    frames(3);
    CHECK(!pixel_is(3, 3, green) && counts().surfaces == 1 && counts().mapped == 4096);
    task_run(b->task);
    window_show(b, second, of_b, 30, 0, 8, 8);
    frames(3);
    CHECK(pixel_is(33, 3, green) && iosurface_count() == 1);

    // What is not as the message says, or not to be drawn from.
    for (int i = 0; i < 12; i++) {
        info = iosurface_info(4, 16, 128);
        info.whole.width += i == 1;
        info.whole.height -= i == 2;
        info.whole.bytesPerRow += i == 3 ? 128 : 0;
        info.whole.bytesPerElement = i == 4 ? 8 : 4;
        info.whole.offset = i == 5 ? 2 : 0;
        info.pixelFormat = i == 6 ? 0x34323076 : info.pixelFormat;
        info.planeCount = i == 7;
        info.allocSize = i == 8 ? S.mapped_max + 4096 : 16 * 256; // only its rows are small
        task_run(b->task);
        const mach_port_t odd =
            i == 10 ? object_new(IPC_OTYPE_IOKIT_IDENT) : iosurface_new(&info, 0, i == 9);
        CHECK((surface_try(b, odd, 16, 128) == WS_OK) == (i == 0 || i == 11));
        CHECK(iosurface_count() == 1 && counts().surfaces == 1 && counts().mapped == 4096);
    }
    world_stop();
}

// ---- the client's other ways ----

static void t_client(void)
{
    kernel_start();
    memset(P, 0, sizeof P);
    memset(&S, 0, sizeof S);
    next_pid = 100;
    // No server yet: it asks again, less and less often.
    struct program *a = program_start(0);
    uint64_t pause = 0;
    for (int i = 0; i < 12; i++) {
        CHECK(!program_turn(a));
        uint64_t wake = ws_port_client_wake_time(a->client);
        CHECK(wake >= time_now() && wake - time_now() >= pause);
        pause = wake - time_now();
        CHECK(pause <= UINT64_C(5000000000));
        time_pass(pause + 1000);
    }
    CHECK(pause == UINT64_C(5000000000));
    server_start();
    until_ready(a);
    // 4096 events that the program does not take: then the rest waits, and none is lost.
    window_show(a, window_new(a), surface_new(a, 20, 20, 0), 0, 0, 20, 20);
    frames(2);
    pointer(4, 4);
    size_t ups = a->ups;
    size_t sent = 0;
    bool more = true;
    while (sent < 6000) {
        for (int i = 0; i < 100; i++, sent++)
            button(sent % 2 == 0);
        server_turn();
        task_run(a->task);
        while ((more = ws_port_client_turn(a->client)))
            ;
        server_turn();
    }
    notices_read(a);
    quiet();
    CHECK(a->ups - ups == 3000);
    CHECK(ready(a));
    world_stop();
}

// A program with a run loop that takes no notices for a while. What comes then is kept, in order,
// and it is asked to come back; but not without end.
static void t_kept(void)
{
    if (!run_loop)
        return;
    world_start();
    struct program *a = program_start(0);
    until_ready(a);
    window_show(a, window_new(a), surface_new(a, 20, 20, 0), 0, 0, 20, 20);
    frames(2);
    pointer(4, 4);
    quiet();
    for (int round = 0; round < 5; round++) {
        // To the last that has room, some more, and the server's end behind them.
        const bool ends = round == 1;
        const bool too_many = round == 2;
        const bool no_memory = round == 3; // for the first that is to be kept
        bool failed = false;
        const int all = (int)WS_CLIENT_EVENTS_MAX + (too_many ? 400 : 200);
        size_t ups = a->ups;
        for (int i = 0; i < all; i += 100) {
            for (int k = 0; k < 100 && i + k < all; k++)
                button(k % 2 == 0);
            server_turn();
            task_run(a->task);
            while (ws_port_client_wake_time(a->client) == 0 && client_turn(a->client))
                ;
            // Its loop goes on, whatever the timer says.
            mach_msg_header_t *message = loop_receive(a->client);
            for (; message != NULL; message = loop_receive(a->client)) {
                const bool fail = no_memory && !failed && ws_port_client_wake_time(a->client) != 0;
                alloc_failed = false;
                alloc_countdown = fail ? 1 : -1;
                ws_port_client_take(a->client, message);
                failed |= alloc_failed;
                alloc_countdown = -1;
            }
            server_turn();
        }
        CHECK(failed == no_memory);
        alloc_failed = false;
        if (too_many || no_memory) {
            frames(3);
            CHECK(a->ups - ups < (size_t)all / 2); // that connection is over
            until_ready(a);
            frames(70);
            continue;
        }
        CHECK(ws_port_client_wake_time(a->client) != 0);
        CHECK(ws_port_client_wake_time(a->client) <= time_now() + UINT64_C(10000000));
        if (round == 4)
            break; // world_stop ends the program as it is
        if (ends) {
            server_kill();
            task_run(a->task);
            mach_msg_header_t *message = loop_receive(a->client);
            CHECK(message != NULL && !ws_port_client_take(a->client, message));
            CHECK(ready(a)); // it has not read so far
        }
        CHECK(!ws_port_client_turn(a->client)); // no room yet
        notices_read(a);
        while (ws_port_client_turn(a->client))
            notices_read(a);
        notices_read(a);
        // A press can have been the last event there was room for.
        CHECK(a->ups - ups == (size_t)all / 2);
        if (ends) {
            CHECK(!ready(a));
            server_start();
            until_ready(a);
            frames(2);
            pointer(4, 4);
            quiet();
        }
    }
    world_stop();
}

// Ends at bad moments.
static void t_ends(void)
{
    world_start();
    struct program *a = program_start(0);
    until_ready(a);
    // Messages with rights that the server never took, and more that the kernel had no room for.
    surface_new(a, 8, 8, 0);
    for (size_t i = 0; i < 30; i++)
        surface_new(a, 8, 8, 0);
    server_kill();
    quiet();
    CHECK(ws_port_client_status(a->client) == WS_ERR_OFFLINE);
    server_start();
    until_ready(a);
    // The same, and it is the program that ends it.
    for (size_t i = 0; i < 30; i++)
        surface_new(a, 8, 8, 0);
    program_stop(a);
    quiet();
    // A connection that worked for a while is made anew at once, and not after a pause.
    a = program_start(0);
    until_ready(a);
    frames(70);
    server_kill();
    program_turn(a);
    CHECK(ws_port_client_wake_time(a->client) <= time_now());
    server_start();
    quiet();
    CHECK(ready(a));
    // The server goes away in order, with programs.
    struct program *b = program_start(1);
    until_ready(b);
    window_show(b, window_new(b), surface_new(b, 8, 8, 0), 0, 0, 8, 8);
    quiet();
    task_run(S.task);
    ws_port_server_destroy(S.server);
    CHECK(task_names(S.task) == 1 && task_mappings(S.task) == 0);
    S.server = server_make();
    displays_set();
    frames(1); // the programs hear of it
    until_ready(a);
    until_ready(b);
    quiet();
    CHECK(counts().surfaces == 1);
    // A source more than there may be, and one that is no port.
    task_run(S.task);
    CHECK(!ws_port_server_add_source(S.server, 9999, WS_PORT_SOURCE_INPUT, completion_ready, NULL));
    CHECK(kernel_misuses > 0);
    kernel_misuses = 0;
    world_stop();
}

// The server asks at every connection whether the user may have one.
static void t_admitted(void)
{
    kept_out = 501;
    world_start();
    struct program *a = program_start(0);
    frames(3);
    CHECK(!ready(a) && counts().connections == 0 && counts().programs == 0);
    CHECK(ws_port_client_status(a->client) == WS_ERR_NOT_OWNER);
    CHECK(ws_port_client_wake_time(a->client) != 0);
    kept_out = 502;
    until_ready(a); // it asked again by itself
    kept_out = 501;
    frames(3);
    CHECK(ready(a) && ws_port_client_status(a->client) == WS_OK);
    kept_out = 0;
    world_stop();
}

// A server of another version says so once, and is not asked again.
static void t_other_version(void)
{
    world_start();
    hostile_start();
    struct program *p = &P[0];
    *p = (struct program){.pid = 7, .task = process_new(501)};
    task_run(p->task);
    p->client = ws_port_client_create(&(struct ws_port_client_config){p, find_impostor});
    program_turn(p);
    CHECK(hostile_receive() == WS_PORT_CONNECT_ID);
    mach_port_t to = ws_port_take_right(&got.header);
    static uint8_t huge[sizeof(union ws_port_buffer) + 64];
    mach_msg_header_t *header = (mach_msg_header_t *)huge;
    *header = (mach_msg_header_t){.msgh_bits = MACH_MSGH_BITS(MACH_MSG_TYPE_COPY_SEND, 0),
                                  .msgh_size = sizeof huge,
                                  .msgh_remote_port = to};
    CHECK(hostile_send(huge) == 0);
    struct ws_port_accept accept = {
        .header = {.msgh_bits = MACH_MSGH_BITS(MACH_MSG_TYPE_MOVE_SEND, 0) | MACH_MSGH_BITS_COMPLEX,
                   .msgh_size = sizeof accept,
                   .msgh_remote_port = to,
                   .msgh_id = WS_PORT_ACCEPT_ID},
        .body = {1},
        .server = {.disposition = MACH_MSG_TYPE_MOVE_SEND, .type = MACH_MSG_PORT_DESCRIPTOR},
        .version = WS_PORT_VERSION + 1};
    CHECK(hostile_send(&accept) == 0);
    for (int i = 0; i < 20; i++) {
        while (program_turn(p))
            ;
        time_pass(UINT64_C(1000000000));
    }
    CHECK(ws_port_client_status(p->client) == WS_ERR_VERSION);
    CHECK(ws_port_client_wake_time(p->client) == 0);
    CHECK(hostile_receive() == 0);
    program_stop(p);
    task_end(H.task);
    world_stop();
}

// ---- failures ----

// The first failure that was asked for. What a call returns then may be a failure, too.
static bool failed(void)
{
    return alloc_failed || kernel_failed;
}

// One try to have a window of a colour at a place. Any step may fail once.
static bool paint_try(struct program *p, int32_t x, uint32_t pixel)
{
    uint32_t serial = 0;
    uint32_t surface = 0;
    struct ws_message answer = {0};
    if (ws_client_state(logic(p)) != WS_CLIENT_READY)
        return false;
    if (ws_client_request(logic(p), WS_MSG_CREATE_WINDOW, 0, &serial) != WS_OK)
        return false;
    for (int i = 0; i < 200 && !ws_client_take_reply(logic(p), serial, &answer); i++)
        frames(1);
    if (answer.type != WS_MSG_REPLY || answer.u.reply.status != WS_OK)
        return false;
    struct ws_port_memory *memory;
    if (x == 20) { // the other kind
        struct IOSurfaceInfo info = iosurface_info(8, 8, 32);
        memory = ws_port_memory_create_with_right(iosurface_new(&info, pixel, false));
    }
    else {
        memory = ws_port_memory_create(8 * 8 * 4);
        for (size_t i = 0; memory != NULL && i < 64; i++)
            ((uint32_t *)ws_port_memory_address(memory))[i] = pixel;
    }
    if (memory == NULL)
        return false;
    if (ws_client_add_surface(logic(p), memory, 8, 8, 32, &surface) != WS_OK) {
        ws_port_memory_release(memory);
        return false;
    }
    struct ws_op ops[3] = {{.kind = WS_OP_SET_BOUNDS, .window = answer.u.reply.value},
                           {.kind = WS_OP_SET_SURFACE, .window = answer.u.reply.value},
                           {.kind = WS_OP_ORDER, .window = answer.u.reply.value}};
    ops[0].u.bounds = (struct ws_rect){x, 4, 8, 8};
    ops[1].u.contents.surface = surface;
    ops[1].u.contents.width = 8;
    ops[1].u.contents.height = 8;
    ops[1].u.contents.damage = (struct ws_rect){0, 0, 8, 8};
    ops[2].u.order.place = WS_PLACE_ABOVE;
    for (size_t i = 0; i < 3; i++) {
        if (ws_client_change(logic(p), &ops[i]) != WS_OK)
            return false;
    }
    if (ws_client_commit(logic(p), &serial) != WS_OK)
        return false;
    for (int i = 0; i < 200 && !pixel_is(x + 3, 7, pixel); i++)
        frames(1);
    return pixel_is(x + 3, 7, pixel);
}

static void paint(struct program *p, int32_t x, uint32_t pixel)
{
    int tries = 0;
    while (!paint_try(p, x, pixel) && tries++ < 4) {
        for (int i = 0; i < 400 && ws_client_state(logic(p)) != WS_CLIENT_READY; i++)
            frames(1);
    }
    CHECK(tries == 0 || (failed() && tries <= 2));
}

// Everything, with one failure somewhere: a call to the kernel or an allocation. Only what failed
// is done again, and nothing is left over.
static void session(void)
{
    struct program *b = program_start(1);
    until_ready(b);
    paint(b, 50, 0xFF00AA55u);
}

static bool t_failure(long *countdown, bool *did, long n)
{
    world_start();
    session();
    alloc_failed = false;
    *countdown = n;
    struct program *a = &P[0];
    *a = (struct program){.pid = ++next_pid};
    a->task = task_new(a->pid, a->pid + 1000, 501);
    for (int i = 0; i < 2 && a->client == NULL; i++) {
        task_run(a->task);
        a->client = ws_port_client_create(&(struct ws_port_client_config){a, find_service});
        CHECK(a->client != NULL || failed());
        if (a->client == NULL)
            CHECK(task_names(a->task) == 0);
    }
    for (int i = 0; i < 400 && ws_client_state(logic(a)) != WS_CLIENT_READY; i++)
        frames(1);
    paint(a, 4, 0xFFAA0000u);
    paint(a, 20, 0xFF0000AAu);
    bool failure = *did;
    *countdown = -1;
    *did = false;
    // The other one is as it was.
    CHECK(pixel_is(53, 7, 0xFF00AA55u) && ws_port_client_status(P[1].client) == WS_OK);
    world_stop();
    return failure;
}

static void t_failures(void)
{
    long n = 1;
    while (t_failure(&kernel_countdown, &kernel_failed, n))
        n++;
    CHECK(n > 40);
    printf("skylight_transport: each of %ld calls to the kernel failed once\n", n - 1);
    n = 1;
    while (t_failure(&alloc_countdown, &alloc_failed, n))
        n++;
    CHECK(n > 40);
    printf("skylight_transport: each of %ld allocations failed once\n", n - 1);
    // Making a server.
    for (int kind = 0; kind < 2; kind++) {
        bool made = false;
        for (n = 1; !made && n < 1000; n++) {
            world_start();
            struct ws_port_server *server = S.server;
            task_run(S.task);
            ws_port_server_destroy(server);
            size_t names = task_names(S.task);
            alloc_failed = false;
            *(kind == 0 ? &kernel_countdown : &alloc_countdown) = n;
            S.server = server_make();
            made = !failed();
            kernel_countdown = -1;
            alloc_countdown = -1;
            CHECK((S.server != NULL) == made);
            if (!made) {
                CHECK(task_names(S.task) == names);
                S.server = server_make();
            }
            displays_set();
            S.names_before = task_names(S.task);
            world_stop();
        }
        CHECK(n > 5 && made);
        alloc_failed = false;
    }
}

// ---- random messages ----

static uint64_t dice;

static uint32_t roll(uint32_t sides)
{
    dice = dice * UINT64_C(6364136223846793005) + UINT64_C(1442695040888963407);
    return (uint32_t)(dice >> 33) % sides;
}

// Any right the hostile program can have, and how it can send it.
static mach_msg_port_descriptor_t any_right(void)
{
    static const uint32_t objects[] = {IPC_OTYPE_TASK_CONTROL, IPC_OTYPE_CLOCK, IPC_OTYPE_TIMER,
                                       IPC_OTYPE_NAMED_ENTRY, IPC_OTYPE_IOKIT_IDENT};
    mach_msg_port_descriptor_t right = {.type = MACH_MSG_PORT_DESCRIPTOR,
                                        .disposition = MACH_MSG_TYPE_MOVE_SEND};
    switch (roll(8)) {
    case 0:
        right.name = object_new(objects[roll(5)]);
        break;
    case 1: {
        struct IOSurfaceInfo info = iosurface_info(1 + roll(16), 1 + roll(16), 64);
        right.name = iosurface_new(&info, 0, roll(8) == 0);
        break;
    }
    case 2:
    case 3:
        right.name = memory_new((size_t)roll(4) * 4096 + 1, roll(8) == 0, roll(8) == 0);
        break;
    case 4:
        right.name = H.port;
        right.disposition = roll(2) == 0 ? MACH_MSG_TYPE_MAKE_SEND : MACH_MSG_TYPE_MAKE_SEND_ONCE;
        break;
    case 5:
        right.name = H.service;
        right.disposition = MACH_MSG_TYPE_COPY_SEND;
        break;
    case 6:
        CHECK(mach_port_allocate(mach_task_self(), MACH_PORT_RIGHT_RECEIVE, &right.name) == 0);
        right.disposition = MACH_MSG_TYPE_MOVE_RECEIVE;
        break;
    default:
        right.name = roll(2) == 0 ? MACH_PORT_NULL : MACH_PORT_DEAD;
        break;
    }
    return right;
}

// Bytes that are a message of the protocol, more or less.
static size_t any_bytes(uint8_t bytes[256], uint32_t *serial)
{
    struct ws_message message = {.serial = ++*serial};
    size_t length = 0;
    switch (roll(6)) {
    case 0:
        length = hello_bytes(bytes);
        break;
    case 1:
    case 2:
    case 3:
        message.type = WS_MSG_ADD_SURFACE;
        message.u.add_surface = (struct ws_surface_info){.surface = 1 + roll(6),
                                                         .width = 1 + roll(40),
                                                         .height = 1 + roll(40),
                                                         .row_bytes = 160};
        length = ws_wire_encode(&message, bytes, 256);
        break;
    case 4:
        message.type = WS_MSG_REMOVE_SURFACE;
        message.u.surface.surface = 1 + roll(6);
        length = ws_wire_encode(&message, bytes, 256);
        break;
    default:
        length = roll(64) * 4;
        for (size_t i = 0; i < length; i++)
            bytes[i] = (uint8_t)roll(256);
        return length;
    }
    if (length > 0 && roll(20) == 0)
        bytes[roll((uint32_t)length)] ^= (uint8_t)(1u << roll(8));
    return length;
}

// Changes a message in ways that the kernel lets through, or not.
static void any_change(union ws_port_buffer *m, mach_port_t reply)
{
    struct ws_port_surface *with = (struct ws_port_surface *)m;
    switch (roll(12)) {
    case 0:
        m->header.msgh_id = (int32_t)(roll(2) == 0 ? 64 + roll(12) : 0x57530000 + roll(6));
        break;
    case 1:
        m->header.msgh_size = (mach_msg_size_t)sizeof m->header + 4 * roll(80);
        if ((m->header.msgh_bits & MACH_MSGH_BITS_COMPLEX) != 0 &&
            m->header.msgh_size < sizeof *with)
            m->header.msgh_size = sizeof *with;
        break;
    case 2:
        m->header.msgh_bits |= MACH_MSGH_BITS(0, MACH_MSG_TYPE_MAKE_SEND_ONCE);
        m->header.msgh_local_port = reply;
        break;
    case 3:
        if ((m->header.msgh_bits & MACH_MSGH_BITS_COMPLEX) != 0) {
            with->body.msgh_descriptor_count = 2;
            if (m->header.msgh_size < sizeof *with + sizeof with->memory)
                m->header.msgh_size = sizeof *with + sizeof with->memory;
            *(&with->memory + 1) = any_right();
        }
        break;
    default:
        break;
    }
}

// Programs that send anything, let go and die, beside one that must not notice.
static void t_fuzz_server(void)
{
    static union ws_port_buffer m;
    for (uint64_t seed = 1; seed <= 60; seed++) {
        dice = seed;
        world_start();
        struct program *good = program_start(0);
        until_ready(good);
        paint(good, 4, 0xFF13579Bu);
        hostile_start();
        hostile_connect();
        uint32_t serial = 0;
        for (int step = 0; step < 300; step++) {
            uint8_t bytes[256];
            task_run(H.task);
            if (H.connection == MACH_PORT_NULL || roll(40) == 0) {
                ws_port_release(H.connection);
                H.connection = MACH_PORT_NULL;
                serial = 0;
                struct ws_port_connect connect = connect_message(H.port, MACH_MSG_TYPE_MAKE_SEND);
                if (roll(3) == 0)
                    connect.client = any_right();
                if (roll(10) == 0)
                    connect.version = roll(3);
                memcpy(&m, &connect, sizeof connect);
            }
            else {
                size_t length = any_bytes(bytes, &serial);
                ws_port_write(&m, H.connection, bytes, length, MACH_PORT_NULL);
                if (roll(2) == 0) {
                    mach_msg_port_descriptor_t right = any_right();
                    ws_port_write(&m, H.connection, bytes, length, H.service);
                    ((struct ws_port_surface *)&m)->memory = right;
                }
            }
            any_change(&m, H.port);
            hostile_send(&m);
            if (roll(3) == 0)
                quiet();
            int32_t id;
            while (roll(20) != 0 && (id = hostile_receive()) != 0) {
                if (id == WS_PORT_ACCEPT_ID) {
                    ws_port_release(H.connection);
                    H.connection = ws_port_take_right(&got.header);
                }
                mach_msg_destroy(&got.header);
            }
            if (roll(100) == 0) {
                task_end(H.task);
                hostile_start();
                serial = 0;
            }
            if (roll(30) == 0)
                frames(1);
        }
        CHECK(!task_was_killed(S.task));
        task_end(H.task);
        frames(2);
        CHECK(counts().connections == 1 && counts().surfaces == 1 && counts().programs == 1);
        CHECK(task_mappings(S.task) == 1);
        CHECK(pixel_is(7, 7, 0xFF13579Bu) && ready(good));
        paint(good, 20, 0xFFB97531u);
        kernel_misuses = 0; // the hostile program's
        world_stop();
    }
}

static void t_fuzz_client(void)
{
    static union ws_port_buffer m;
    for (uint64_t seed = 1; seed <= 60; seed++) {
        dice = seed;
        world_start();
        hostile_start();
        struct program *p = &P[0];
        *p = (struct program){.pid = 7, .task = process_new(501)};
        task_run(p->task);
        p->client = ws_port_client_create(&(struct ws_port_client_config){p, find_impostor});
        mach_port_t to = MACH_PORT_NULL;
        uint32_t serial = 0;
        for (int step = 0; step < 300; step++) {
            program_turn(p);
            int32_t id = hostile_receive();
            if (id == WS_PORT_CONNECT_ID) {
                ws_port_release(to);
                to = ws_port_take_right(&got.header);
                struct ws_port_accept accept = {
                    .header = {.msgh_bits = MACH_MSGH_BITS(MACH_MSG_TYPE_COPY_SEND, 0) |
                                            MACH_MSGH_BITS_COMPLEX,
                               .msgh_size = sizeof accept,
                               .msgh_remote_port = to,
                               .msgh_id = WS_PORT_ACCEPT_ID},
                    .body = {1},
                    .server = {.name = H.port,
                               .disposition = MACH_MSG_TYPE_MAKE_SEND & 0xff,
                               .type = MACH_MSG_PORT_DESCRIPTOR},
                    .version = WS_PORT_VERSION};
                if (roll(4) == 0)
                    accept.server = any_right();
                if (roll(10) == 0)
                    accept.status = roll(20);
                memcpy(&m, &accept, sizeof accept);
            }
            else {
                uint8_t bytes[256];
                size_t length = any_bytes(bytes, &serial);
                ws_port_write(&m, to, bytes, length, MACH_PORT_NULL);
            }
            if (id != 0)
                mach_msg_destroy(&got.header);
            any_change(&m, H.port);
            hostile_send(&m);
            task_run(H.task);
            if (roll(20) == 0) {
                ws_port_release(to);
                to = MACH_PORT_NULL;
            }
            time_pass(UINT64_C(1000000) * roll(200));
        }
        CHECK(!task_was_killed(p->task));
        program_stop(p); // counts what is left
        task_end(H.task);
        kernel_misuses = 0;
        world_stop();
    }
}

int main(void)
{
    static void (*const tests[])(void) = {
        t_window,          t_full,           t_turns,
        t_sources,         t_server_dies,    t_client_dies,
        t_hostile_connect, t_hostile_victim, t_hostile_messages,
        t_hostile_former,  t_memory,         t_iosurface,
        t_client,          t_failures,       t_fuzz_server,
        t_fuzz_client,     t_ends,           t_other_version,
        t_admitted,        t_kept,
    };
    const char *only = getenv("ONLY"); // a test's number, to look at it alone
    for (int loop = 0; loop < 2; loop++) {
        run_loop = loop != 0;
        for (size_t i = 0; i < sizeof tests / sizeof tests[0]; i++) {
            if (only == NULL || (size_t)atoi(only) == i)
                tests[i]();
        }
    }
    printf("skylight_transport: %zu messages from a run loop, %zu with no room\n", taken,
           not_taken);
    printf("skylight_transport: %lu checks, %lu failed\n", checks, failures);
    return failures != 0;
}
