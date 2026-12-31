// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// Fuzzes the input router against the rules its client can see: every UP answers a
// DOWN, ENTERED and EXITED alternate, numbers rise, a gone window only gets its due
// releases and exits, and memory stays bounded.

#include "ws_router.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#if defined(SKYLIGHT_FUZZ_STANDALONE)
#include <stdint.h>
#else
#include <stdint.h>
int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size);
#endif

#define WINDOW_LIMIT 4
#define CLIENT_LIMIT 3
#define BUTTON_LIMIT 3
#define QUEUE_LIMIT 8

struct tracker {
    uint32_t last_number[CLIENT_LIMIT + 1];
    bool have_last[CLIENT_LIMIT + 1];
    bool in_window[CLIENT_LIMIT + 1][WINDOW_LIMIT + 1];
    bool down_open[BUTTON_LIMIT];
    int owner[BUTTON_LIMIT];
    ws_window_id win[BUTTON_LIMIT];
    bool gone[WINDOW_LIMIT + 1];
    int allowed_up[CLIENT_LIMIT + 1][WINDOW_LIMIT + 1];
    bool allowed_exit[CLIENT_LIMIT + 1][WINDOW_LIMIT + 1];
    bool check_keys; // a key or modifier event must go to key_owner
    int key_owner;
    int app_from; // APP_DEACTIVATED must go to this client (-1: not checking)
    int app_to;   // APP_ACTIVATED must go to this client (-1: not checking)
};

static void fail(const char *what, int line, ws_client_id c, ws_window_id w)
{
    fprintf(stderr, "skylight_router-fuzz: %s at %d (client %u, window %u)\n", what, line,
            (unsigned)c, (unsigned)w);
    exit(1);
}

#define ASSERT(cond, what, c, w)                                                                   \
    do {                                                                                           \
        if (!(cond))                                                                               \
            fail(what, __LINE__, (c), (w));                                                        \
    } while (0)

static int pop_one(struct ws_router *r, ws_client_id c, struct tracker *t)
{
    struct ws_event ev;
    if (!ws_router_next(r, c, &ev))
        return 0;
    ASSERT(ev.number != 0, "event without a number", c, ev.window);
    if (t->have_last[c])
        ASSERT(ev.number > t->last_number[c], "numbers do not rise", c, ev.window);
    t->last_number[c] = ev.number;
    t->have_last[c] = true;
    ws_window_id w = ev.window;
    if (ev.type == WS_EVENT_KEY_DOWN || ev.type == WS_EVENT_KEY_UP ||
        ev.type == WS_EVENT_FLAGS_CHANGED) {
        if (t->check_keys)
            ASSERT((int)c == t->key_owner, "key or modifier event went to the wrong client", c, w);
    }
    else if (ev.type == WS_EVENT_APP_DEACTIVATED) {
        if (t->app_from >= 0)
            ASSERT((int)c == t->app_from, "APP_DEACTIVATED went to the wrong client", c, w);
    }
    else if (ev.type == WS_EVENT_APP_ACTIVATED) {
        if (t->app_to >= 0)
            ASSERT((int)c == t->app_to, "APP_ACTIVATED went to the wrong client", c, w);
    }
    if (ev.type == WS_EVENT_MOUSE_DOWN) {
        ASSERT(ev.button < BUTTON_LIMIT, "button out of range", c, w);
        ASSERT(!t->down_open[ev.button], "down without its up", c, w);
        t->down_open[ev.button] = true;
        t->owner[ev.button] = (int)c;
        t->win[ev.button] = w;
    }
    else if (ev.type == WS_EVENT_MOUSE_UP) {
        ASSERT(ev.button < BUTTON_LIMIT, "button out of range", c, w);
        ASSERT(t->down_open[ev.button], "up without its down", c, w);
        ASSERT(t->owner[ev.button] == (int)c && t->win[ev.button] == w,
               "up for another client or window", c, w);
        t->down_open[ev.button] = false;
        if (t->gone[w]) {
            ASSERT(t->allowed_up[c][w] > 0, "up taken after its window went", c, w);
            t->allowed_up[c][w]--;
        }
    }
    else if (ev.type == WS_EVENT_MOUSE_ENTERED) {
        ASSERT(!t->gone[w], "entered a gone window", c, w);
        ASSERT(!t->in_window[c][w], "entered twice", c, w);
        t->in_window[c][w] = true;
        t->allowed_exit[c][w] = false;
    }
    else if (ev.type == WS_EVENT_MOUSE_EXITED) {
        if (t->gone[w])
            ASSERT(t->allowed_exit[c][w], "exited after its window went", c, w);
        if (t->allowed_exit[c][w]) {
            t->allowed_exit[c][w] = false;
        }
        else {
            ASSERT(t->in_window[c][w], "exited without entered", c, w);
            t->in_window[c][w] = false;
        }
    }
    else if (w != 0 && ev.type != WS_EVENT_KEY_UP) {
        ASSERT(!t->gone[w], "event for a gone window", c, w);
    }
    return 1;
}

static void drain_all(struct ws_router *r, struct tracker *t)
{
    for (ws_client_id c = 1; c <= CLIENT_LIMIT; c++) {
        while (pop_one(r, c, t))
            ;
    }
}

static uint8_t take(const uint8_t *data, size_t len, size_t *pos, uint8_t fallback)
{
    if (*pos >= len)
        return fallback;
    return data[(*pos)++];
}

static void run(const uint8_t *data, size_t len)
{
    struct ws_router_config cfg = {50000000, 4.0, QUEUE_LIMIT};
    struct ws_router *r = ws_router_create(&cfg);
    if (r == NULL)
        return;
    struct tracker t;
    memset(&t, 0, sizeof(t));
    t.app_from = -1;
    t.app_to = -1;
    ws_client_id active = 0;
    bool held[BUTTON_LIMIT] = {false, false, false};
    int held_count = 0;
    bool pointer_valid = false;
    double px = 0.0;
    double py = 0.0;
    bool visible[WINDOW_LIMIT + 1] = {false, true, true, true, true};
    bool ignores[WINDOW_LIMIT + 1] = {false, false, false, false, false};
    struct ws_target all[WINDOW_LIMIT] = {
        {1, 1, {0, 0, 100, 100}, false},
        {2, 1, {50, 50, 100, 100}, false},
        {3, 2, {200, 0, 100, 100}, false},
        {4, 2, {250, 50, 100, 100}, false},
    };
    size_t pos = 0;
    while (pos < len) {
        uint8_t op = take(data, len, &pos, 0) % 12;
        if (op == 5 || op == 6 || op == 8 || op == 10)
            drain_all(r, &t);
        struct ws_target ts[WINDOW_LIMIT];
        size_t count = 0;
        for (int i = 0; i < WINDOW_LIMIT; i++) {
            if (!visible[i + 1])
                continue;
            ts[count] = all[i];
            ts[count].ignores_mouse = ignores[i + 1];
            count++;
        }
        struct ws_input in;
        memset(&in, 0, sizeof(in));
        switch (op) {
        case 0:
        case 1: {
            uint8_t b0 = take(data, len, &pos, 10);
            uint8_t b1 = take(data, len, &pos, 10);
            uint8_t b2 = take(data, len, &pos, 1);
            uint8_t b3 = take(data, len, &pos, 1);
            in.type = WS_INPUT_POINTER;
            in.x = (double)b0 * 1.6 - 20.0;
            in.y = (double)b1 * 1.0;
            in.delta_x = (double)(b2 & 15) - 8.0;
            in.delta_y = (double)(b3 & 15) - 8.0;
            in.modifiers = op;
            in.time_ns = pos * 1000000ULL;
            ws_router_input(r, &in, ts, count);
            px = in.x;
            py = in.y;
            pointer_valid = true;
            break;
        }
        case 2:
        case 3: {
            uint8_t b = take(data, len, &pos, 0);
            uint8_t d = take(data, len, &pos, 0);
            in.type = WS_INPUT_BUTTON;
            in.button = (uint16_t)(b % BUTTON_LIMIT);
            in.down = (uint8_t)(d & 1);
            in.pressure = 0.5f;
            in.time_ns = pos * 1000000ULL;
            // Model the press: the first button down activates the client of the window
            // under the pointer by the hit test.
            if (in.down) {
                if (!held[in.button]) {
                    if (held_count == 0 && pointer_valid) {
                        for (size_t i = 0; i < count; i++) {
                            if (!ts[i].ignores_mouse && ws_rect_contains(ts[i].bounds, px, py)) {
                                active = ts[i].client;
                                break;
                            }
                        }
                    }
                    held[in.button] = true;
                    held_count++;
                }
            }
            else if (held[in.button]) {
                held[in.button] = false;
                held_count--;
            }
            ws_router_input(r, &in, ts, count);
            break;
        }
        case 4: {
            uint8_t b0 = take(data, len, &pos, 1);
            uint8_t b1 = take(data, len, &pos, 1);
            in.type = WS_INPUT_SCROLL;
            in.delta_x = (double)(b0 & 7) - 3.0;
            in.delta_y = (double)(b1 & 7) - 3.0;
            in.phase = (uint8_t)(b0 & 3);
            in.modifiers = (uint32_t)(b1 & 3);
            in.time_ns = pos * 1000000ULL;
            ws_router_input(r, &in, ts, count);
            break;
        }
        case 5: {
            uint8_t b = take(data, len, &pos, 0);
            in.type = WS_INPUT_KEY;
            in.key_code = (uint16_t)(b & 0x7f);
            in.down = (uint8_t)(b & 1);
            in.repeat = (uint8_t)((b >> 1) & 1);
            in.time_ns = pos * 1000000ULL;
            t.check_keys = true;
            t.key_owner = (int)active;
            ws_router_input(r, &in, ts, count);
            drain_all(r, &t);
            t.check_keys = false;
            break;
        }
        case 6: {
            uint8_t b = take(data, len, &pos, 0);
            in.type = WS_INPUT_MODIFIERS;
            in.key_code = (uint16_t)(b & 0x7f);
            in.modifiers = (uint32_t)(b & 3);
            in.time_ns = pos * 1000000ULL;
            t.check_keys = true;
            t.key_owner = (int)active;
            ws_router_input(r, &in, ts, count);
            drain_all(r, &t);
            t.check_keys = false;
            break;
        }
        case 7: {
            uint8_t b = take(data, len, &pos, 0);
            for (int w = 1; w <= WINDOW_LIMIT; w++) {
                if (b & (1u << (w - 1))) {
                    if (!visible[w] && t.gone[w])
                        t.gone[w] = false;
                    visible[w] = true;
                }
                else {
                    visible[w] = false;
                }
                ignores[w] = (take(data, len, &pos, 0) & 1) != 0;
            }
            count = 0;
            for (int i = 0; i < WINDOW_LIMIT; i++) {
                if (!visible[i + 1])
                    continue;
                ts[count] = all[i];
                ts[count].ignores_mouse = ignores[i + 1];
                count++;
            }
            ws_router_scene_changed(r, pos * 1000000ULL, ts, count);
            break;
        }
        case 8: {
            uint8_t b = take(data, len, &pos, 0);
            ws_client_id next = (ws_client_id)(b % 4);
            t.app_from = (int)active;
            t.app_to = (int)next;
            ws_router_activate(r, next, pos * 1000000ULL);
            active = next;
            if (next == 1 || next == 2) {
                ws_window_id key = (ws_window_id)(next * 2 - 1 + (b >> 2) % 2);
                ws_router_set_key_window(r, next, t.gone[key] ? 0 : key);
            }
            drain_all(r, &t);
            t.app_from = -1;
            t.app_to = -1;
            break;
        }
        case 9: {
            uint8_t b = take(data, len, &pos, 0);
            ws_window_id w = (ws_window_id)(1 + b % WINDOW_LIMIT);
            if (!t.gone[w]) {
                for (int c = 1; c <= CLIENT_LIMIT; c++) {
                    t.allowed_exit[c][w] = t.in_window[c][w];
                    t.in_window[c][w] = false;
                    t.allowed_up[c][w] = 0;
                }
                for (int btn = 0; btn < BUTTON_LIMIT; btn++) {
                    if (t.down_open[btn] && t.win[btn] == w && t.owner[btn] >= 1 &&
                        t.owner[btn] <= CLIENT_LIMIT)
                        t.allowed_up[t.owner[btn]][w]++;
                }
                ws_router_windows_gone(r, w <= 2 ? 1 : 2, &w, 1);
                t.gone[w] = true;
                visible[w] = false;
            }
            break;
        }
        case 10: {
            uint8_t b = take(data, len, &pos, 0);
            ws_client_id c = (ws_client_id)(1 + b % 2);
            ws_router_client_gone(r, c);
            if (active == c)
                active = 0;
            for (int w = 1; w <= WINDOW_LIMIT; w++) {
                t.in_window[c][w] = false;
                t.allowed_exit[c][w] = false;
                t.allowed_up[c][w] = 0;
            }
            for (int btn = 0; btn < BUTTON_LIMIT; btn++) {
                if (t.down_open[btn] && t.owner[btn] == (int)c)
                    t.down_open[btn] = false;
            }
            break;
        }
        default:
            break;
        }
        ASSERT((int)ws_router_active(r) == (int)active, "active client differs from the model",
               active, 0);
        uint8_t b = take(data, len, &pos, 0);
        ws_client_id c = (ws_client_id)(1 + b % CLIENT_LIMIT);
        int rounds = 1 + (b >> 4);
        for (int i = 0; i < rounds; i++)
            pop_one(r, c, &t);
        for (ws_client_id k = 1; k <= CLIENT_LIMIT; k++)
            ASSERT(ws_router_pending(r, k) <= QUEUE_LIMIT, "queue past its limit", k, 0);
    }
    for (ws_client_id c = 1; c <= CLIENT_LIMIT; c++) {
        for (int i = 0; i < 4; i++)
            pop_one(r, c, &t);
    }
    ws_router_destroy(r);
}

#if defined(SKYLIGHT_FUZZ_STANDALONE)
static uint64_t rng_state = 0x9e3779b97f4a7c15ULL;

static uint64_t rng_next(void)
{
    uint64_t z = (rng_state += 0xbf58476d1ce4e5b9ULL);
    z = (z ^ (z >> 30)) * 0xbf58476d1ce4e5b9ULL;
    z = (z ^ (z >> 27)) * 0x94d049bb133111ebULL;
    return z ^ (z >> 31);
}

int main(void)
{
    uint8_t data[96];
    for (int round = 0; round < 3000; round++) {
        for (size_t i = 0; i < sizeof(data); i++)
            data[i] = (uint8_t)(rng_next() >> 24);
        run(data, sizeof(data));
    }
    printf("skylight_router-fuzz: 3000 rounds, 0 failed\n");
    return 0;
}
#else
int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
    run(data, size);
    return 0;
}
#endif
