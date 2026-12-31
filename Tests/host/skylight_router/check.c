// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// Host checks for the input router, against ws_router.h.

#include "ws_router.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int checks;

#define CHECK(cond)                                                                                \
    do {                                                                                           \
        checks++;                                                                                  \
        if (!(cond)) {                                                                             \
            fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);                        \
            exit(1);                                                                               \
        }                                                                                          \
    } while (0)

// The router object is compiled with malloc, calloc and realloc renamed, so the test
// can make a chosen allocation fail. Normal runs pass straight through.
static unsigned long alloc_calls;
static unsigned long alloc_fail_at;

void *ws_test_malloc(size_t size);
void *ws_test_calloc(size_t n, size_t size);
void *ws_test_realloc(void *ptr, size_t size);

void *ws_test_malloc(size_t size)
{
    alloc_calls++;
    if (alloc_fail_at != 0 && alloc_calls >= alloc_fail_at)
        return NULL;
    return malloc(size);
}

void *ws_test_calloc(size_t n, size_t size)
{
    alloc_calls++;
    if (alloc_fail_at != 0 && alloc_calls >= alloc_fail_at)
        return NULL;
    return calloc(n, size);
}

void *ws_test_realloc(void *ptr, size_t size)
{
    alloc_calls++;
    if (alloc_fail_at != 0 && alloc_calls >= alloc_fail_at)
        return NULL;
    return realloc(ptr, size);
}

// The hooked router object calls ws_test_work(1) for each step it takes over queue items.
static unsigned long long router_work;

void ws_test_work(unsigned long n);

void ws_test_work(unsigned long n)
{
    router_work += n;
}

static const struct ws_rect R1 = {0, 0, 100, 100};
static const struct ws_rect R2 = {200, 0, 100, 100};
static const struct ws_rect R3 = {400, 0, 100, 100};

static struct ws_input ptr(double x, double y, double dx, double dy, uint64_t t)
{
    struct ws_input in;
    memset(&in, 0, sizeof(in));
    in.type = WS_INPUT_POINTER;
    in.x = x;
    in.y = y;
    in.delta_x = dx;
    in.delta_y = dy;
    in.time_ns = t;
    return in;
}

static struct ws_input btn(unsigned b, int down, uint64_t t)
{
    struct ws_input in;
    memset(&in, 0, sizeof(in));
    in.type = WS_INPUT_BUTTON;
    in.button = (uint16_t)b;
    in.down = (uint8_t)(down ? 1 : 0);
    in.time_ns = t;
    return in;
}

static struct ws_input scr(double dx, double dy, uint64_t t)
{
    struct ws_input in;
    memset(&in, 0, sizeof(in));
    in.type = WS_INPUT_SCROLL;
    in.delta_x = dx;
    in.delta_y = dy;
    in.time_ns = t;
    return in;
}

static struct ws_input key(int down, uint16_t code, uint64_t t)
{
    struct ws_input in;
    memset(&in, 0, sizeof(in));
    in.type = WS_INPUT_KEY;
    in.key_code = code;
    in.down = (uint8_t)(down ? 1 : 0);
    in.time_ns = t;
    return in;
}

static struct ws_input mods(uint32_t m, uint16_t code, uint64_t t)
{
    struct ws_input in;
    memset(&in, 0, sizeof(in));
    in.type = WS_INPUT_MODIFIERS;
    in.modifiers = m;
    in.key_code = code;
    in.time_ns = t;
    return in;
}

static int drain(struct ws_router *r, ws_client_id c, struct ws_event *out, int max)
{
    int n = 0;
    while (n < max && ws_router_next(r, c, &out[n]))
        n++;
    return n;
}

static uint64_t ms(uint64_t n)
{
    return n * UINT64_C(1000000);
}

static void test_click_counts(void)
{
    struct ws_router *r = ws_router_create(NULL);
    CHECK(r != NULL);
    struct ws_target ts[1] = {{1, 1, R1, false}};
    struct ws_event ev[16];
    struct ws_input in;
    CHECK(ws_router_activate(r, 1, 1) == WS_OK);
    in = ptr(10, 10, 10, 10, 1000);
    CHECK(ws_router_input(r, &in, ts, 1) == WS_OK);
    int n = drain(r, 1, ev, 16);
    CHECK(n == 3);
    CHECK(ev[0].type == WS_EVENT_APP_ACTIVATED && ev[0].window == 0);
    CHECK(ev[1].type == WS_EVENT_MOUSE_ENTERED && ev[1].window == 1);
    CHECK(ev[2].type == WS_EVENT_MOUSE_MOVED && ev[2].window == 1);
    for (int i = 1; i < n; i++)
        CHECK(ev[i].number > ev[i - 1].number);
    uint64_t t = 1000000000ULL;
    for (uint16_t want = 1; want <= 4; want++) {
        uint64_t dt = ms(200) * (uint64_t)(want - 1);
        in = btn(0, 1, t + dt);
        CHECK(ws_router_input(r, &in, ts, 1) == WS_OK);
        in = btn(0, 0, t + dt + ms(10));
        CHECK(ws_router_input(r, &in, ts, 1) == WS_OK);
        n = drain(r, 1, ev, 16);
        CHECK(n == 2);
        CHECK(ev[0].type == WS_EVENT_MOUSE_DOWN && ev[0].click_count == want);
        CHECK(ev[1].type == WS_EVENT_MOUSE_UP && ev[1].click_count == want);
    }
    // One nanosecond past double_click_ns counts 1 again.
    uint64_t last = t + ms(600);
    in = btn(0, 1, last + ms(500) + 1);
    CHECK(ws_router_input(r, &in, ts, 1) == WS_OK);
    in = btn(0, 0, last + ms(500) + 2);
    CHECK(ws_router_input(r, &in, ts, 1) == WS_OK);
    n = drain(r, 1, ev, 16);
    CHECK(n == 2 && ev[0].click_count == 1 && ev[1].click_count == 1);
    // Further than click_slop from the last down counts 1.
    in = ptr(20, 10, 10, 0, last + ms(510));
    CHECK(ws_router_input(r, &in, ts, 1) == WS_OK);
    drain(r, 1, ev, 16);
    in = btn(0, 1, last + ms(520));
    CHECK(ws_router_input(r, &in, ts, 1) == WS_OK);
    in = btn(0, 0, last + ms(530));
    CHECK(ws_router_input(r, &in, ts, 1) == WS_OK);
    n = drain(r, 1, ev, 16);
    CHECK(n == 2 && ev[0].click_count == 1 && ev[1].click_count == 1);
    // Another button keeps its own count.
    in = btn(1, 1, last + ms(600));
    CHECK(ws_router_input(r, &in, ts, 1) == WS_OK);
    in = btn(1, 0, last + ms(610));
    CHECK(ws_router_input(r, &in, ts, 1) == WS_OK);
    drain(r, 1, ev, 16);
    in = btn(0, 1, last + ms(620));
    CHECK(ws_router_input(r, &in, ts, 1) == WS_OK);
    in = btn(0, 0, last + ms(630));
    CHECK(ws_router_input(r, &in, ts, 1) == WS_OK);
    n = drain(r, 1, ev, 16);
    CHECK(n == 2 && ev[0].click_count == 2 && ev[1].click_count == 2);
    ws_router_destroy(r);
}

static void test_another_window(void)
{
    struct ws_router *r = ws_router_create(NULL);
    CHECK(r != NULL);
    struct ws_target ts[2] = {{1, 1, R1, false}, {2, 1, R2, false}};
    struct ws_event ev[16];
    struct ws_input in;
    ws_router_activate(r, 1, 1);
    in = ptr(10, 10, 10, 10, 1000);
    CHECK(ws_router_input(r, &in, ts, 2) == WS_OK);
    in = btn(0, 1, ms(100));
    CHECK(ws_router_input(r, &in, ts, 2) == WS_OK);
    in = btn(0, 0, ms(110));
    CHECK(ws_router_input(r, &in, ts, 2) == WS_OK);
    in = btn(0, 1, ms(200));
    CHECK(ws_router_input(r, &in, ts, 2) == WS_OK);
    in = btn(0, 0, ms(210));
    CHECK(ws_router_input(r, &in, ts, 2) == WS_OK);
    drain(r, 1, ev, 16);
    in = ptr(210, 10, 200, 0, ms(220));
    CHECK(ws_router_input(r, &in, ts, 2) == WS_OK);
    drain(r, 1, ev, 16);
    in = btn(0, 1, ms(230));
    CHECK(ws_router_input(r, &in, ts, 2) == WS_OK);
    in = btn(0, 0, ms(240));
    CHECK(ws_router_input(r, &in, ts, 2) == WS_OK);
    int n = drain(r, 1, ev, 16);
    CHECK(n == 2);
    CHECK(ev[0].type == WS_EVENT_MOUSE_DOWN && ev[0].window == 2);
    CHECK(ev[0].click_count == 1 && ev[1].click_count == 1);
    ws_router_destroy(r);
}

static void test_drag_and_zero(void)
{
    struct ws_router *r = ws_router_create(NULL);
    CHECK(r != NULL);
    struct ws_target ts[1] = {{1, 1, R1, false}};
    struct ws_event ev[16];
    struct ws_input in;
    ws_router_activate(r, 1, 1);
    in = ptr(10, 10, 10, 10, 1000);
    CHECK(ws_router_input(r, &in, ts, 1) == WS_OK);
    in = btn(0, 1, ms(100));
    CHECK(ws_router_input(r, &in, ts, 1) == WS_OK);
    in = ptr(30, 10, 20, 0, ms(110));
    CHECK(ws_router_input(r, &in, ts, 1) == WS_OK);
    in = ptr(10, 10, -20, 0, ms(120));
    CHECK(ws_router_input(r, &in, ts, 1) == WS_OK);
    in = btn(0, 0, ms(130));
    CHECK(ws_router_input(r, &in, ts, 1) == WS_OK);
    int n = drain(r, 1, ev, 16);
    CHECK(n == 6);
    CHECK(ev[0].type == WS_EVENT_APP_ACTIVATED);
    CHECK(ev[1].type == WS_EVENT_MOUSE_ENTERED);
    CHECK(ev[2].type == WS_EVENT_MOUSE_MOVED);
    CHECK(ev[3].type == WS_EVENT_MOUSE_DOWN && ev[3].click_count == 1);
    CHECK(ev[4].type == WS_EVENT_MOUSE_DRAGGED && ev[4].click_count == 1);
    CHECK(ev[4].delta_x == 0.0 && ev[4].x == 10.0);
    CHECK(ev[5].type == WS_EVENT_MOUSE_UP && ev[5].click_count == 0);
    in = btn(0, 1, ms(200));
    CHECK(ws_router_input(r, &in, ts, 1) == WS_OK);
    in = btn(0, 0, ms(210));
    CHECK(ws_router_input(r, &in, ts, 1) == WS_OK);
    n = drain(r, 1, ev, 16);
    CHECK(n == 2 && ev[0].click_count == 1 && ev[1].click_count == 1);
    ws_router_destroy(r);
}

static void test_unread_then_read(void)
{
    struct ws_router *r = ws_router_create(NULL);
    CHECK(r != NULL);
    struct ws_target ts[1] = {{1, 1, R1, false}};
    struct ws_event ev[16];
    struct ws_input in;
    ws_router_activate(r, 1, 1);
    in = ptr(10, 10, 10, 10, 1000);
    CHECK(ws_router_input(r, &in, ts, 1) == WS_OK);
    drain(r, 1, ev, 16);
    uint64_t t0 = UINT64_C(1000000000);
    for (int i = 0; i < 12; i++) {
        in = ptr(10, 20 + i, 0, 1, t0 + (uint64_t)i * UINT64_C(1000000000));
        in.modifiers = (uint32_t)(i & 1); // alternate so moves do not join
        CHECK(ws_router_input(r, &in, ts, 1) == WS_OK);
    }
    CHECK(ws_router_pending(r, 1) == 12);
    int n = drain(r, 1, ev, 16);
    CHECK(n == 12);
    for (int i = 0; i < 12; i++) {
        CHECK(ev[i].type == WS_EVENT_MOUSE_MOVED);
        CHECK(ev[i].time_ns == t0 + (uint64_t)i * UINT64_C(1000000000));
        if (i > 0)
            CHECK(ev[i].number > ev[i - 1].number);
    }
    CHECK(ws_router_pending(r, 1) == 0);
    ws_router_destroy(r);
}

static void test_capture_outside(void)
{
    struct ws_router *r = ws_router_create(NULL);
    CHECK(r != NULL);
    struct ws_target ts[1] = {{1, 1, R1, false}};
    struct ws_event ev[16];
    struct ws_input in;
    ws_router_activate(r, 1, 1);
    in = ptr(90, 90, 90, 90, 1000);
    CHECK(ws_router_input(r, &in, ts, 1) == WS_OK);
    drain(r, 1, ev, 16);
    in = btn(0, 1, ms(100));
    CHECK(ws_router_input(r, &in, ts, 1) == WS_OK);
    in = ptr(150, 50, 60, -40, ms(110));
    CHECK(ws_router_input(r, &in, ts, 1) == WS_OK);
    in = btn(0, 0, ms(120));
    CHECK(ws_router_input(r, &in, ts, 1) == WS_OK);
    int n = drain(r, 1, ev, 16);
    CHECK(n == 4);
    CHECK(ev[0].type == WS_EVENT_MOUSE_DOWN && ev[0].click_count == 1);
    CHECK(ev[1].type == WS_EVENT_MOUSE_DRAGGED && ev[1].window == 1);
    CHECK(ev[1].x == 150 && ev[1].y == 50 && ev[1].window_x == 150 && ev[1].window_y == 50);
    CHECK(ev[1].delta_x == 60 && ev[1].delta_y == -40 && ev[1].button == 0);
    CHECK(ev[2].type == WS_EVENT_MOUSE_UP && ev[2].click_count == 0);
    CHECK(ev[2].x == 150 && ev[2].window_x == 150);
    CHECK(ev[3].type == WS_EVENT_MOUSE_EXITED && ev[3].window == 1);
    CHECK(ev[3].time_ns == ms(120));
    ws_router_destroy(r);
}

static void test_second_button(void)
{
    struct ws_router *r = ws_router_create(NULL);
    CHECK(r != NULL);
    struct ws_target ts[1] = {{1, 1, R1, false}};
    struct ws_event ev[16];
    struct ws_input in;
    ws_router_activate(r, 1, 1);
    in = ptr(10, 10, 10, 10, 1000);
    CHECK(ws_router_input(r, &in, ts, 1) == WS_OK);
    drain(r, 1, ev, 16);
    in = btn(0, 1, ms(100));
    CHECK(ws_router_input(r, &in, ts, 1) == WS_OK);
    in = btn(1, 1, ms(105));
    CHECK(ws_router_input(r, &in, ts, 1) == WS_OK);
    in = ptr(15, 12, 5, 2, ms(110));
    CHECK(ws_router_input(r, &in, ts, 1) == WS_OK);
    in = btn(1, 0, ms(120));
    CHECK(ws_router_input(r, &in, ts, 1) == WS_OK);
    in = btn(0, 0, ms(130));
    CHECK(ws_router_input(r, &in, ts, 1) == WS_OK);
    int n = drain(r, 1, ev, 16);
    CHECK(n == 5);
    CHECK(ev[0].type == WS_EVENT_MOUSE_DOWN && ev[0].button == 0);
    CHECK(ev[1].type == WS_EVENT_MOUSE_DOWN && ev[1].button == 1 && ev[1].window == 1);
    CHECK(ev[1].click_count == 1);
    CHECK(ev[2].type == WS_EVENT_MOUSE_DRAGGED && ev[2].button == 0 && ev[2].window == 1);
    CHECK(ev[3].type == WS_EVENT_MOUSE_UP && ev[3].button == 1 && ev[3].window == 1);
    CHECK(ev[4].type == WS_EVENT_MOUSE_UP && ev[4].button == 0 && ev[4].window == 1);
    CHECK(ev[3].click_count == 0 && ev[4].click_count == 0);
    ws_router_destroy(r);
}

static void test_press_nothing(void)
{
    struct ws_router *r = ws_router_create(NULL);
    CHECK(r != NULL);
    struct ws_target ts[1] = {{1, 1, R1, false}};
    struct ws_event ev[16];
    struct ws_input in;
    ws_router_activate(r, 1, 1);
    drain(r, 1, ev, 16);
    in = ptr(500, 500, 500, 500, 1000);
    CHECK(ws_router_input(r, &in, ts, 1) == WS_OK);
    CHECK(ws_router_pending(r, 1) == 0);
    in = btn(0, 1, ms(100));
    CHECK(ws_router_input(r, &in, ts, 1) == WS_OK);
    in = ptr(10, 10, -490, -490, ms(110));
    CHECK(ws_router_input(r, &in, ts, 1) == WS_OK);
    CHECK(ws_router_pending(r, 1) == 0);
    CHECK(ws_router_active(r) == 1);
    in = btn(0, 0, ms(120));
    CHECK(ws_router_input(r, &in, ts, 1) == WS_OK);
    int n = drain(r, 1, ev, 16);
    CHECK(n == 1);
    CHECK(ev[0].type == WS_EVENT_MOUSE_ENTERED && ev[0].window == 1);
    CHECK(ev[0].time_ns == ms(120));
    CHECK(ws_router_dropped(r, 1) == 0);
    ws_router_destroy(r);
}

static void test_activation_order(void)
{
    struct ws_router *r = ws_router_create(NULL);
    CHECK(r != NULL);
    struct ws_target ts[1] = {{1, 1, R1, false}};
    struct ws_event ev[16];
    struct ws_input in;
    CHECK(ws_router_activate(r, 2, 100) == WS_OK);
    in = ptr(10, 10, 10, 10, 1000);
    CHECK(ws_router_input(r, &in, ts, 1) == WS_OK);
    in = btn(0, 1, ms(100));
    CHECK(ws_router_input(r, &in, ts, 1) == WS_OK);
    CHECK(ws_router_active(r) == 1);
    int n = drain(r, 2, ev, 16);
    CHECK(n == 2);
    CHECK(ev[0].type == WS_EVENT_APP_ACTIVATED);
    CHECK(ev[1].type == WS_EVENT_APP_DEACTIVATED && ev[1].window == 0);
    n = drain(r, 1, ev, 16);
    CHECK(n == 4);
    CHECK(ev[0].type == WS_EVENT_MOUSE_ENTERED);
    CHECK(ev[1].type == WS_EVENT_MOUSE_MOVED);
    CHECK(ev[2].type == WS_EVENT_APP_ACTIVATED);
    CHECK(ev[3].type == WS_EVENT_MOUSE_DOWN && ev[3].window == 1);
    CHECK(ev[3].number > ev[2].number && ev[2].number > ev[1].number);
    in = btn(0, 0, ms(110));
    CHECK(ws_router_input(r, &in, ts, 1) == WS_OK);
    n = drain(r, 1, ev, 16);
    CHECK(n == 1 && ev[0].type == WS_EVENT_MOUSE_UP);
    ws_router_destroy(r);
}

static void test_keys(void)
{
    struct ws_router *r = ws_router_create(NULL);
    CHECK(r != NULL);
    struct ws_target ts[1] = {{1, 1, R1, false}};
    struct ws_event ev[16];
    struct ws_input in;
    CHECK(ws_router_set_key_window(r, 1, 77) == WS_OK);
    CHECK(ws_router_activate(r, 1, ms(1)) == WS_OK);
    drain(r, 1, ev, 16);
    in = key(1, 0x0b, ms(200));
    in.repeat = 1;
    CHECK(ws_router_input(r, &in, ts, 1) == WS_OK);
    in = key(0, 0x0b, ms(210));
    in.repeat = 1;
    CHECK(ws_router_input(r, &in, ts, 1) == WS_OK);
    in = mods(2, 0x38, ms(220));
    CHECK(ws_router_input(r, &in, ts, 1) == WS_OK);
    int n = drain(r, 1, ev, 16);
    CHECK(n == 3);
    CHECK(ev[0].type == WS_EVENT_KEY_DOWN && ev[0].window == 77 && ev[0].key_code == 0x0b);
    CHECK(ev[0].repeat == 1);
    CHECK(ev[1].type == WS_EVENT_KEY_UP && ev[1].window == 77 && ev[1].repeat == 0);
    CHECK(ev[2].type == WS_EVENT_FLAGS_CHANGED && ev[2].window == 77);
    CHECK(ev[2].modifiers == 2 && ev[2].key_code == 0x38);
    // A key release goes to the client active at that moment.
    in = key(1, 0x04, ms(300));
    CHECK(ws_router_input(r, &in, ts, 1) == WS_OK);
    n = drain(r, 1, ev, 16);
    CHECK(n == 1 && ev[0].type == WS_EVENT_KEY_DOWN && ev[0].window == 77);
    CHECK(ws_router_activate(r, 2, ms(310)) == WS_OK);
    drain(r, 1, ev, 16);
    drain(r, 2, ev, 16);
    in = key(0, 0x04, ms(320));
    CHECK(ws_router_input(r, &in, ts, 1) == WS_OK);
    n = drain(r, 2, ev, 16);
    CHECK(n == 1 && ev[0].type == WS_EVENT_KEY_UP && ev[0].window == 0);
    // With no active client keys are dropped.
    CHECK(ws_router_activate(r, 0, ms(400)) == WS_OK);
    drain(r, 2, ev, 16);
    in = key(1, 0x04, ms(410));
    CHECK(ws_router_input(r, &in, ts, 1) == WS_OK);
    CHECK(ws_router_pending(r, 1) == 0);
    CHECK(ws_router_pending(r, 2) == 0);
    ws_router_destroy(r);
}

static void test_scroll_inactive(void)
{
    struct ws_router *r = ws_router_create(NULL);
    CHECK(r != NULL);
    struct ws_target ts[1] = {{1, 1, R1, false}};
    struct ws_event ev[16];
    struct ws_input in;
    CHECK(ws_router_activate(r, 2, 100) == WS_OK);
    in = ptr(10, 10, 10, 10, 1000);
    CHECK(ws_router_input(r, &in, ts, 1) == WS_OK);
    drain(r, 1, ev, 16);
    drain(r, 2, ev, 16);
    in = scr(1, 2, ms(200));
    in.phase = 4;
    in.momentum_phase = 5;
    in.modifiers = 6;
    CHECK(ws_router_input(r, &in, ts, 1) == WS_OK);
    int n = drain(r, 1, ev, 16);
    CHECK(n == 1);
    CHECK(ev[0].type == WS_EVENT_SCROLL && ev[0].window == 1);
    CHECK(ev[0].delta_x == 1 && ev[0].delta_y == 2);
    CHECK(ev[0].phase == 4 && ev[0].momentum_phase == 5);
    CHECK(ev[0].modifiers == 6);
    CHECK(ev[0].x == 10 && ev[0].window_x == 10 && ev[0].window_y == 10);
    CHECK(ws_router_active(r) == 2);
    ws_router_destroy(r);
}

static void test_window_gone_capture(void)
{
    struct ws_target ts[1] = {{1, 1, R1, false}};
    struct ws_event ev[16];
    struct ws_input in;

    // DOWN already taken: its UP still comes, with the window's number.
    struct ws_router *r = ws_router_create(NULL);
    CHECK(r != NULL);
    ws_router_activate(r, 1, 1);
    in = ptr(10, 10, 10, 10, 1000);
    CHECK(ws_router_input(r, &in, ts, 1) == WS_OK);
    in = btn(0, 1, ms(100));
    CHECK(ws_router_input(r, &in, ts, 1) == WS_OK);
    int n = drain(r, 1, ev, 16);
    CHECK(n == 4 && ev[3].type == WS_EVENT_MOUSE_DOWN);
    ws_router_windows_gone(r, 1, &(ws_window_id){1}, 1);
    in = ptr(20, 20, 10, 10, ms(110));
    CHECK(ws_router_input(r, &in, NULL, 0) == WS_OK);
    CHECK(ws_router_pending(r, 1) == 0); // the capture is "nothing" now
    in = btn(0, 0, ms(120));
    CHECK(ws_router_input(r, &in, NULL, 0) == WS_OK);
    n = drain(r, 1, ev, 16);
    CHECK(n == 1);
    CHECK(ev[0].type == WS_EVENT_MOUSE_UP && ev[0].window == 1);
    CHECK(ev[0].x == 20 && ev[0].window_x == 20 && ev[0].window_y == 20);
    CHECK(ev[0].click_count == 0);
    ws_router_destroy(r);

    // DOWN not taken: the queued DOWN goes, and its UP is never sent.
    r = ws_router_create(NULL);
    CHECK(r != NULL);
    ws_router_activate(r, 1, 1);
    in = ptr(10, 10, 10, 10, 1000);
    CHECK(ws_router_input(r, &in, ts, 1) == WS_OK);
    in = btn(0, 1, ms(100));
    CHECK(ws_router_input(r, &in, ts, 1) == WS_OK);
    ws_router_windows_gone(r, 1, &(ws_window_id){1}, 1);
    CHECK(ws_router_pending(r, 1) == 1); // only the ACTIVATED event stays
    in = btn(0, 0, ms(120));
    CHECK(ws_router_input(r, &in, NULL, 0) == WS_OK);
    CHECK(ws_router_pending(r, 1) == 1);
    n = drain(r, 1, ev, 16);
    CHECK(n == 1 && ev[0].type == WS_EVENT_APP_ACTIVATED);
    ws_router_destroy(r);
}

static void test_window_gone_queue(void)
{
    struct ws_target ts[2] = {{1, 1, R1, false}, {2, 2, R2, false}};
    struct ws_event ev[16];
    struct ws_input in;

    // EXITED whose ENTERED is still queued goes with it.
    struct ws_router *r = ws_router_create(NULL);
    CHECK(r != NULL);
    ws_router_activate(r, 1, 1);
    drain(r, 1, ev, 16);
    in = ptr(10, 10, 10, 10, 1000);
    CHECK(ws_router_input(r, &in, ts, 2) == WS_OK);
    in = ptr(210, 10, 200, 0, ms(100));
    CHECK(ws_router_input(r, &in, ts, 2) == WS_OK);
    ws_router_windows_gone(r, 1, &(ws_window_id){1}, 1);
    CHECK(ws_router_pending(r, 1) == 0);
    ws_router_destroy(r);

    // EXITED whose ENTERED was taken stays.
    r = ws_router_create(NULL);
    CHECK(r != NULL);
    ws_router_activate(r, 1, 1);
    drain(r, 1, ev, 16);
    in = ptr(10, 10, 10, 10, 1000);
    CHECK(ws_router_input(r, &in, ts, 2) == WS_OK);
    int n = drain(r, 1, ev, 16);
    CHECK(n == 2 && ev[0].type == WS_EVENT_MOUSE_ENTERED && ev[1].type == WS_EVENT_MOUSE_MOVED);
    in = ptr(210, 10, 200, 0, ms(100));
    CHECK(ws_router_input(r, &in, ts, 2) == WS_OK);
    ws_router_windows_gone(r, 1, &(ws_window_id){1}, 1);
    n = drain(r, 1, ev, 16);
    CHECK(n == 1 && ev[0].type == WS_EVENT_MOUSE_EXITED && ev[0].window == 1);
    ws_router_destroy(r);

    // Key window cleared.
    r = ws_router_create(NULL);
    CHECK(r != NULL);
    CHECK(ws_router_set_key_window(r, 1, 1) == WS_OK);
    CHECK(ws_router_activate(r, 1, 1) == WS_OK);
    drain(r, 1, ev, 16);
    ws_router_windows_gone(r, 1, &(ws_window_id){1}, 1);
    in = key(1, 0x00, ms(100));
    CHECK(ws_router_input(r, &in, ts, 2) == WS_OK);
    n = drain(r, 1, ev, 16);
    CHECK(n == 1 && ev[0].type == WS_EVENT_KEY_DOWN && ev[0].window == 0);
    ws_router_destroy(r);
}

// Removing a gone window walks its client's queue a bounded number of times, not once per
// queued event.
static void test_window_gone_work(void)
{
    enum { PAIRS = 1200 };
    struct ws_router *r = ws_router_create(NULL);
    CHECK(r != NULL);
    struct ws_target ts[1] = {{1, 1, R1, false}};
    struct ws_event ev[8];
    struct ws_input in;
    CHECK(ws_router_activate(r, 1, 1) == WS_OK);
    in = ptr(10, 10, 10, 10, 1000);
    CHECK(ws_router_input(r, &in, ts, 1) == WS_OK);
    drain(r, 1, ev, 8);
    for (int i = 0; i < PAIRS; i++) {
        in = ptr(500, 500, 490, 490, ms(10 + (uint64_t)i * 2));
        CHECK(ws_router_input(r, &in, ts, 1) == WS_OK);
        in = ptr(10, 10, -490, -490, ms(11 + (uint64_t)i * 2));
        CHECK(ws_router_input(r, &in, ts, 1) == WS_OK);
    }
    // Each round leaves an EXITED, an ENTERED and a MOVED for window 1 queued.
    size_t pending = ws_router_pending(r, 1);
    CHECK(pending == (size_t)PAIRS * 3);
    router_work = 0;
    ws_router_windows_gone(r, 1, &(ws_window_id){1}, 1);
    // Only the first EXITED stays: its ENTERED was taken by the client.
    CHECK(ws_router_pending(r, 1) == 1);
    CHECK(ws_router_next(r, 1, &ev[0]));
    CHECK(ev[0].type == WS_EVENT_MOUSE_EXITED && ev[0].window == 1);
    CHECK(router_work <= (unsigned long long)pending * 16);
    ws_router_destroy(r);

    // Many windows cost one walk, and windows without events not even that of another client.
    r = ws_router_create(NULL);
    CHECK(r != NULL);
    static ws_window_id many[1024];
    struct ws_target two[2] = {{501, 1, R1, false}, {2000, 1, R2, false}};
    for (ws_window_id i = 0; i < 1024; i++)
        many[i] = i + 1;
    CHECK(ws_router_activate(r, 1, 1) == WS_OK);
    for (int i = 0; i < PAIRS; i++) {
        in = ptr(10, 10, 0, 0, ms(10 + (uint64_t)i * 2));
        CHECK(ws_router_input(r, &in, two, 2) == WS_OK);
        in = ptr(210, 10, 0, 0, ms(11 + (uint64_t)i * 2));
        CHECK(ws_router_input(r, &in, two, 2) == WS_OK);
    }
    pending = ws_router_pending(r, 1);
    router_work = 0;
    ws_router_windows_gone(r, 2, many, 1024);
    CHECK(ws_router_pending(r, 1) == pending && router_work == 0);
    ws_router_windows_gone(r, 1, many, 1024);
    CHECK(router_work <= (unsigned long long)pending * 16);
    size_t left = 0;
    while (ws_router_next(r, 1, &ev[0])) {
        CHECK(ev[0].window != 501);
        left++;
    }
    CHECK(left >= (size_t)PAIRS && left < pending);
    ws_router_destroy(r);

    // With no memory for the number set, the same result through the in-place scan.
    r = ws_router_create(NULL);
    CHECK(r != NULL);
    CHECK(ws_router_activate(r, 1, 1) == WS_OK);
    in = ptr(10, 10, 10, 10, 1000);
    CHECK(ws_router_input(r, &in, ts, 1) == WS_OK);
    drain(r, 1, ev, 8);
    for (int i = 0; i < 200; i++) {
        in = ptr(500, 500, 490, 490, ms(10 + (uint64_t)i * 2));
        CHECK(ws_router_input(r, &in, ts, 1) == WS_OK);
        in = ptr(10, 10, -490, -490, ms(11 + (uint64_t)i * 2));
        CHECK(ws_router_input(r, &in, ts, 1) == WS_OK);
    }
    alloc_calls = 0;
    alloc_fail_at = 1;
    ws_router_windows_gone(r, 1, &(ws_window_id){1}, 1);
    alloc_fail_at = 0;
    CHECK(ws_router_pending(r, 1) == 1);
    CHECK(ws_router_next(r, 1, &ev[0]));
    CHECK(ev[0].type == WS_EVENT_MOUSE_EXITED && ev[0].window == 1);
    ws_router_destroy(r);
}

// The key that closes a window comes up after it: the KEY_UP is due when the press was taken.
static void test_window_gone_key(bool memory)
{
    struct ws_event ev[4];
    struct ws_router *r = ws_router_create(NULL);
    CHECK(r != NULL);
    CHECK(ws_router_activate(r, 1, 1) == WS_OK);
    CHECK(ws_router_set_key_window(r, 1, 7) == WS_OK);
    drain(r, 1, ev, 4);
    struct ws_input in = key(1, 0x35, ms(1));
    CHECK(ws_router_input(r, &in, NULL, 0) == WS_OK);
    CHECK(drain(r, 1, ev, 4) == 1 && ev[0].type == WS_EVENT_KEY_DOWN);
    in = key(0, 0x35, ms(2));
    CHECK(ws_router_input(r, &in, NULL, 0) == WS_OK);
    // Another key whose press waits as well: both go.
    in = key(1, 0x24, ms(3));
    CHECK(ws_router_input(r, &in, NULL, 0) == WS_OK);
    in = key(0, 0x24, ms(4));
    CHECK(ws_router_input(r, &in, NULL, 0) == WS_OK);
    alloc_calls = 0;
    alloc_fail_at = memory ? 0 : 1;
    ws_router_windows_gone(r, 1, &(ws_window_id){7}, 1);
    alloc_fail_at = 0;
    CHECK(drain(r, 1, ev, 4) == 1);
    CHECK(ev[0].type == WS_EVENT_KEY_UP && ev[0].key_code == 0x35 && ev[0].window == 7);
    ws_router_destroy(r);
}

static void test_client_gone_capture(void)
{
    struct ws_target ts[1] = {{1, 1, R1, false}};
    struct ws_event ev[16];
    struct ws_input in;
    struct ws_router *r = ws_router_create(NULL);
    CHECK(r != NULL);
    ws_router_activate(r, 1, 1);
    in = ptr(10, 10, 10, 10, 1000);
    CHECK(ws_router_input(r, &in, ts, 1) == WS_OK);
    in = btn(0, 1, ms(100));
    CHECK(ws_router_input(r, &in, ts, 1) == WS_OK);
    drain(r, 1, ev, 16);
    in = scr(1, 1, ms(105));
    CHECK(ws_router_input(r, &in, ts, 1) == WS_OK);
    CHECK(ws_router_pending(r, 1) == 1);
    ws_router_client_gone(r, 1);
    CHECK(ws_router_active(r) == 0);
    CHECK(ws_router_pending(r, 1) == 0);
    CHECK(ws_router_dropped(r, 1) == 0);
    in = ptr(30, 30, 20, 20, ms(110));
    CHECK(ws_router_input(r, &in, NULL, 0) == WS_OK);
    in = btn(0, 0, ms(120));
    CHECK(ws_router_input(r, &in, NULL, 0) == WS_OK);
    CHECK(ws_router_pending(r, 1) == 0);
    CHECK(ws_router_pending(r, 2) == 0);
    ws_router_destroy(r);
}

static void test_ignores_mouse(void)
{
    struct ws_router *r = ws_router_create(NULL);
    CHECK(r != NULL);
    struct ws_target ts[2] = {{5, 5, R1, true}, {1, 1, R1, false}};
    struct ws_event ev[16];
    struct ws_input in;
    ws_router_activate(r, 1, 1);
    drain(r, 1, ev, 16);
    in = ptr(10, 10, 10, 10, 1000);
    CHECK(ws_router_input(r, &in, ts, 2) == WS_OK);
    int n = drain(r, 1, ev, 16);
    CHECK(n == 2 && ev[0].type == WS_EVENT_MOUSE_ENTERED && ev[0].window == 1);
    in = btn(0, 1, ms(100));
    CHECK(ws_router_input(r, &in, ts, 2) == WS_OK);
    n = drain(r, 1, ev, 16);
    CHECK(n == 1 && ev[0].type == WS_EVENT_MOUSE_DOWN && ev[0].window == 1);
    ws_router_destroy(r);
}

static void test_full_queue(void)
{
    struct ws_router_config cfg = {0, 0, 4};
    struct ws_router *r = ws_router_create(&cfg);
    CHECK(r != NULL);
    struct ws_target ts[1] = {{1, 1, R1, false}};
    struct ws_event ev[16];
    struct ws_input in;
    CHECK(ws_router_activate(r, 1, 1) == WS_OK);
    in = ptr(10, 10, 10, 10, 1000);
    CHECK(ws_router_input(r, &in, ts, 1) == WS_OK);
    int n = drain(r, 1, ev, 16);
    // APP_ACTIVATED, ENTERED (with its kept place): the place kept for an APP_ event and
    // the kept place for EXITED leave no room for MOVED, which drops.
    CHECK(n == 2);
    CHECK(ev[0].type == WS_EVENT_APP_ACTIVATED);
    CHECK(ev[1].type == WS_EVENT_MOUSE_ENTERED);
    CHECK(ws_router_dropped(r, 1) == 1);
    in = ptr(500, 500, 490, 490, ms(100));
    CHECK(ws_router_input(r, &in, ts, 1) == WS_OK);
    n = drain(r, 1, ev, 16);
    CHECK(n == 1 && ev[0].type == WS_EVENT_MOUSE_EXITED);
    in = ptr(10, 10, -490, -490, ms(110));
    CHECK(ws_router_input(r, &in, ts, 1) == WS_OK);
    // ENTERED with its kept place and MOVED take every normal place the limit leaves; a
    // scroll makes room by evicting the oldest MOVED, not by dropping.
    in = scr(1, 0, ms(120));
    CHECK(ws_router_input(r, &in, ts, 1) == WS_OK);
    CHECK(ws_router_dropped(r, 1) == 1);
    CHECK(ws_router_pending(r, 1) == 2);
    // A scroll of the same phase joins the one waiting: distance adds, place count stays.
    in = scr(1, 0, ms(130));
    CHECK(ws_router_input(r, &in, ts, 1) == WS_OK);
    CHECK(ws_router_pending(r, 1) == 2);
    // A new phase joins nothing; a repeated key down evicts the oldest scroll, and once
    // nothing evictable is left the next repeat drops.
    in = scr(4, 0, ms(140));
    in.phase = 1;
    CHECK(ws_router_input(r, &in, ts, 1) == WS_OK);
    CHECK(ws_router_dropped(r, 1) == 1);
    CHECK(ws_router_pending(r, 1) == 2);
    in = key(1, 0x30, ms(150));
    in.repeat = 1;
    CHECK(ws_router_input(r, &in, ts, 1) == WS_OK);
    in = key(1, 0x30, ms(160));
    in.repeat = 1;
    CHECK(ws_router_input(r, &in, ts, 1) == WS_OK);
    CHECK(ws_router_dropped(r, 1) == 2);
    n = drain(r, 1, ev, 16);
    CHECK(n == 2);
    CHECK(ev[0].type == WS_EVENT_MOUSE_ENTERED);
    CHECK(ev[1].type == WS_EVENT_KEY_DOWN && ev[1].repeat == 1);
    ws_router_destroy(r);

    // An ENTERED with its EXITED queued is dropped together when it must make room.
    struct ws_router_config cfg3 = {0, 0, 3};
    r = ws_router_create(&cfg3);
    CHECK(r != NULL);
    struct ws_target ts2[2] = {{1, 1, R1, false}, {3, 1, R3, false}};
    CHECK(ws_router_activate(r, 1, 1) == WS_OK);
    drain(r, 1, ev, 16);
    in = ptr(10, 10, 10, 10, 1000);
    CHECK(ws_router_input(r, &in, ts2, 2) == WS_OK);
    in = ptr(410, 10, 400, 0, ms(100));
    CHECK(ws_router_input(r, &in, ts2, 2) == WS_OK);
    CHECK(ws_router_dropped(r, 1) == 2);
    n = drain(r, 1, ev, 16);
    CHECK(n == 1);
    CHECK(ev[0].type == WS_EVENT_MOUSE_ENTERED && ev[0].window == 3);
    ws_router_destroy(r);
}

static void test_scene_changed(void)
{
    struct ws_router *r = ws_router_create(NULL);
    CHECK(r != NULL);
    struct ws_target ts[1] = {{1, 1, R1, false}};
    struct ws_event ev[16];
    struct ws_input in;
    ws_router_activate(r, 1, 1);
    in = ptr(10, 10, 10, 10, 1000);
    CHECK(ws_router_input(r, &in, ts, 1) == WS_OK);
    drain(r, 1, ev, 16);
    in = btn(0, 1, ms(100));
    CHECK(ws_router_input(r, &in, ts, 1) == WS_OK);
    drain(r, 1, ev, 16);
    CHECK(ws_router_scene_changed(r, ms(110), NULL, 0) == WS_OK);
    CHECK(ws_router_pending(r, 1) == 0); // none while a button is held
    in = btn(0, 0, ms(120));
    CHECK(ws_router_input(r, &in, NULL, 0) == WS_OK);
    int n = drain(r, 1, ev, 16);
    CHECK(n == 2);
    CHECK(ev[0].type == WS_EVENT_MOUSE_UP);
    CHECK(ev[1].type == WS_EVENT_MOUSE_EXITED && ev[1].time_ns == ms(120));
    CHECK(ev[1].x == 10 && ev[1].window_x == 10 && ev[1].window_y == 10);
    CHECK(ws_router_scene_changed(r, ms(130), ts, 1) == WS_OK);
    n = drain(r, 1, ev, 16);
    CHECK(n == 1 && ev[0].type == WS_EVENT_MOUSE_ENTERED && ev[0].time_ns == ms(130));
    ws_router_destroy(r);
}

static void test_joins(void)
{
    struct ws_router *r = ws_router_create(NULL);
    CHECK(r != NULL);
    struct ws_target ts[1] = {{1, 1, R1, false}};
    struct ws_event ev[16];
    struct ws_input in;
    ws_router_activate(r, 1, 1);
    in = ptr(10, 10, 10, 10, 1000);
    CHECK(ws_router_input(r, &in, ts, 1) == WS_OK);
    int n = drain(r, 1, ev, 16);
    CHECK(n == 3);
    uint32_t moved_no = ev[2].number;
    in = ptr(11, 11, 1, 2, ms(100));
    CHECK(ws_router_input(r, &in, ts, 1) == WS_OK);
    in = ptr(12, 12, 3, 4, ms(200));
    CHECK(ws_router_input(r, &in, ts, 1) == WS_OK);
    CHECK(ws_router_pending(r, 1) == 1);
    n = drain(r, 1, ev, 16);
    CHECK(n == 1);
    CHECK(ev[0].type == WS_EVENT_MOUSE_MOVED);
    CHECK(ev[0].number == moved_no + 1);
    CHECK(ev[0].x == 12 && ev[0].y == 12 && ev[0].time_ns == ms(200));
    CHECK(ev[0].delta_x == 4 && ev[0].delta_y == 6);
    // No joining across modifiers.
    in = ptr(13, 13, 1, 0, ms(300));
    CHECK(ws_router_input(r, &in, ts, 1) == WS_OK);
    in = ptr(14, 14, 1, 0, ms(310));
    in.modifiers = 1;
    CHECK(ws_router_input(r, &in, ts, 1) == WS_OK);
    CHECK(ws_router_pending(r, 1) == 2);
    in = ptr(15, 15, 1, 0, ms(320));
    in.modifiers = 1;
    CHECK(ws_router_input(r, &in, ts, 1) == WS_OK);
    CHECK(ws_router_pending(r, 1) == 2);
    drain(r, 1, ev, 16);
    // No joining across types: a MOVED then a DRAGGED.
    in = ptr(16, 16, 1, 0, ms(400));
    CHECK(ws_router_input(r, &in, ts, 1) == WS_OK);
    in = btn(0, 1, ms(410));
    CHECK(ws_router_input(r, &in, ts, 1) == WS_OK);
    in = ptr(17, 17, 1, 0, ms(420));
    CHECK(ws_router_input(r, &in, ts, 1) == WS_OK);
    n = drain(r, 1, ev, 16);
    CHECK(n == 3);
    CHECK(ev[0].type == WS_EVENT_MOUSE_MOVED);
    CHECK(ev[1].type == WS_EVENT_MOUSE_DOWN);
    CHECK(ev[2].type == WS_EVENT_MOUSE_DRAGGED);
    ws_router_destroy(r);
}

static void test_scroll_capture(void)
{
    struct ws_router *r = ws_router_create(NULL);
    CHECK(r != NULL);
    struct ws_target ts[1] = {{1, 1, R1, false}};
    struct ws_event ev[16];
    struct ws_input in;
    ws_router_activate(r, 1, 1);
    in = ptr(10, 10, 10, 10, 1000);
    CHECK(ws_router_input(r, &in, ts, 1) == WS_OK);
    drain(r, 1, ev, 16);
    in = btn(0, 1, ms(100));
    CHECK(ws_router_input(r, &in, ts, 1) == WS_OK);
    in = scr(2, 3, ms(110));
    in.phase = 4;
    in.momentum_phase = 5;
    in.modifiers = 6;
    CHECK(ws_router_input(r, &in, ts, 1) == WS_OK);
    int n = drain(r, 1, ev, 16);
    CHECK(n == 2);
    CHECK(ev[0].type == WS_EVENT_MOUSE_DOWN);
    CHECK(ev[1].type == WS_EVENT_SCROLL && ev[1].window == 1);
    CHECK(ev[1].delta_x == 2 && ev[1].delta_y == 3);
    CHECK(ev[1].phase == 4 && ev[1].momentum_phase == 5 && ev[1].modifiers == 6);
    CHECK(ev[1].window_x == 10 && ev[1].window_y == 10);
    ws_router_destroy(r);
}

static void test_activate(void)
{
    struct ws_router *r = ws_router_create(NULL);
    CHECK(r != NULL);
    struct ws_event ev[16];
    struct ws_target ts[1] = {{1, 1, R1, false}};
    CHECK(ws_router_activate(r, 1, ms(1)) == WS_OK);
    CHECK(ws_router_activate(r, 1, ms(2)) == WS_OK);
    int n = drain(r, 1, ev, 16);
    CHECK(n == 1 && ev[0].type == WS_EVENT_APP_ACTIVATED && ev[0].window == 0);
    CHECK(ws_router_activate(r, 0, ms(3)) == WS_OK);
    CHECK(ws_router_activate(r, 0, ms(4)) == WS_OK);
    n = drain(r, 1, ev, 16);
    CHECK(n == 1 && ev[0].type == WS_EVENT_APP_DEACTIVATED);
    CHECK(ws_router_active(r) == 0);
    // Invalid inputs leave everything as it was.
    struct ws_input in = ptr(10, 10, 10, 10, ms(5));
    CHECK(ws_router_input(r, &in, ts, 1) == WS_OK);
    in.type = 0;
    CHECK(ws_router_input(r, &in, ts, 1) == WS_ERR_INVALID);
    in.type = 6;
    CHECK(ws_router_input(r, &in, ts, 1) == WS_ERR_INVALID);
    in = ptr(10, 10, 10, 10, ms(6));
    in.button = 32;
    CHECK(ws_router_input(r, &in, ts, 1) == WS_ERR_INVALID);
    in = btn(32, 1, ms(7));
    CHECK(ws_router_input(r, &in, ts, 1) == WS_ERR_INVALID);
    in = ptr(NAN, 10, 0, 0, ms(8));
    CHECK(ws_router_input(r, &in, ts, 1) == WS_ERR_INVALID);
    in = ptr(10, INFINITY, 0, 0, ms(9));
    CHECK(ws_router_input(r, &in, ts, 1) == WS_ERR_INVALID);
    in = ptr(10, 10, NAN, 0, ms(10));
    CHECK(ws_router_input(r, &in, ts, 1) == WS_ERR_INVALID);
    in = ptr(10, 10, 0, INFINITY, ms(11));
    CHECK(ws_router_input(r, &in, ts, 1) == WS_ERR_INVALID);
    in = btn(31, 1, ms(12));
    in.pressure = NAN;
    CHECK(ws_router_input(r, &in, ts, 1) == WS_ERR_INVALID);
    CHECK(ws_router_pending(r, 1) == 2); // only the ENTERED and MOVED from ms(5)
    in = btn(31, 1, ms(13));
    CHECK(ws_router_input(r, &in, ts, 1) == WS_OK);
    in = btn(31, 0, ms(14));
    CHECK(ws_router_input(r, &in, ts, 1) == WS_OK);
    n = drain(r, 1, ev, 16);
    CHECK(n == 5);
    CHECK(ev[0].type == WS_EVENT_MOUSE_ENTERED);
    CHECK(ev[1].type == WS_EVENT_MOUSE_MOVED);
    CHECK(ev[2].type == WS_EVENT_APP_ACTIVATED);
    CHECK(ev[3].type == WS_EVENT_MOUSE_DOWN && ev[3].button == 31);
    CHECK(ev[4].type == WS_EVENT_MOUSE_UP && ev[4].button == 31);
    ws_router_destroy(r);
}

static void test_defaults(void)
{
    struct ws_router_config zeros = {0, 0, 0};
    struct ws_router *r = ws_router_create(&zeros);
    CHECK(r != NULL);
    struct ws_target ts[1] = {{1, 1, R1, false}};
    struct ws_event ev[16];
    struct ws_input in;
    ws_router_activate(r, 1, 1);
    in = ptr(10, 10, 10, 10, 1000);
    CHECK(ws_router_input(r, &in, ts, 1) == WS_OK);
    drain(r, 1, ev, 16);
    uint64_t t = 1000000000ULL;
    in = btn(0, 1, t);
    CHECK(ws_router_input(r, &in, ts, 1) == WS_OK);
    in = btn(0, 0, t + 1);
    CHECK(ws_router_input(r, &in, ts, 1) == WS_OK);
    in = btn(0, 1, t + ms(500));
    CHECK(ws_router_input(r, &in, ts, 1) == WS_OK);
    in = btn(0, 0, t + ms(500) + 1);
    CHECK(ws_router_input(r, &in, ts, 1) == WS_OK);
    in = btn(0, 1, t + ms(1001));
    CHECK(ws_router_input(r, &in, ts, 1) == WS_OK);
    in = btn(0, 0, t + ms(1001) + 1);
    CHECK(ws_router_input(r, &in, ts, 1) == WS_OK);
    int n = drain(r, 1, ev, 16);
    CHECK(n == 6);
    CHECK(ev[0].click_count == 1 && ev[2].click_count == 2 && ev[4].click_count == 1);
    // Default slop: 4 points is not more than 4.
    in = btn(0, 1, t + ms(2000));
    CHECK(ws_router_input(r, &in, ts, 1) == WS_OK);
    in = btn(0, 0, t + ms(2010));
    CHECK(ws_router_input(r, &in, ts, 1) == WS_OK);
    in = ptr(14, 10, 4, 0, t + ms(2020));
    CHECK(ws_router_input(r, &in, ts, 1) == WS_OK);
    in = btn(0, 1, t + ms(2030));
    CHECK(ws_router_input(r, &in, ts, 1) == WS_OK);
    in = ptr(14, 15, 0, 5, t + ms(2035));
    CHECK(ws_router_input(r, &in, ts, 1) == WS_OK);
    in = btn(0, 0, t + ms(2040));
    CHECK(ws_router_input(r, &in, ts, 1) == WS_OK);
    n = drain(r, 1, ev, 16);
    CHECK(n == 6);
    CHECK(ev[0].type == WS_EVENT_MOUSE_DOWN && ev[0].click_count == 1);
    CHECK(ev[1].type == WS_EVENT_MOUSE_UP && ev[1].click_count == 1);
    CHECK(ev[2].type == WS_EVENT_MOUSE_MOVED);
    CHECK(ev[3].type == WS_EVENT_MOUSE_DOWN && ev[3].click_count == 2);
    CHECK(ev[4].type == WS_EVENT_MOUSE_DRAGGED);
    CHECK(ev[5].type == WS_EVENT_MOUSE_UP && ev[5].click_count == 0);
    ws_router_destroy(r);

    // Default queue limit: 4096 places, one kept for the hovered window's EXITED and one
    // for an APP_ event. Compatible scrolls join into one.
    r = ws_router_create(NULL);
    CHECK(r != NULL);
    ws_router_activate(r, 1, 1);
    in = ptr(10, 10, 10, 10, 1000);
    CHECK(ws_router_input(r, &in, ts, 1) == WS_OK);
    drain(r, 1, ev, 16);
    for (int i = 0; i < 4096; i++) {
        in = scr(1, 0, ms(100 + (uint64_t)i));
        CHECK(ws_router_input(r, &in, ts, 1) == WS_OK);
    }
    CHECK(ws_router_pending(r, 1) == 1);
    CHECK(ws_router_dropped(r, 1) == 0);
    n = drain(r, 1, ev, 16);
    CHECK(n == 1 && ev[0].type == WS_EVENT_SCROLL && ev[0].delta_x == 4096);
    // Scrolls that cannot join fill what is left and then evict the oldest scroll.
    for (int i = 0; i < 4096; i++) {
        in = scr(1, 0, ms(100 + (uint64_t)i));
        in.phase = (uint8_t)(i % 2 + 1);
        CHECK(ws_router_input(r, &in, ts, 1) == WS_OK);
        CHECK(ws_router_pending(r, 1) <= 4096);
    }
    CHECK(ws_router_pending(r, 1) == 4094);
    CHECK(ws_router_dropped(r, 1) == 0);
    ws_router_destroy(r);
}

struct snap {
    ws_client_id active;
    size_t pending[4];
    uint64_t dropped[4];
};

static struct snap snapshot(const struct ws_router *r)
{
    struct snap s;
    s.active = ws_router_active(r);
    for (ws_client_id c = 1; c <= 3; c++) {
        s.pending[c] = ws_router_pending(r, c);
        s.dropped[c] = ws_router_dropped(r, c);
    }
    return s;
}

static bool same_snap(struct snap a, struct snap b)
{
    if (a.active != b.active)
        return false;
    for (int c = 1; c <= 3; c++) {
        if (a.pending[c] != b.pending[c] || a.dropped[c] != b.dropped[c])
            return false;
    }
    return true;
}

static void test_alloc_failures(void)
{
    int completed = 0;
    for (unsigned long fail_at = 1; fail_at <= 500 && !completed; fail_at++) {
        alloc_calls = 0;
        alloc_fail_at = fail_at;
        bool saw_nomem = false;
        struct ws_target ts[2] = {{1, 1, R1, false}, {2, 2, R2, false}};
        struct ws_router *r = ws_router_create(NULL);
        if (r == NULL) {
            alloc_fail_at = 0;
            continue;
        }
        struct ws_input in;
        struct ws_event ev[8];
        enum ws_status st;
        struct snap before;
#define STEP(call)                                                                                 \
    do {                                                                                           \
        before = snapshot(r);                                                                      \
        st = (call);                                                                               \
        if (st == WS_ERR_NO_MEMORY) {                                                              \
            CHECK(same_snap(before, snapshot(r)));                                                 \
            saw_nomem = true;                                                                      \
            alloc_fail_at = 0;                                                                     \
        }                                                                                          \
        else {                                                                                     \
            CHECK(st == WS_OK);                                                                    \
        }                                                                                          \
    } while (0)
        STEP(ws_router_activate(r, 1, 10));
        in = ptr(10, 10, 10, 10, 20);
        STEP(ws_router_input(r, &in, ts, 2));
        in = btn(0, 1, 30);
        STEP(ws_router_input(r, &in, ts, 2));
        STEP(ws_router_set_key_window(r, 1, 9));
        in = ptr(20, 20, 10, 10, 40);
        STEP(ws_router_input(r, &in, ts, 2));
        in = scr(1, 1, 50);
        STEP(ws_router_input(r, &in, ts, 2));
        STEP(ws_router_activate(r, 2, 60));
        STEP(ws_router_scene_changed(r, 70, ts, 2));
        in = ptr(210, 10, 190, -10, 80);
        STEP(ws_router_input(r, &in, ts, 2));
        in = key(1, 0x0b, 90);
        STEP(ws_router_input(r, &in, ts, 2));
        in = btn(0, 0, 100);
        STEP(ws_router_input(r, &in, ts, 2));
        STEP(ws_router_activate(r, 3, 110));
        in = btn(1, 1, 120);
        STEP(ws_router_input(r, &in, ts, 2));
#undef STEP
        drain(r, 1, ev, 8);
        drain(r, 2, ev, 8);
        drain(r, 3, ev, 8);
        ws_router_destroy(r);
        if (!saw_nomem) {
            completed = 1;
            CHECK(fail_at > 1);
        }
    }
    CHECK(completed);
}

// A click whose ENTERED could not be queued (the client under the pointer hung with a full
// queue) still takes its window from the hit test: it activates that client, and keys go
// to it; capture, drag and release follow the same window.
static void test_press_full_queue_target(void)
{
    struct ws_router_config cfg = {0, 0, 4};
    struct ws_router *r = ws_router_create(&cfg);
    CHECK(r != NULL);
    struct ws_target ts[2] = {{1, 1, R1, false}, {2, 2, R2, false}};
    struct ws_event ev[16];
    struct ws_input in;
    CHECK(ws_router_set_key_window(r, 2, 2) == WS_OK);
    CHECK(ws_router_activate(r, 1, ms(1)) == WS_OK);
    in = ptr(10, 10, 10, 10, ms(2));
    CHECK(ws_router_input(r, &in, ts, 2) == WS_OK);
    drain(r, 1, ev, 16);
    CHECK(ws_router_activate(r, 2, ms(3)) == WS_OK);
    for (int i = 0; i < 4; i++) {
        in = mods((uint32_t)(i + 1), 0x99, ms(4 + (uint64_t)i));
        CHECK(ws_router_input(r, &in, ts, 2) == WS_OK);
    }
    CHECK(ws_router_activate(r, 1, ms(10)) == WS_OK);
    in = ptr(210, 10, 200, 0, ms(20));
    CHECK(ws_router_input(r, &in, ts, 2) == WS_OK);
    // ENTERED to window 2 was dropped; click it and hold, drag and release.
    in = btn(0, 1, ms(30));
    CHECK(ws_router_input(r, &in, ts, 2) == WS_OK);
    CHECK(ws_router_active(r) == 2);
    in = ptr(220, 20, 10, 10, ms(40));
    CHECK(ws_router_input(r, &in, ts, 2) == WS_OK);
    in = btn(0, 0, ms(50));
    CHECK(ws_router_input(r, &in, ts, 2) == WS_OK);
    int n = drain(r, 1, ev, 16);
    CHECK(n > 0);
    CHECK(ws_router_pending(r, 1) == 0);
    n = drain(r, 2, ev, 16);
    for (int i = 0; i < n; i++) {
        if (ev[i].type == WS_EVENT_MOUSE_DOWN || ev[i].type == WS_EVENT_MOUSE_UP ||
            ev[i].type == WS_EVENT_MOUSE_DRAGGED)
            CHECK(ev[i].window == 2);
    }
    in = key(1, 0x1f, ms(60));
    CHECK(ws_router_input(r, &in, ts, 2) == WS_OK);
    in = key(0, 0x1f, ms(70));
    CHECK(ws_router_input(r, &in, ts, 2) == WS_OK);
    CHECK(ws_router_pending(r, 1) == 0);
    n = drain(r, 2, ev, 16);
    CHECK(n == 2);
    CHECK(ev[0].type == WS_EVENT_KEY_DOWN && ev[0].key_code == 0x1f && ev[0].window == 2);
    CHECK(ev[1].type == WS_EVENT_KEY_UP && ev[1].key_code == 0x1f && ev[1].window == 2);
    ws_router_destroy(r);
}

// EXITED, ENTERED and the APP_ events carry the modifiers of the last input, also when
// they come from the scene changing or from ws_router_activate, where no input is at hand.
static void test_router_remembers_modifiers(void)
{
    struct ws_router *r = ws_router_create(NULL);
    CHECK(r != NULL);
    struct ws_target ts[2] = {{1, 1, R1, false}, {2, 2, R2, false}};
    struct ws_target away[1] = {{1, 1, {500, 500, 10, 10}, false}};
    struct ws_event ev[8];
    struct ws_input in;
    CHECK(ws_router_activate(r, 1, ms(1)) == WS_OK);
    in = ptr(10, 10, 10, 10, ms(2));
    CHECK(ws_router_input(r, &in, ts, 2) == WS_OK);
    drain(r, 1, ev, 8);
    in = mods(0x42, 0x3c, ms(3));
    CHECK(ws_router_input(r, &in, ts, 2) == WS_OK);
    int n = drain(r, 1, ev, 8);
    CHECK(n == 1 && ev[0].type == WS_EVENT_FLAGS_CHANGED && ev[0].modifiers == 0x42);
    CHECK(ws_router_scene_changed(r, ms(4), away, 1) == WS_OK);
    n = drain(r, 1, ev, 8);
    CHECK(n == 1 && ev[0].type == WS_EVENT_MOUSE_EXITED && ev[0].modifiers == 0x42);
    CHECK(ws_router_scene_changed(r, ms(5), ts, 2) == WS_OK);
    n = drain(r, 1, ev, 8);
    CHECK(n == 1 && ev[0].type == WS_EVENT_MOUSE_ENTERED && ev[0].modifiers == 0x42);
    CHECK(ws_router_activate(r, 2, ms(6)) == WS_OK);
    n = drain(r, 1, ev, 8);
    CHECK(n == 1 && ev[0].type == WS_EVENT_APP_DEACTIVATED && ev[0].modifiers == 0x42);
    n = drain(r, 2, ev, 8);
    CHECK(n == 1 && ev[0].type == WS_EVENT_APP_ACTIVATED && ev[0].modifiers == 0x42);
    // A later input's modifiers replace them.
    in = mods(0, 0x3c, ms(7));
    CHECK(ws_router_input(r, &in, ts, 2) == WS_OK);
    drain(r, 2, ev, 8);
    CHECK(ws_router_activate(r, 1, ms(8)) == WS_OK);
    n = drain(r, 2, ev, 8);
    CHECK(n == 1 && ev[0].type == WS_EVENT_APP_DEACTIVATED && ev[0].modifiers == 0);
    ws_router_destroy(r);
}

// A click whose DOWN was dropped is never seen by the client, so it does not count towards
// a double click: the next real click within the double-click time is click 1.
static void test_dropped_click_does_not_count(void)
{
    struct ws_router_config cfg = {0, 0, 4};
    struct ws_router *r = ws_router_create(&cfg);
    CHECK(r != NULL);
    struct ws_target ts[1] = {{1, 1, R1, false}};
    struct ws_event ev[8];
    struct ws_input in;
    CHECK(ws_router_activate(r, 1, ms(1)) == WS_OK);
    in = ptr(10, 10, 10, 10, ms(2));
    CHECK(ws_router_input(r, &in, ts, 1) == WS_OK);
    drain(r, 1, ev, 8);
    for (int i = 0; i < 8; i++) {
        in = key(1, 0x30, ms(3 + (uint64_t)i));
        in.repeat = 1;
        CHECK(ws_router_input(r, &in, ts, 1) == WS_OK);
    }
    CHECK(ws_router_pending(r, 1) >= 1);
    in = btn(0, 1, ms(20));
    CHECK(ws_router_input(r, &in, ts, 1) == WS_OK);
    in = btn(0, 0, ms(30));
    CHECK(ws_router_input(r, &in, ts, 1) == WS_OK);
    drain(r, 1, ev, 8);
    in = btn(0, 1, ms(40));
    CHECK(ws_router_input(r, &in, ts, 1) == WS_OK);
    in = btn(0, 0, ms(50));
    CHECK(ws_router_input(r, &in, ts, 1) == WS_OK);
    int n = drain(r, 1, ev, 8);
    CHECK(n == 2);
    CHECK(ev[0].type == WS_EVENT_MOUSE_DOWN && ev[0].click_count == 1);
    CHECK(ev[1].type == WS_EVENT_MOUSE_UP && ev[1].click_count == 1);
    ws_router_destroy(r);
}

// Compatible scroll events join (same window, modifiers, phase and momentum phase): the
// distance adds and the phase boundaries stay. A full queue of scrolls never costs the
// KEY_UP whose press was queued, nor an APP_ event, and the queue stays within its limit.
static void test_scroll_join_and_keep(void)
{
    struct ws_router *r = ws_router_create(NULL);
    CHECK(r != NULL);
    struct ws_target ts[1] = {{1, 1, R1, false}};
    struct ws_event ev[16];
    struct ws_input in;
    CHECK(ws_router_activate(r, 1, ms(1)) == WS_OK);
    in = ptr(10, 10, 10, 10, ms(2));
    CHECK(ws_router_input(r, &in, ts, 1) == WS_OK);
    drain(r, 1, ev, 16);
    for (int i = 1; i <= 60; i++) {
        in = scr(1, 2, ms(10 + (uint64_t)i));
        in.phase = 3;
        CHECK(ws_router_input(r, &in, ts, 1) == WS_OK);
    }
    CHECK(ws_router_pending(r, 1) == 1);
    in = scr(5, 5, ms(100));
    in.phase = 4;
    CHECK(ws_router_input(r, &in, ts, 1) == WS_OK);
    in = scr(1, 1, ms(110));
    in.phase = 4;
    CHECK(ws_router_input(r, &in, ts, 1) == WS_OK);
    CHECK(ws_router_pending(r, 1) == 2);
    in = scr(1, 1, ms(120));
    in.phase = 4;
    in.momentum_phase = 1;
    CHECK(ws_router_input(r, &in, ts, 1) == WS_OK);
    CHECK(ws_router_pending(r, 1) == 3);
    int n = drain(r, 1, ev, 16);
    CHECK(n == 3);
    CHECK(ev[0].type == WS_EVENT_SCROLL && ev[0].phase == 3);
    CHECK(ev[0].delta_x == 60 && ev[0].delta_y == 120);
    CHECK(ev[1].type == WS_EVENT_SCROLL && ev[1].phase == 4 && ev[1].momentum_phase == 0);
    CHECK(ev[1].delta_x == 6 && ev[1].delta_y == 6);
    CHECK(ev[2].type == WS_EVENT_SCROLL && ev[2].phase == 4 && ev[2].momentum_phase == 1);
    ws_router_destroy(r);

    struct ws_router_config cfg = {0, 0, 8};
    r = ws_router_create(&cfg);
    CHECK(r != NULL);
    struct ws_target ts2[2] = {{1, 1, R1, false}, {2, 2, {400, 0, 100, 100}, false}};
    CHECK(ws_router_set_key_window(r, 1, 1) == WS_OK);
    CHECK(ws_router_activate(r, 1, ms(1)) == WS_OK);
    in = ptr(10, 10, 10, 10, ms(2));
    CHECK(ws_router_input(r, &in, ts2, 2) == WS_OK);
    drain(r, 1, ev, 16);
    in = key(1, 0x10, ms(3));
    CHECK(ws_router_input(r, &in, ts2, 2) == WS_OK);
    for (int i = 0; i < 40; i++) {
        in = scr(1, 0, ms(10 + (uint64_t)i));
        in.phase = (uint8_t)(i % 2 + 1);
        CHECK(ws_router_input(r, &in, ts2, 2) == WS_OK);
        CHECK(ws_router_pending(r, 1) <= 8);
    }
    // The scrolls fill the queue; the kept place still lets the KEY_UP through.
    in = key(0, 0x10, ms(100));
    CHECK(ws_router_input(r, &in, ts2, 2) == WS_OK);
    CHECK(ws_router_pending(r, 1) <= 8);
    CHECK(ws_router_dropped(r, 1) == 0);
    n = drain(r, 1, ev, 16);
    CHECK(n >= 2);
    CHECK(ev[0].type == WS_EVENT_KEY_DOWN && ev[0].key_code == 0x10);
    CHECK(ev[n - 1].type == WS_EVENT_KEY_UP && ev[n - 1].key_code == 0x10);

    // APP_ events survive a queue full of scrolls: the client still learns it is inactive.
    for (int i = 0; i < 20; i++) {
        in = scr(1, 0, ms(110 + (uint64_t)i));
        in.phase = (uint8_t)(i % 2 + 1);
        CHECK(ws_router_input(r, &in, ts2, 2) == WS_OK);
    }
    CHECK(ws_router_pending(r, 1) == 6);
    CHECK(ws_router_activate(r, 2, ms(200)) == WS_OK);
    n = drain(r, 1, ev, 16);
    CHECK(n >= 1 && ev[n - 1].type == WS_EVENT_APP_DEACTIVATED);
    in = ptr(410, 10, 400, 0, ms(210));
    CHECK(ws_router_input(r, &in, ts2, 2) == WS_OK);
    drain(r, 1, ev, 16);
    drain(r, 2, ev, 16);
    for (int i = 0; i < 20; i++) {
        in = scr(1, 0, ms(220 + (uint64_t)i));
        in.phase = (uint8_t)(i % 2 + 1);
        CHECK(ws_router_input(r, &in, ts2, 2) == WS_OK);
        CHECK(ws_router_pending(r, 2) <= 8);
    }
    CHECK(ws_router_activate(r, 1, ms(300)) == WS_OK);
    n = drain(r, 2, ev, 16);
    CHECK(n >= 2 && ev[n - 1].type == WS_EVENT_APP_DEACTIVATED);
    n = drain(r, 1, ev, 16);
    CHECK(n >= 1 && ev[n - 1].type == WS_EVENT_APP_ACTIVATED);
    ws_router_destroy(r);
}

// Clients whose numbers come in any order are found, and those with events come by number.
static void test_waiting(void)
{
    static const ws_client_id ids[] = {70, 3, UINT32_MAX, 41, 8, 5000};
    static const ws_client_id sorted[] = {3, 8, 41, 70, 5000, UINT32_MAX};
    struct ws_router *r = ws_router_create(NULL);
    struct ws_event ev;
    CHECK(ws_router_waiting(r, 0) == 0);
    for (size_t i = 0; i < 6; i++)
        CHECK(ws_router_activate(r, ids[i], 1) == WS_OK);
    ws_client_id id = 0;
    for (size_t i = 0; i < 6; i++) {
        id = ws_router_waiting(r, id);
        CHECK(id == sorted[i]);
        CHECK(ws_router_pending(r, id) == (id == 5000 ? 1u : 2u));
    }
    CHECK(ws_router_waiting(r, id) == 0);
    while (ws_router_next(r, 41, &ev))
        CHECK(ev.type == WS_EVENT_APP_ACTIVATED || ev.type == WS_EVENT_APP_DEACTIVATED);
    ws_router_client_gone(r, 8);
    CHECK(ws_router_waiting(r, 3) == 70);
    CHECK(ws_router_waiting(r, 70) == 5000);
    CHECK(ws_router_pending(r, 3) == 2);
    ws_router_destroy(r);
}

int main(void)
{
    test_waiting();
    test_click_counts();
    test_another_window();
    test_drag_and_zero();
    test_unread_then_read();
    test_capture_outside();
    test_second_button();
    test_press_nothing();
    test_activation_order();
    test_keys();
    test_scroll_inactive();
    test_window_gone_capture();
    test_window_gone_queue();
    test_window_gone_work();
    test_window_gone_key(true);
    test_window_gone_key(false);
    test_client_gone_capture();
    test_ignores_mouse();
    test_full_queue();
    test_scene_changed();
    test_joins();
    test_scroll_capture();
    test_activate();
    test_defaults();
    test_press_full_queue_target();
    test_router_remembers_modifiers();
    test_dropped_click_does_not_count();
    test_scroll_join_and_keep();
    test_alloc_failures();
    printf("skylight_router: %d checks, 0 failed\n", checks);
    return 0;
}
