// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// A program with a window, and the one who types into it: it makes keyboards and a mouse in
// IOHIDResource, and everything between the two is the system's (ADR-664). The window server is
// launchd's job. Process 1 and the rest of the machine are not touched, but for two signals.

#include <IOKit/IOReturn.h>
#include <servers/bootstrap.h>
#include <signal.h>
#include <spawn.h>
#include <stdio.h>
#include <string.h>
#include <sys/sysctl.h>
#include <sys/wait.h>
#include <unistd.h>

#include "device.h"
#include "testing.h"
#include "ws_hid.h"
#include "ws_port_client.h"
#include "ws_port_io.h"
#include "ws_port_message.h"

#define SERVICE "org.graphyx.windowserver"
#define VENDOR 0x1209 // pid.codes, the vendor number for open source devices
#define KEYS 10000
#define AT_ONCE 32 // keys on their way, which is less than a device's queue holds
#define MS UINT64_C(1000000)

enum { A = 4, B = 5, C = 6, D = 7, LETTERS = 26, SHIFT_BIT = 2 }; // HID usages

// The keyboard and the mouse of the HID specification (appendix E), the mouse with a wheel.
static const uint8_t keyboard_descriptor[] = {
    0x05, 0x01, 0x09, 0x06, 0xa1, 0x01, 0x05, 0x07, 0x19, 0xe0, 0x29, 0xe7, 0x15, 0x00, 0x25,
    0x01, 0x75, 0x01, 0x95, 0x08, 0x81, 0x02, 0x95, 0x01, 0x75, 0x08, 0x81, 0x01, 0x95, 0x06,
    0x75, 0x08, 0x15, 0x00, 0x25, 0x65, 0x05, 0x07, 0x19, 0x00, 0x29, 0x65, 0x81, 0x00, 0xc0,
};
static const uint8_t mouse_descriptor[] = {
    0x05, 0x01, 0x09, 0x02, 0xa1, 0x01, 0x09, 0x01, 0xa1, 0x00, 0x05, 0x09, 0x19,
    0x01, 0x29, 0x03, 0x15, 0x00, 0x25, 0x01, 0x95, 0x03, 0x75, 0x01, 0x81, 0x02,
    0x95, 0x01, 0x75, 0x05, 0x81, 0x01, 0x05, 0x01, 0x09, 0x30, 0x09, 0x31, 0x09,
    0x38, 0x15, 0x81, 0x25, 0x7f, 0x75, 0x08, 0x95, 0x03, 0x81, 0x06, 0xc0, 0xc0,
};

// A mouse that says where it is, as QEMU's tablet does: two axes from 0 to 32767.
static const uint8_t tablet_descriptor[] = {
    0x05, 0x01, 0x09, 0x02, 0xa1, 0x01, 0x09, 0x01, 0xa1, 0x00, 0x05, 0x09, 0x19, 0x01, 0x29, 0x03,
    0x15, 0x00, 0x25, 0x01, 0x95, 0x03, 0x75, 0x01, 0x81, 0x02, 0x95, 0x01, 0x75, 0x05, 0x81, 0x01,
    0x05, 0x01, 0x09, 0x30, 0x09, 0x31, 0x15, 0x00, 0x26, 0xff, 0x7f, 0x75, 0x10, 0x95, 0x02, 0x81,
    0x02, 0x09, 0x38, 0x15, 0x81, 0x25, 0x7f, 0x75, 0x08, 0x95, 0x01, 0x81, 0x06, 0xc0, 0xc0,
};
// The driver cuts 15 % off such axes, half at each end, unless the device says otherwise.
#define WHOLE_AXES "<key>AbsoluteAxisBoundsRemovalPercentage</key><integer>0</integer>"

// ---- the window ----

#define HEARD_MAX 1024 // the last ones are kept

static struct {
    struct ws_port_client *port;
    struct ws_client *logic;
    size_t presented;
    size_t activated;
    size_t keys; // KEY_DOWN and KEY_UP that are no repeat
    size_t repeats;
    size_t wrong; // of the 10,000
    bool counting;
    size_t heard;
    struct ws_event events[HEARD_MAX];
} W;

static void key_count(const struct ws_event *event)
{
    const uint8_t usage = (uint8_t)(A + W.keys / 2 % LETTERS);
    if (W.counting)
        W.wrong += event->type != (W.keys % 2 == 0 ? WS_EVENT_KEY_DOWN : WS_EVENT_KEY_UP) ||
                   event->key_code != ws_key_code(usage) || event->modifiers != 0;
    W.keys++;
}

static void window_read(void)
{
    struct ws_message notice;
    do {
        while (ws_client_next_notice(W.logic, &notice)) {
            W.presented += notice.type == WS_MSG_PRESENTED;
            if (notice.type != WS_MSG_EVENT)
                continue;
            const struct ws_event *event = &notice.u.event;
            W.activated += event->type == WS_EVENT_APP_ACTIVATED;
            W.repeats += event->repeat;
            if (!event->repeat &&
                (event->type == WS_EVENT_KEY_DOWN || event->type == WS_EVENT_KEY_UP))
                key_count(event);
            W.events[W.heard++ % HEARD_MAX] = *event;
        }
    } while (ws_port_client_turn(W.port));
}

// Reads for so long, or until something comes.
static void window_wait(uint32_t milliseconds)
{
    struct {
        mach_msg_header_t header;
        uint8_t rest[64];
    } message;
    // Too little room: the message stays, and only its being there counts.
    mach_msg(&message.header, MACH_RCV_MSG | MACH_RCV_TIMEOUT | MACH_RCV_LARGE, 0,
             sizeof message.header, ws_port_client_port(W.port), milliseconds, MACH_PORT_NULL);
    window_read();
}

#define WAIT_FOR(condition)                                                                        \
    do {                                                                                           \
        const uint64_t end = ws_port_now() + 60000 * MS;                                           \
        window_read();                                                                             \
        while (!(condition) && ws_port_now() < end)                                                \
            window_wait(10);                                                                       \
        CHECK(condition);                                                                          \
    } while (0)

static void window_stay(uint32_t milliseconds)
{
    const uint64_t end = ws_port_now() + milliseconds * MS;
    while (ws_port_now() < end)
        window_wait(5);
}

// What was heard from `from` on, without moves into the window or out of it. NULL: nothing more.
static const struct ws_event *heard_next(size_t *from)
{
    while (*from < W.heard) {
        const struct ws_event *event = &W.events[(*from)++ % HEARD_MAX];
        if (event->type != WS_EVENT_MOUSE_ENTERED && event->type != WS_EVENT_MOUSE_EXITED)
            return event;
    }
    return NULL;
}

static bool heard_key(size_t *from, enum ws_event_type type, uint8_t usage, uint32_t modifiers)
{
    const struct ws_event *event = heard_next(from);
    if (event != NULL && event->type == type && event->key_code == ws_key_code(usage) &&
        event->modifiers == modifiers && !event->repeat)
        return true;
    if (event != NULL)
        printf("typist: heard event %u, key %u, modifiers %x, repeat %u\n", event->type,
               event->key_code, event->modifiers, event->repeat);
    return false;
}

static mach_port_t service_right(void *context)
{
    mach_port_t service = MACH_PORT_NULL;
    (void)context;
    return bootstrap_look_up(bootstrap_port, SERVICE, &service) == KERN_SUCCESS ? service
                                                                                : MACH_PORT_NULL;
}

static void window_open(void)
{
    enum { WIDTH = 400, HEIGHT = 300 };
    uint32_t serial = 0, surface = 0;
    struct ws_message answer = {0};
    WAIT_FOR(ws_client_state(W.logic) == WS_CLIENT_READY);
    CHECK(ws_client_request(W.logic, WS_MSG_CREATE_WINDOW, 0, &serial) == WS_OK);
    WAIT_FOR(answer.type == WS_MSG_REPLY || ws_client_take_reply(W.logic, serial, &answer));
    const ws_window_id window = answer.u.reply.value;
    struct ws_port_memory *memory = ws_port_memory_create(WIDTH * HEIGHT * 4);
    CHECK(window != 0 && memory != NULL);
    if (memory == NULL)
        return;
    memset(ws_port_memory_address(memory), 0xFF, WIDTH * HEIGHT * 4);
    CHECK(ws_client_add_surface(W.logic, memory, WIDTH, HEIGHT, WIDTH * 4, &surface) == WS_OK);
    const struct ws_op ops[] = {
        {.kind = WS_OP_SET_BOUNDS, .window = window, .u.bounds = {0, 0, WIDTH, HEIGHT}},
        {.kind = WS_OP_SET_SURFACE,
         .window = window,
         .u.contents = {surface, WIDTH, HEIGHT, {0, 0, WIDTH, HEIGHT}}},
        {.kind = WS_OP_ORDER, .window = window, .u.order = {WS_PLACE_ABOVE, 0}}};
    for (size_t i = 0; i < sizeof ops / sizeof ops[0]; i++)
        CHECK(ws_client_change(W.logic, &ops[i]) == WS_OK);
    CHECK(ws_client_commit(W.logic, &serial) == WS_OK);
    WAIT_FOR(W.presented == 1);
    CHECK(ws_client_set_key_window(W.logic, window) == WS_OK);
    CHECK(ws_client_activate(W.logic, true) == WS_OK);
    WAIT_FOR(W.activated == 1);
}

// ---- the devices ----

enum { CREATE = 0, TERMINATE = 1, REPORT = 2 }; // IOHIDResourceUserClient

static mach_port_t resource;

static kern_return_t maker_call(mach_port_t maker, uint32_t selector, uint32_t scalars,
                                const void *bytes, size_t size)
{
    io_struct_inband_t data;
    io_scalar_inband64_t values;
    uint64_t zero = 0;
    mach_msg_type_number_t data_size = 0, count = 0;
    mach_vm_size_t none = 0;
    return io_connect_method(maker, selector, &zero, scalars, (char *)(uintptr_t)bytes,
                             (mach_msg_type_number_t)size, 0, 0, data, &data_size, values, &count,
                             0, &none);
}

static mach_port_t device_new(uint32_t product, const uint8_t *descriptor, size_t size,
                              const char *more)
{
    char text[1024];
    mach_port_t maker = MACH_PORT_NULL;
    size_t at = (size_t)snprintf(text, sizeof text,
                                 "<dict><key>VendorID</key><integer>%u</integer>"
                                 "<key>ProductID</key><integer>%u</integer>%s"
                                 "<key>ReportDescriptor</key><data format=\"hex\">",
                                 VENDOR, product, more);
    for (size_t i = 0; i < size; i++)
        at += (size_t)snprintf(text + at, sizeof text - at, "%02x", descriptor[i]);
    at += (size_t)snprintf(text + at, sizeof text - at, "</data></dict>");
    CHECK(ws_io_open(resource, 0, &maker) == KERN_SUCCESS);
    CHECK(maker_call(maker, CREATE, 1, text, at + 1) == KERN_SUCCESS);
    return maker;
}

static void device_pull(mach_port_t maker)
{
    CHECK(maker_call(maker, TERMINATE, 0, NULL, 0) == KERN_SUCCESS);
    ws_io_close(maker);
}

static void keys_hold(mach_port_t keyboard, uint8_t modifiers, uint8_t usage)
{
    const uint8_t report[8] = {modifiers, 0, usage};
    CHECK(maker_call(keyboard, REPORT, 1, report, sizeof report) == KERN_SUCCESS);
}

static void mouse_say(mach_port_t mouse, uint8_t buttons, int8_t x, int8_t y, int8_t wheel)
{
    const uint8_t report[4] = {buttons, (uint8_t)x, (uint8_t)y, (uint8_t)wheel};
    CHECK(maker_call(mouse, REPORT, 1, report, sizeof report) == KERN_SUCCESS);
}

// Until the window server has the device, what it says goes nowhere.
static void keyboard_wait(mach_port_t keyboard)
{
    const size_t before = W.heard;
    for (int i = 0; i < 300 && W.heard == before; i++) {
        keys_hold(keyboard, SHIFT_BIT, 0);
        keys_hold(keyboard, 0, 0);
        window_stay(100);
    }
    CHECK(W.heard > before);
    window_stay(300);
}

// ---- what is tested ----

static void ten_thousand(mach_port_t keyboard)
{
    const uint64_t start = ws_port_now();
    W.keys = W.repeats = W.wrong = 0;
    W.counting = true;
    for (size_t i = 0; i < KEYS; i++) {
        keys_hold(keyboard, 0, (uint8_t)(A + i % LETTERS));
        keys_hold(keyboard, 0, 0);
        if (i % 8 == 7)
            WAIT_FOR(W.keys + 2 * AT_ONCE >= 2 * i);
        if (failures > 10)
            return;
    }
    WAIT_FOR(W.keys >= 2 * KEYS);
    window_stay(200);
    W.counting = false;
    CHECK(W.keys == 2 * KEYS && W.wrong == 0);
    printf("typist: %zu key events, %zu wrong, in %llu ms\n", W.keys, W.wrong,
           (unsigned long long)((ws_port_now() - start) / MS));
}

// The shift of one keyboard and the letter of another; then both hold the same letter.
static void two_keyboards(mach_port_t one, mach_port_t other)
{
    size_t from = W.heard;
    keys_hold(other, SHIFT_BIT, 0);
    keys_hold(one, 0, A);
    keys_hold(other, SHIFT_BIT, A);
    keys_hold(one, 0, 0);
    keys_hold(other, SHIFT_BIT, 0);
    keys_hold(other, 0, 0);
    WAIT_FOR(W.heard >= from + 4);
    window_stay(200);
    CHECK(heard_key(&from, WS_EVENT_FLAGS_CHANGED, 0xE1, WS_MOD_SHIFT));
    CHECK(heard_key(&from, WS_EVENT_KEY_DOWN, A, WS_MOD_SHIFT));
    CHECK(heard_key(&from, WS_EVENT_KEY_UP, A, WS_MOD_SHIFT));
    CHECK(heard_key(&from, WS_EVENT_FLAGS_CHANGED, 0xE1, 0));
    CHECK(heard_next(&from) == NULL);
}

static void repeat(mach_port_t keyboard)
{
    size_t from = W.heard;
    W.repeats = 0;
    keys_hold(keyboard, 0, B);
    WAIT_FOR(W.repeats >= 6);
    keys_hold(keyboard, 0, 0);
    window_stay(1000);
    const size_t all = W.repeats;
    const struct ws_event *event = heard_next(&from);
    CHECK(event != NULL && event->type == WS_EVENT_KEY_DOWN && !event->repeat);
    if (event == NULL)
        return;
    uint64_t last = event->time_ns;
    for (size_t i = 0; i < all; i++) {
        event = heard_next(&from);
        CHECK(event != NULL && event->type == WS_EVENT_KEY_DOWN && event->repeat);
        if (event == NULL)
            return;
        printf("typist: a repeat after %llu ms\n",
               (unsigned long long)((event->time_ns - last) / MS));
        CHECK(i != 0 || event->time_ns - last >= 500 * MS);
        last = event->time_ns;
    }
    CHECK(heard_key(&from, WS_EVENT_KEY_UP, B, 0) && heard_next(&from) == NULL);
}

static bool mouse_heard(size_t *from, enum ws_event_type type, double x, double y)
{
    const struct ws_event *event = heard_next(from);
    if (event != NULL && event->type == type && event->x == x && event->y == y)
        return true;
    if (event != NULL)
        printf("typist: heard event %u at %.2f, %.2f\n", event->type, event->x, event->y);
    return false;
}

static mach_port_t mouse_test(void)
{
    const mach_port_t mouse = device_new(3, mouse_descriptor, sizeof mouse_descriptor, "");
    size_t before = W.heard;
    for (int i = 0; i < 300 && W.heard == before; i++) {
        mouse_say(mouse, 0, -100, -100, 0); // to the corner
        window_stay(100);
    }
    window_stay(300);
    size_t from = W.heard;
    mouse_say(mouse, 0, 50, 40, 0);
    mouse_say(mouse, 1, 0, 0, 0);
    mouse_say(mouse, 1, 10, -5, 0);
    mouse_say(mouse, 0, 0, 0, 0);
    mouse_say(mouse, 0, 0, 0, -2);
    WAIT_FOR(W.heard >= from + 5);
    window_stay(200);
    CHECK(mouse_heard(&from, WS_EVENT_MOUSE_MOVED, 50, 40));
    CHECK(mouse_heard(&from, WS_EVENT_MOUSE_DOWN, 50, 40));
    CHECK(mouse_heard(&from, WS_EVENT_MOUSE_DRAGGED, 60, 35));
    CHECK(mouse_heard(&from, WS_EVENT_MOUSE_UP, 60, 35));
    const struct ws_event *scroll = heard_next(&from);
    CHECK(scroll != NULL && scroll->type == WS_EVENT_SCROLL && scroll->delta_y == -2);
    CHECK(heard_next(&from) == NULL);
    return mouse;
}

// Points at a point of the display as QEMU does when its window shows all of it.
static void tablet_say(mach_port_t tablet, uint8_t buttons, unsigned x, unsigned y, int8_t wheel)
{
    enum { WIDTH = 1280, HEIGHT = 800 }; // of QEMU's display
    const unsigned to_x = x * 32767 / WIDTH, to_y = y * 32767 / HEIGHT;
    const uint8_t report[6] = {buttons,       (uint8_t)to_x,        (uint8_t)(to_x >> 8),
                               (uint8_t)to_y, (uint8_t)(to_y >> 8), (uint8_t)wheel};
    CHECK(maker_call(tablet, REPORT, 1, report, sizeof report) == KERN_SUCCESS);
}

// Within the point that was meant, and not in the one before.
static bool tablet_heard(size_t *from, enum ws_event_type type, unsigned x, unsigned y)
{
    const struct ws_event *event = heard_next(from);
    if (event != NULL && event->type == type && (unsigned)event->x == x && (unsigned)event->y == y)
        return true;
    if (event != NULL)
        printf("typist: heard event %u at %.3f, %.3f\n", event->type, event->x, event->y);
    return false;
}

static void tablet_test(mach_port_t mouse)
{
    const mach_port_t tablet =
        device_new(4, tablet_descriptor, sizeof tablet_descriptor, WHOLE_AXES);
    size_t from = W.heard;
    for (unsigned i = 0; i < 300 && W.heard == from; i++) {
        tablet_say(tablet, 0, 10 + i % 2, 10, 0);
        window_stay(100);
    }
    window_stay(300);
    from = W.heard;
    for (unsigned at = 1; at < 300; at += 13) {
        tablet_say(tablet, 0, at + 99, at, 0);
        window_stay(20);
    }
    for (unsigned at = 1; at < 300; at += 13)
        CHECK(tablet_heard(&from, WS_EVENT_MOUSE_MOVED, at + 99, at));
    // A click where it is, after the mouse has moved the pointer away.
    tablet_say(tablet, 0, 200, 150, 0);
    window_stay(200);
    mouse_say(mouse, 0, 20, 30, 0);
    window_stay(200);
    tablet_say(tablet, 1, 200, 150, 0);
    tablet_say(tablet, 1, 0, 0, 0);
    tablet_say(tablet, 0, 0, 0, 0);
    tablet_say(tablet, 0, 0, 0, 3);
    window_stay(500);
    CHECK(tablet_heard(&from, WS_EVENT_MOUSE_MOVED, 200, 150));
    CHECK(tablet_heard(&from, WS_EVENT_MOUSE_MOVED, 220, 180));
    CHECK(tablet_heard(&from, WS_EVENT_MOUSE_MOVED, 200, 150));
    CHECK(tablet_heard(&from, WS_EVENT_MOUSE_DOWN, 200, 150));
    CHECK(tablet_heard(&from, WS_EVENT_MOUSE_DRAGGED, 0, 0));
    CHECK(tablet_heard(&from, WS_EVENT_MOUSE_UP, 0, 0));
    const struct ws_event *scroll = heard_next(&from);
    CHECK(scroll != NULL && scroll->type == WS_EVENT_SCROLL && scroll->delta_y == 3);
    CHECK(heard_next(&from) == NULL);
    device_pull(tablet);
    window_stay(300);
}

static void pull(mach_port_t keyboard, mach_port_t mouse)
{
    size_t from = W.heard;
    keys_hold(keyboard, SHIFT_BIT, D);
    mouse_say(mouse, 1, 0, 0, 0);
    WAIT_FOR(W.heard >= from + 3);
    device_pull(keyboard);
    device_pull(mouse);
    WAIT_FOR(W.heard >= from + 6);
    window_stay(1000); // and D does not repeat
    size_t ups = 0;
    while (from < W.heard) {
        const struct ws_event *event = &W.events[from++ % HEARD_MAX];
        ups += (event->type == WS_EVENT_KEY_UP && event->key_code == ws_key_code(D)) ||
               event->type == WS_EVENT_MOUSE_UP ||
               (event->type == WS_EVENT_FLAGS_CHANGED && event->modifiers == 0);
        CHECK(!event->repeat);
    }
    CHECK(ups == 3);
}

static pid_t server_find(void)
{
    static struct kinfo_proc all[256];
    int what[] = {CTL_KERN, KERN_PROC, KERN_PROC_ALL};
    size_t size = sizeof all;
    if (sysctl(what, 3, all, &size, NULL, 0) != 0)
        return 0;
    for (size_t i = 0; i < size / sizeof *all; i++) {
        if (strcmp(all[i].kp_proc.p_comm, "WindowServer") == 0 && all[i].kp_proc.p_stat != SZOMB)
            return all[i].kp_proc.p_pid;
    }
    return 0;
}

// More than the queue holds, while nobody reads it. What is lost at its end is made good.
static void flood(mach_port_t keyboard)
{
    const pid_t server = server_find();
    size_t from = W.heard;
    keys_hold(keyboard, 0, A);
    WAIT_FOR(W.heard > from);
    CHECK(server != 0 && kill(server, SIGSTOP) == 0);
    for (int i = 0; i < 400; i++)
        keys_hold(keyboard, 0, i % 2 == 0 ? B : A);
    keys_hold(keyboard, SHIFT_BIT, C); // both A and B are up
    CHECK(kill(server, SIGCONT) == 0);
    WAIT_FOR(W.heard >= from + 250);
    window_stay(1000);
    keys_hold(keyboard, SHIFT_BIT, D);
    keys_hold(keyboard, 0, 0);
    window_stay(1000);
    bool down[256] = {false};
    unsigned wrong = 0;
    bool shifted = false;
    CHECK(W.heard - from < HEARD_MAX);
    while (from < W.heard) {
        const struct ws_event *event = &W.events[from++ % HEARD_MAX];
        if (event->type == WS_EVENT_KEY_DOWN || event->type == WS_EVENT_KEY_UP) {
            const bool is_down = event->type == WS_EVENT_KEY_DOWN;
            wrong +=
                event->key_code > 255 || down[event->key_code & 255] != (event->repeat || !is_down);
            down[event->key_code & 255] = is_down;
            shifted |= event->key_code == ws_key_code(D) && event->modifiers == WS_MOD_SHIFT;
        }
    }
    CHECK(wrong == 0 && shifted);
    for (size_t i = 0; i < 256; i++)
        CHECK(!down[i]);
}

static void server_dies(mach_port_t keyboard)
{
    const pid_t server = server_find();
    keys_hold(keyboard, 0, B);
    window_stay(50);
    CHECK(server != 0 && kill(server, SIGKILL) == 0);
    WAIT_FOR(ws_client_state(W.logic) != WS_CLIENT_READY);
    WAIT_FOR(ws_client_state(W.logic) == WS_CLIENT_READY);
    keys_hold(keyboard, 0, 0);
    keyboard_wait(keyboard);
    size_t from = W.heard;
    keys_hold(keyboard, 0, C);
    keys_hold(keyboard, 0, 0);
    WAIT_FOR(W.heard >= from + 2);
    CHECK(heard_key(&from, WS_EVENT_KEY_DOWN, C, 0) && heard_key(&from, WS_EVENT_KEY_UP, C, 0));
}

// The drivers of keyboards start when it has checked in.
static void drivers_start(void)
{
    extern char **environ;
    char *const arguments[] = {"/usr/libexec/kernelmanagerd", NULL};
    pid_t child = 0;
    int status = -1;
    CHECK(posix_spawn(&child, arguments[0], NULL, NULL, arguments, environ) == 0 &&
          waitpid(child, &status, 0) == child && status == 0);
}

int main(void)
{
    static char matching[] =
        "<dict><key>IOProviderClass</key><string>IOHIDResource</string></dict>";
    kern_return_t result = KERN_FAILURE;
    setvbuf(stdout, NULL, _IOLBF, 0);
    CHECK(io_service_get_matching_service_ool(ws_io_main(), matching, sizeof matching, &result,
                                              &resource) == KERN_SUCCESS &&
          result == KERN_SUCCESS && resource != MACH_PORT_NULL);
    drivers_start();
    W.port = ws_port_client_create(&(struct ws_port_client_config){NULL, service_right});
    CHECK(W.port != NULL);
    if (failures == 0) {
        W.logic = ws_port_client_logic(W.port);
        window_open();
        const mach_port_t one = device_new(1, keyboard_descriptor, sizeof keyboard_descriptor, "");
        keyboard_wait(one);
        ten_thousand(one);
        const mach_port_t other =
            device_new(2, keyboard_descriptor, sizeof keyboard_descriptor, "");
        keyboard_wait(other);
        two_keyboards(one, other);
        repeat(one);
        const mach_port_t mouse = mouse_test();
        tablet_test(mouse);
        pull(other, mouse);
        flood(one);
        server_dies(one);
    }
    printf("typist: %lu checks, %lu failed\n", checks, failures);
    printf("typist: done\n");
    fflush(stdout);
    for (;;)
        pause();
}
