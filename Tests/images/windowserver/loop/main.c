// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// A program as an application is one: SkyLight.framework from outside, and a CFRunLoop that
// receives for it (transport/ws_port_client.h). It has a window, gets keys, loses its server and
// gets the next one.

#include <CoreFoundation/CoreFoundation.h>
#include <SkyLight/SkyLight.h>
#include <stdio.h>
#include <time.h>

#include "roles.h"

#define KEYS 16
#define WINDOWS 200

static struct {
    struct role role;
    struct ws_port_client *port;
    struct ws_client *logic;
    CFRunLoopTimerRef timer;
    size_t takes;
    size_t fires;
    size_t presented;
    size_t refused;
    size_t listed;
    size_t activated;
    struct ws_event keys[KEYS * 3];
    size_t key_count;
} A;

static void notices_take(void)
{
    struct ws_message notice;
    while (ws_client_next_notice(A.logic, &notice)) {
        A.presented += notice.type == WS_MSG_PRESENTED;
        A.refused += notice.type == WS_MSG_REPLY;
        A.listed += notice.type == WS_MSG_WINDOW_INFO;
        if (notice.type != WS_MSG_EVENT)
            continue;
        const struct ws_event *event = &notice.u.event;
        A.activated += event->type == WS_EVENT_APP_ACTIVATED;
        if (event->type == WS_EVENT_KEY_DOWN || event->type == WS_EVENT_KEY_UP) {
            if (A.key_count < sizeof A.keys / sizeof A.keys[0])
                A.keys[A.key_count] = *event;
            A.key_count++;
        }
    }
    const uint64_t wake = ws_port_client_wake_time(A.port);
    const uint64_t now = clock_gettime_nsec_np(CLOCK_UPTIME_RAW);
    const double wait = wake == 0 ? 1e9 : wake > now ? (double)(wake - now) / 1e9 : 0;
    CFRunLoopTimerSetNextFireDate(A.timer, CFAbsoluteTimeGetCurrent() + wait);
}

static mach_port_t source_port(void *info)
{
    (void)info;
    return ws_port_client_port(A.port);
}

static void *source_perform(void *message, CFIndex size, CFAllocatorRef allocator, void *info)
{
    (void)size;
    (void)allocator;
    (void)info;
    A.takes++;
    ws_port_client_take(A.port, message);
    notices_take();
    return NULL;
}

static void timer_fired(CFRunLoopTimerRef timer, void *info)
{
    (void)timer;
    (void)info;
    A.fires++;
    while (ws_port_client_turn(A.port))
        ;
    notices_take();
}

// Runs the loop until the condition holds, which is not asked again then, or for half a minute.
#define RUN_UNTIL(mode, condition)                                                                 \
    do {                                                                                           \
        const CFAbsoluteTime end = CFAbsoluteTimeGetCurrent() + 30;                                \
        bool met = condition;                                                                      \
        while (!met && CFAbsoluteTimeGetCurrent() < end) {                                         \
            CFRunLoopRunInMode(mode, 0.05, true);                                                  \
            met = condition;                                                                       \
        }                                                                                          \
        checks++;                                                                                  \
        if (!met)                                                                                  \
            check_failed(__FILE__, __LINE__, #condition);                                          \
    } while (0)

static bool ready(void)
{
    return ws_client_state(A.logic) == WS_CLIENT_READY;
}

static mach_port_t service_copy(void *context)
{
    (void)context;
    if (mach_port_mod_refs(mach_task_self(), A.role.service, MACH_PORT_RIGHT_SEND, 1) !=
        KERN_SUCCESS)
        return MACH_PORT_NULL;
    return A.role.service;
}

static ws_window_id window_new(void)
{
    uint32_t serial = 0;
    struct ws_message answer = {0};
    CHECK(ws_client_request(A.logic, WS_MSG_CREATE_WINDOW, 0, &serial) == WS_OK);
    RUN_UNTIL(kCFRunLoopDefaultMode, ws_client_take_reply(A.logic, serial, &answer));
    return answer.u.reply.value;
}

static void window_show(ws_window_id window)
{
    enum { WIDTH = 24, HEIGHT = 16 };
    struct ws_port_memory *memory = ws_port_memory_create(WIDTH * HEIGHT * 4);
    uint32_t *pixels = ws_port_memory_address(memory);
    uint32_t surface = 0;
    for (size_t i = 0; i < WIDTH * HEIGHT; i++)
        pixels[i] = 0xFF30C040u;
    CHECK(ws_client_add_surface(A.logic, memory, WIDTH, HEIGHT, WIDTH * 4, &surface) == WS_OK);
    const struct ws_op ops[] = {
        {.kind = WS_OP_SET_BOUNDS, .window = window, .u.bounds = {10, 8, WIDTH, HEIGHT}},
        {.kind = WS_OP_SET_SURFACE,
         .window = window,
         .u.contents = {surface, WIDTH, HEIGHT, {0, 0, WIDTH, HEIGHT}}},
        {.kind = WS_OP_ORDER, .window = window, .u.order = {WS_PLACE_ABOVE, 0}}};
    for (size_t i = 0; i < sizeof ops / sizeof ops[0]; i++)
        CHECK(ws_client_change(A.logic, &ops[i]) == WS_OK);
    uint32_t serial = 0;
    CHECK(ws_client_commit(A.logic, &serial) == WS_OK && serial != 0);
    RUN_UNTIL(kCFRunLoopDefaultMode, A.presented == 1);
}

// What a user types comes whole, in order, and to the key window.
static void keys_check(CFStringRef mode, ws_window_id window)
{
    const size_t all = sizeof A.keys / sizeof A.keys[0];
    A.key_count = 0;
    for (int i = 0; i < KEYS; i++) {
        struct control key = {.kind = CONTROL_KEY,
                              .down = 1,
                              .x = i,
                              .y = i % 2 == 0 ? 0 : WS_MOD_SHIFT,
                              .time_ns = clock_gettime_nsec_np(CLOCK_UPTIME_RAW)};
        for (int k = 0; k < 3; k++) { // down, held, up
            key.button = k == 1;
            key.down = k != 2;
            while (!control_send(A.role.control, key))
                CFRunLoopRunInMode(mode, 0.01, true);
        }
    }
    RUN_UNTIL(mode, A.key_count >= all);
    CHECK(A.key_count == all);
    for (size_t i = 0; i < all; i++) {
        const struct ws_event *event = &A.keys[i];
        CHECK(event->type == (i % 3 == 2 ? WS_EVENT_KEY_UP : WS_EVENT_KEY_DOWN));
        CHECK(event->repeat == (i % 3 == 1) && event->key_code == i / 3);
        CHECK(event->modifiers == (i / 3 % 2 == 0 ? 0 : WS_MOD_SHIFT));
        CHECK(event->window == window);
    }
}

// What the server shows, with the pointer in a corner, where a new server does not have it.
static uint64_t picture(void)
{
    const struct control corner = {.kind = CONTROL_POINTER,
                                   .x = DISPLAY_WIDTH - 1,
                                   .y = DISPLAY_HEIGHT - 1,
                                   .time_ns = clock_gettime_nsec_np(CLOCK_UPTIME_RAW)};
    CHECK(control_send(A.role.control, corner));
    struct state state = {0};
    for (int i = 0; i < 500; i++) {
        if (state_ask(A.role.control, &state, 200) && state.idle && state.surfaces == 1)
            return state.picture;
        CFRunLoopRunInMode(kCFRunLoopDefaultMode, 0.01, true);
    }
    CHECK(!"the server is quiet");
    return 0;
}

int main(void)
{
    setvbuf(stdout, NULL, _IOLBF, 0);
    A.role = role_take(false);
    A.port = ws_port_client_create(&(struct ws_port_client_config){NULL, service_copy});
    CHECK(A.port != NULL);
    if (A.port == NULL)
        return 1;
    A.logic = ws_port_client_logic(A.port);

    const CFStringRef tracking = CFSTR("Tracking");
    const CFRunLoopRef loop = CFRunLoopGetCurrent();
    CFRunLoopSourceContext1 context = {
        .version = 1, .getPort = source_port, .perform = source_perform};
    const CFRunLoopSourceRef source =
        CFRunLoopSourceCreate(NULL, 0, (CFRunLoopSourceContext *)&context);
    A.timer = CFRunLoopTimerCreate(NULL, CFAbsoluteTimeGetCurrent(), 1e9, 0, 0, timer_fired, NULL);
    CFRunLoopAddCommonMode(loop, tracking);
    CFRunLoopAddSource(loop, source, kCFRunLoopCommonModes);
    CFRunLoopAddTimer(loop, A.timer, kCFRunLoopCommonModes);

    // The timer connects, and the source reads the answer.
    RUN_UNTIL(kCFRunLoopDefaultMode, ready());
    const ws_window_id window = window_new();
    window_show(window);
    CHECK(ws_client_set_key_window(A.logic, window) == WS_OK);
    CHECK(ws_client_activate(A.logic, true) == WS_OK);
    RUN_UNTIL(kCFRunLoopDefaultMode, A.activated == 1);
    keys_check(kCFRunLoopDefaultMode, window);
    keys_check(tracking, window); // while the user holds the mouse in a menu
    const uint64_t drawn = picture();

    // Many messages at once.
    uint32_t serial = 0;
    struct ws_message answer = {0};
    for (int i = 1; i < WINDOWS; i++)
        window_new();
    CHECK(ws_client_request(A.logic, WS_MSG_LIST_WINDOWS, 1, &serial) == WS_OK);
    RUN_UNTIL(kCFRunLoopDefaultMode, ws_client_take_reply(A.logic, serial, &answer));
    CHECK(answer.u.reply.status == WS_OK && answer.u.reply.value == WINDOWS);
    CHECK(A.listed == WINDOWS);

    // The server dies. The next one is found, has the window as it was, and sends the keys. The
    // program is active all the while, and is not told so again.
    const size_t fires = A.fires;
    CHECK(control_send(A.role.control, (struct control){.kind = CONTROL_DIE}));
    RUN_UNTIL(kCFRunLoopDefaultMode, !ready());
    RUN_UNTIL(kCFRunLoopDefaultMode, ready());
    CHECK(A.fires > fires && A.refused == 0);
    CHECK(picture() == drawn);
    CHECK(ws_client_window(A.logic, window) != NULL);
    keys_check(kCFRunLoopDefaultMode, window);
    CHECK(A.activated == 1);

    CFRunLoopSourceInvalidate(source);
    CFRunLoopTimerInvalidate(A.timer);
    CFRelease(source);
    CFRelease(A.timer);
    ws_port_client_destroy(A.port);
    printf("windowserver: a run loop read %zu messages, and its timer fired %zu times\n", A.takes,
           A.fires);
    return failures != 0;
}
