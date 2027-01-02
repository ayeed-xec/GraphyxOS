// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// Expected numbers are worked out by hand from the rules in convert.h, from the public
// numbers of NSEventType and NSEventPhase, and from IOHIDFamily's phase bits.

#include "convert.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

static unsigned long checks, failed;

static void check(int ok, const char *what, int line)
{
    checks++;
    if (!ok) {
        failed++;
        if (failed <= 50)
            printf("FAIL line %d: %s\n", line, what);
    }
}
#define CHECK(condition) check((condition), #condition, __LINE__)

static uint64_t state = 0x9e3779b97f4a7c15u;
static unsigned random_below(unsigned bound) // xorshift64*, a fixed sequence
{
    state ^= state >> 12;
    state ^= state << 25;
    state ^= state >> 27;
    return (unsigned)(((state * 0x2545f4914f6cdd1du) >> 33) % bound);
}

static bool equal(double a, double b)
{
    return !(a < b) && !(a > b);
}

static bool is(struct ws_rect r, int32_t x, int32_t y, int32_t width, int32_t height)
{
    return r.x == x && r.y == y && r.width == width && r.height == height;
}

static struct ws_rect to_server(double x, double y, double width, double height, int32_t primary)
{
    struct ws_rect out = {-9, -9, -9, -9};
    CHECK(convert_rect_to_server((struct screen_rect){x, y, width, height}, primary, &out));
    return out;
}

static void rectangles(void)
{
    // On a screen 900 high, a window 100 high whose bottom is 50 above the screen's has its
    // top at 900 - 150.
    CHECK(is(to_server(10, 50, 200, 100, 900), 10, 750, 200, 100));
    struct screen_rect back = convert_rect_from_server((struct ws_rect){10, 750, 200, 100}, 900);
    CHECK(equal(back.x, 10) && equal(back.y, 50) && equal(back.width, 200) &&
          equal(back.height, 100));
    CHECK(is(to_server(0, 0, 1440, 900, 900), 0, 0, 1440, 900));       // the screen itself
    CHECK(is(to_server(-300, 900, 300, 40, 900), -300, -40, 300, 40)); // a display above, left
    CHECK(is(to_server(5, 5, 0, 0, 900), 5, 895, 0, 0));

    // Edges to the nearest, a half upwards and to the right.
    CHECK(is(to_server(0.5, 0.5, 10, 10, 100), 1, 89, 10, 10));
    CHECK(is(to_server(0.4, 0.4, 10, 10, 100), 0, 90, 10, 10));
    CHECK(is(to_server(-0.5, -0.5, 10, 10, 100), 0, 90, 10, 10));
    CHECK(is(to_server(0.25, 0, 10.5, 10.5, 100), 0, 89, 11, 11));
    double below_half = nextafter(0.5, 0);
    CHECK(is(to_server(below_half, below_half, 4, 4, 100), 0, 95, 5, 5)); // 4.5 is the far edge
    // A side that is there stays there, at the place of its bottom left.
    CHECK(is(to_server(3.1, 3.1, 0.2, 0.2, 100), 3, 96, 1, 1));

    // Limits.
    CHECK(is(to_server(1e9, 0, 10, 10, 100), WS_COORD_MAX, 90, 10, 10));
    CHECK(is(to_server(-1e300, -1e300, 10, 10, 100), -WS_COORD_MAX, WS_COORD_MAX, 1, 1));
    CHECK(is(to_server(0, 1e300, 10, 10, 100), 0, -WS_COORD_MAX, 10, 1));
    CHECK(to_server(1.7e308, 1.7e308, 1.7e308, 1.7e308, 100).width == WS_SIZE_MAX);
    CHECK(is(to_server(0, 0, 1e9, 1e9, 100), 0, 100 - WS_SIZE_MAX, WS_SIZE_MAX, WS_SIZE_MAX));

    static const double bad[] = {(double)NAN, (double)INFINITY, -(double)INFINITY};
    struct ws_rect kept = {1, 2, 3, 4};
    for (size_t i = 0; i < 3; i++) {
        CHECK(!convert_rect_to_server((struct screen_rect){bad[i], 0, 1, 1}, 9, &kept));
        CHECK(!convert_rect_to_server((struct screen_rect){0, bad[i], 1, 1}, 9, &kept));
        CHECK(!convert_rect_to_server((struct screen_rect){0, 0, bad[i], 1}, 9, &kept));
        CHECK(!convert_rect_to_server((struct screen_rect){0, 0, 1, bad[i]}, 9, &kept));
    }
    CHECK(!convert_rect_to_server((struct screen_rect){0, 0, -1, 1}, 9, &kept));
    CHECK(!convert_rect_to_server((struct screen_rect){0, 0, 1, -1}, 9, &kept));
    CHECK(is(kept, 1, 2, 3, 4)); // a refusal writes nothing

    for (int i = 0; i < 100000; i++) {
        // Whole rectangles come back as they were.
        int32_t primary = 1 + (int32_t)random_below(5000);
        struct ws_rect whole = {(int32_t)random_below(20000) - 10000,
                                (int32_t)random_below(20000) - 10000, (int32_t)random_below(5000),
                                (int32_t)random_below(5000)};
        struct screen_rect there = convert_rect_from_server(whole, primary);
        struct ws_rect again = to_server(there.x, there.y, there.width, there.height, primary);
        CHECK(memcmp(&whole, &again, sizeof(whole)) == 0);

        // Two that share an edge still do, side by side and one on the other. Eighths are
        // exact in a double, so the shared edge is one number.
        double x = (double)random_below(8000) / 8 - 500, y = (double)random_below(8000) / 8 - 500;
        double w = 1 + (double)random_below(4000) / 8, h = 1 + (double)random_below(4000) / 8;
        struct ws_rect one = to_server(x, y, w, h, primary);
        struct ws_rect right = to_server(x + w, y, 50, h, primary);
        struct ws_rect above = to_server(x, y + h, w, 50, primary);
        CHECK(one.x + one.width == right.x);
        CHECK(above.y + above.height == one.y);
        CHECK(one.y == right.y && one.height == right.height);
        CHECK(fabs(one.x - x) <= 0.5 && fabs(one.x + one.width - (x + w)) <= 0.5);
        CHECK(fabs(primary - one.y - (y + h)) <= 0.5);
        CHECK(ws_rect_valid(one));
    }
}

static void phases(void)
{
    CHECK(convert_phase(0) == 0);
    CHECK(convert_phase(1) == 1);    // began
    CHECK(convert_phase(2) == 4);    // changed
    CHECK(convert_phase(4) == 8);    // ended
    CHECK(convert_phase(8) == 16);   // cancelled
    CHECK(convert_phase(128) == 32); // may begin
    CHECK(convert_phase(3) == 5);
    CHECK(convert_phase(16 | 32 | 64) == 0);
    CHECK(convert_phase(255) == (1 | 4 | 8 | 16 | 32));
}

static void events(void)
{
    static const struct {
        uint16_t type, button;
        uint32_t expected;
        int16_t subtype;
        bool place;
    } rows[] = {
        {WS_EVENT_MOUSE_DOWN, 0, 1, 0, true},        {WS_EVENT_MOUSE_DOWN, 1, 3, 0, true},
        {WS_EVENT_MOUSE_DOWN, 2, 25, 0, true},       {WS_EVENT_MOUSE_DOWN, 31, 25, 0, true},
        {WS_EVENT_MOUSE_UP, 0, 2, 0, true},          {WS_EVENT_MOUSE_UP, 1, 4, 0, true},
        {WS_EVENT_MOUSE_UP, 2, 26, 0, true},         {WS_EVENT_MOUSE_DRAGGED, 0, 6, 0, true},
        {WS_EVENT_MOUSE_DRAGGED, 1, 7, 0, true},     {WS_EVENT_MOUSE_DRAGGED, 4, 27, 0, true},
        {WS_EVENT_MOUSE_MOVED, 0, 5, 0, true},       {WS_EVENT_MOUSE_ENTERED, 0, 8, 0, true},
        {WS_EVENT_MOUSE_EXITED, 0, 9, 0, true},      {WS_EVENT_SCROLL, 0, 22, 0, true},
        {WS_EVENT_KEY_DOWN, 0, 10, 0, false},        {WS_EVENT_KEY_UP, 0, 11, 0, false},
        {WS_EVENT_FLAGS_CHANGED, 0, 12, 0, false},   {WS_EVENT_APP_ACTIVATED, 0, 13, 1, false},
        {WS_EVENT_APP_DEACTIVATED, 0, 13, 2, false},
    };
    for (size_t i = 0; i < sizeof(rows) / sizeof(rows[0]); i++) {
        bool scroll = rows[i].type == WS_EVENT_SCROLL;
        bool down = rows[i].type == WS_EVENT_KEY_DOWN;
        struct ws_event in = {
            .type = rows[i].type,
            .button = rows[i].button,
            .modifiers = WS_MOD_SHIFT | WS_MOD_COMMAND,
            .window = 12,
            .number = 345,
            .time_ns = 2500000000u,
            .x = 110.25,
            .y = 200.5,
            .window_x = 10.25,
            .window_y = 30.5,
            .delta_x = 1.5,
            .delta_y = -2.5,
            .pressure = 0.5f,
            .click_count = 2,
            .key_code = 36,
            .repeat = down,
            .phase = scroll ? 2 : 0,
            .momentum_phase = scroll ? 4 : 0,
        };
        struct event_record out;
        memset(&out, 0xa5, sizeof(out));
        CHECK(convert_event(&in, 900, 400, &out));
        CHECK(out.type == rows[i].expected && out.subtype == rows[i].subtype);
        CHECK(out.window == 12 && out.number == 345 && out.object == NULL);
        CHECK(out.modifiers == ((1u << 17) | (1u << 20)));
        CHECK(equal(out.timestamp, 2.5));
        bool place = rows[i].place;
        CHECK(equal(out.screen_x, place ? 110.25 : 0) && equal(out.screen_y, place ? 699.5 : 0));
        CHECK(equal(out.window_x, place ? 10.25 : 0) && equal(out.window_y, place ? 369.5 : 0));
        CHECK(equal(out.delta_x, place ? 1.5 : 0) && equal(out.delta_y, place ? -2.5 : 0));
        CHECK(equal((double)out.pressure, place ? 0.5 : 0));
        CHECK(out.button == (place ? rows[i].button : 0));
        CHECK(out.click_count == (place ? 2 : 0));
        CHECK(out.key_code == (place ? 0 : 36));
        CHECK(out.repeat == (down ? 1 : 0));
        CHECK(out.phase == (scroll ? 4 : 0) && out.momentum_phase == (scroll ? 8 : 0));
    }

    struct event_record kept = {.type = 77};
    for (uint32_t type = 0; type <= 65535; type++) {
        struct ws_event in = {.type = (uint16_t)type};
        bool known = type >= WS_EVENT_MOUSE_DOWN && type <= WS_EVENT_APP_DEACTIVATED;
        if (!known)
            CHECK(!convert_event(&in, 900, 400, &kept) && kept.type == 77);
    }

    // A year of uptime: the double still tells microseconds apart.
    struct ws_event early = {.type = WS_EVENT_KEY_UP, .time_ns = UINT64_C(31536000000001000)};
    struct ws_event late = early;
    late.time_ns += 1000;
    struct event_record a, b;
    CHECK(convert_event(&early, 1, 1, &a) && convert_event(&late, 1, 1, &b));
    CHECK(b.timestamp > a.timestamp);
}

int main(void)
{
    rectangles();
    phases();
    events();
    printf("appkit_convert: %lu checks, %lu failed\n", checks, failed);
    return failed != 0;
}
