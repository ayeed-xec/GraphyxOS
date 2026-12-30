// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

#include "ws_router.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

#ifndef WS_WORK
#define WS_WORK(n) ((void)(n))
#else
void ws_test_work(unsigned long n);
#endif

#define DEFAULT_DOUBLE_CLICK_NS UINT64_C(500000000)
#define DEFAULT_CLICK_SLOP 4.0
#define DEFAULT_QUEUE_LIMIT 4096u
#define BUTTON_COUNT 32u
// Enough places for every event one input can add to one client: exited, entered,
// deactivated, activated, and its own event.
#define RESERVE_EXTRA 8u

struct qitem {
    struct ws_event ev;
    uint32_t pair_no; // EXITED: its ENTERED; UP: its DOWN; else 0
};

struct queue {
    struct qitem *items;
    size_t cap;
    size_t head;
    size_t count;
    size_t reserved; // places kept for a DOWN's UP and an ENTERED's EXITED
    uint64_t dropped;
};

struct client {
    ws_client_id id;
    ws_window_id key_window;
    struct queue q;
};

struct button_state {
    bool down;
    bool strayed; // the pointer went further than click_slop from the down
    bool sent;    // its DOWN was queued and its UP is still to come
    bool taken;   // the client has already taken its DOWN
    bool has_rsv; // a place is kept for its UP
    ws_window_id window;
    ws_client_id client;
    struct ws_rect bounds; // last known bounds of the window, for window places
    uint64_t down_time;
    uint32_t down_no; // number of the queued DOWN
    double down_x;
    double down_y;
    uint16_t click_count;
    bool has_last;
    ws_window_id last_window;
    uint64_t last_time;
    uint16_t last_count;
    double last_x;
    double last_y;
};

struct ws_router {
    struct ws_router_config config;
    struct client **clients;
    size_t client_count;
    size_t client_cap;
    uint32_t next_number;
    uint32_t modifiers; // the state after the last input
    ws_client_id active;
    bool pointer_valid;
    double px;
    double py;
    struct {
        ws_window_id window;
        ws_client_id client;
        struct ws_rect bounds;
        bool rsv;
        uint32_t entered_no;
    } hover;
    struct button_state buttons[BUTTON_COUNT];
    uint32_t held; // bitmask of buttons down, in order of their down
    uint32_t capture_button;
    ws_window_id capture_window;
    ws_client_id capture_client;
    struct ws_rect capture_bounds;
};

enum deliver_kind {
    DELIVER_NORMAL,
    DELIVER_JOIN,
    DELIVER_RESERVE,
    DELIVER_CONVERT,
};

static bool far_beyond(double x1, double y1, double x2, double y2, double slop)
{
    double dx = x1 - x2;
    double dy = y1 - y2;
    return dx * dx + dy * dy > slop * slop;
}

static uint32_t next_number(struct ws_router *r)
{
    uint32_t n = r->next_number++;
    if (r->next_number == 0)
        r->next_number = 1;
    return n;
}

static struct client *find_client(const struct ws_router *r, ws_client_id id)
{
    if (id == 0)
        return NULL;
    for (size_t i = 0; i < r->client_count; i++) {
        if (r->clients[i]->id == id)
            return r->clients[i];
    }
    return NULL;
}

static struct client *client_create(struct ws_router *r, ws_client_id id)
{
    struct client *c = find_client(r, id);
    if (c != NULL)
        return c;
    if (r->client_count == r->client_cap) {
        size_t cap = r->client_cap == 0 ? 4 : r->client_cap * 2;
        struct client **table = realloc(r->clients, cap * sizeof(*table));
        if (table == NULL)
            return NULL;
        r->clients = table;
        r->client_cap = cap;
    }
    c = calloc(1, sizeof(*c));
    if (c == NULL)
        return NULL;
    c->id = id;
    r->clients[r->client_count++] = c;
    return c;
}

static bool q_grow(struct queue *q, size_t entries, size_t limit)
{
    size_t target = entries < limit ? entries : limit;
    if (target <= q->cap || limit == 0)
        return true;
    size_t cap = q->cap == 0 ? 8 : q->cap * 2;
    if (cap < target)
        cap = target;
    if (cap > limit)
        cap = limit;
    struct qitem *items = malloc(cap * sizeof(*items));
    if (items == NULL)
        return false;
    for (size_t i = 0; i < q->count; i++)
        items[i] = q->items[(q->head + i) % q->cap];
    free(q->items);
    q->items = items;
    q->cap = cap;
    q->head = 0;
    return true;
}

static void q_push(struct queue *q, struct ws_event ev, uint32_t pair_no)
{
    size_t tail = (q->head + q->count) % q->cap;
    q->items[tail].ev = ev;
    q->items[tail].pair_no = pair_no;
    q->count++;
}

static void q_remove_at(struct queue *q, size_t idx)
{
    for (size_t k = idx; k + 1 < q->count; k++) {
        size_t at = (q->head + k) % q->cap;
        size_t next = (q->head + k + 1) % q->cap;
        q->items[at] = q->items[next];
    }
    q->count--;
}

static bool q_holds_number(const struct queue *q, uint32_t number, uint16_t type)
{
    for (size_t i = 0; i < q->count; i++) {
        WS_WORK(1);
        const struct ws_event *ev = &q->items[(q->head + i) % q->cap].ev;
        if (ev->number == number && ev->type == type)
            return true;
    }
    return false;
}

// Key for a queued DOWN or ENTERED event: its type and number. Numbers are never 0.
static uint64_t pair_key(uint16_t type, uint32_t number)
{
    uint64_t tag = type == WS_EVENT_MOUSE_ENTERED ? 2u : 1u;
    return (tag << 32) | number;
}

static size_t pair_set_slot(uint64_t key, size_t mask)
{
    return (size_t)((key * UINT64_C(11400714819323198485)) >> 32) & mask;
}

static void pair_set_insert(uint64_t *set, size_t mask, uint64_t key)
{
    size_t at = pair_set_slot(key, mask);
    while (set[at] != 0) {
        WS_WORK(1);
        at = (at + 1) & mask;
    }
    WS_WORK(1);
    set[at] = key;
}

static bool pair_set_holds(const uint64_t *set, size_t mask, uint64_t key)
{
    size_t at = pair_set_slot(key, mask);
    while (set[at] != 0) {
        WS_WORK(1);
        if (set[at] == key)
            return true;
        at = (at + 1) & mask;
    }
    return false;
}

// Frees `need` places under the limit by dropping the oldest move, else the oldest
// entered with its exited queued. Only a full queue pays for the scan.
static bool make_room(struct queue *q, size_t limit, size_t need)
{
    while (q->count + q->reserved + need > limit) {
        size_t moved = SIZE_MAX;
        for (size_t i = 0; i < q->count; i++) {
            uint16_t type = q->items[(q->head + i) % q->cap].ev.type;
            if (type == WS_EVENT_MOUSE_MOVED || type == WS_EVENT_MOUSE_DRAGGED) {
                moved = i;
                break;
            }
        }
        if (moved != SIZE_MAX) {
            q_remove_at(q, moved);
            continue;
        }
        size_t entered = SIZE_MAX;
        size_t exited = SIZE_MAX;
        for (size_t i = 0; i < q->count && entered == SIZE_MAX; i++) {
            struct qitem *item = &q->items[(q->head + i) % q->cap];
            if (item->ev.type != WS_EVENT_MOUSE_ENTERED)
                continue;
            for (size_t j = i + 1; j < q->count; j++) {
                struct qitem *later = &q->items[(q->head + j) % q->cap];
                if (later->ev.type == WS_EVENT_MOUSE_EXITED &&
                    later->pair_no == item->ev.number) {
                    entered = i;
                    exited = j;
                    break;
                }
            }
        }
        if (entered == SIZE_MAX)
            return false;
        q_remove_at(q, exited);
        q_remove_at(q, entered);
    }
    return true;
}

static bool deliver(struct ws_router *r, ws_client_id id, struct ws_event *ev,
                    enum deliver_kind kind, uint32_t pair_no)
{
    struct client *c = find_client(r, id);
    if (c == NULL)
        return false;
    struct queue *q = &c->q;
    if (kind == DELIVER_JOIN && q->count > 0) {
        struct ws_event *last = &q->items[(q->head + q->count - 1) % q->cap].ev;
        if (last->type == ev->type && last->window == ev->window &&
            last->button == ev->button && last->modifiers == ev->modifiers) {
            last->time_ns = ev->time_ns;
            last->x = ev->x;
            last->y = ev->y;
            last->window_x = ev->window_x;
            last->window_y = ev->window_y;
            last->pressure = ev->pressure;
            last->click_count = ev->click_count;
            last->delta_x += ev->delta_x;
            last->delta_y += ev->delta_y;
            ev->number = last->number;
            return true;
        }
    }
    if (kind == DELIVER_CONVERT && q->reserved > 0) {
        q->reserved--;
    } else {
        size_t need = kind == DELIVER_RESERVE ? 2u : 1u;
        if (q->count + q->reserved + need > r->config.queue_limit &&
            !make_room(q, r->config.queue_limit, need)) {
            q->dropped++;
            return false;
        }
        if (kind == DELIVER_RESERVE)
            q->reserved++;
    }
    ev->number = next_number(r);
    q_push(q, *ev, pair_no);
    return true;
}

static bool reserve_ids(struct ws_router *r, const ws_client_id *ids, size_t n)
{
    for (size_t i = 0; i < n; i++) {
        if (ids[i] == 0)
            continue;
        struct client *c = client_create(r, ids[i]);
        if (c == NULL)
            return false;
        if (!q_grow(&c->q, c->q.count + RESERVE_EXTRA, r->config.queue_limit))
            return false;
    }
    return true;
}

static const struct ws_target *target_at(const struct ws_target *front, size_t count, double x,
                                         double y)
{
    if (front == NULL)
        return NULL;
    for (size_t i = 0; i < count; i++) {
        if (!front[i].ignores_mouse && ws_rect_contains(front[i].bounds, x, y))
            return &front[i];
    }
    return NULL;
}

static const struct ws_target *target_of(const struct ws_target *front, size_t count,
                                         ws_window_id window)
{
    if (front == NULL || window == 0)
        return NULL;
    for (size_t i = 0; i < count; i++) {
        if (front[i].window == window)
            return &front[i];
    }
    return NULL;
}

// Keeps the last known bounds of the hovered window and captured windows current, so a
// window that has left the list still has a place to measure from.
static void refresh_bounds(struct ws_router *r, const struct ws_target *front, size_t count)
{
    if (r->hover.window != 0) {
        const struct ws_target *t = target_of(front, count, r->hover.window);
        if (t != NULL)
            r->hover.bounds = t->bounds;
    }
    for (uint32_t b = 0; b < BUTTON_COUNT; b++) {
        struct button_state *st = &r->buttons[b];
        if (!st->down || st->window == 0)
            continue;
        const struct ws_target *t = target_of(front, count, st->window);
        if (t != NULL)
            st->bounds = t->bounds;
    }
    if (r->capture_window != 0) {
        const struct ws_target *t = target_of(front, count, r->capture_window);
        if (t != NULL)
            r->capture_bounds = t->bounds;
    }
}

static void fill_place(struct ws_event *ev, double x, double y, struct ws_rect bounds)
{
    ev->x = x;
    ev->y = y;
    ev->window_x = x - bounds.x;
    ev->window_y = y - bounds.y;
}

static void hover_update(struct ws_router *r, uint64_t time_ns, uint32_t modifiers,
                         const struct ws_target *front, size_t count)
{
    if (!r->pointer_valid || r->held != 0)
        return;
    const struct ws_target *t = target_at(front, count, r->px, r->py);
    ws_window_id new_window = t != NULL ? t->window : 0;
    if (new_window == r->hover.window)
        return;
    if (r->hover.window != 0) {
        struct ws_event ev = {0};
        ev.type = WS_EVENT_MOUSE_EXITED;
        ev.window = r->hover.window;
        ev.modifiers = modifiers;
        ev.time_ns = time_ns;
        fill_place(&ev, r->px, r->py, r->hover.bounds);
        if (r->hover.rsv) {
            deliver(r, r->hover.client, &ev, DELIVER_CONVERT, r->hover.entered_no);
            r->hover.rsv = false;
        }
        r->hover.window = 0;
        r->hover.client = 0;
        r->hover.bounds = (struct ws_rect){0, 0, 0, 0};
        r->hover.entered_no = 0;
    }
    if (new_window != 0) {
        struct ws_event ev = {0};
        ev.type = WS_EVENT_MOUSE_ENTERED;
        ev.window = new_window;
        ev.modifiers = modifiers;
        ev.time_ns = time_ns;
        fill_place(&ev, r->px, r->py, t->bounds);
        if (deliver(r, t->client, &ev, DELIVER_RESERVE, 0)) {
            r->hover.window = new_window;
            r->hover.client = t->client;
            r->hover.bounds = t->bounds;
            r->hover.rsv = true;
            r->hover.entered_no = ev.number;
        }
    }
}

static void collect_ids(struct ws_router *r, const struct ws_target *front, size_t count,
                        ws_client_id *ids, size_t *n)
{
    *n = 0;
    const struct ws_target *t = NULL;
    if (r->pointer_valid)
        t = target_at(front, count, r->px, r->py);
    ids[(*n)++] = r->active;
    ids[(*n)++] = r->hover.client;
    ids[(*n)++] = r->capture_client;
    ids[(*n)++] = t != NULL ? t->client : 0;
    for (uint32_t b = 0; b < BUTTON_COUNT; b++) {
        if (r->buttons[b].down)
            ids[(*n)++] = r->buttons[b].client;
    }
}

static uint16_t next_click_count(const struct ws_router *r, const struct button_state *st,
                                 ws_window_id window, uint64_t time, double x, double y)
{
    if (st->has_last && st->last_window == window && time >= st->last_time &&
        time - st->last_time <= r->config.double_click_ns &&
        !far_beyond(x, y, st->last_x, st->last_y, r->config.click_slop)) {
        if (st->last_count == 0)
            return 1;
        if (st->last_count >= 65535)
            return 65535;
        return (uint16_t)(st->last_count + 1);
    }
    return 1;
}

static bool start_down(struct ws_router *r, uint32_t b, const struct ws_input *input,
                       ws_window_id window, ws_client_id client, struct ws_rect bounds)
{
    struct button_state *st = &r->buttons[b];
    st->down = true;
    st->strayed = false;
    st->sent = false;
    st->taken = false;
    st->has_rsv = false;
    st->client = client;
    st->window = window;
    st->bounds = bounds;
    st->down_time = input->time_ns;
    st->down_x = r->px;
    st->down_y = r->py;
    st->click_count = next_click_count(r, st, window, input->time_ns, r->px, r->py);
    if (window == 0) {
        st->has_last = false;
        return false;
    }
    struct ws_event ev = {0};
    ev.type = WS_EVENT_MOUSE_DOWN;
    ev.button = (uint16_t)b;
    ev.window = window;
    ev.modifiers = input->modifiers;
    ev.time_ns = input->time_ns;
    fill_place(&ev, r->px, r->py, bounds);
    ev.pressure = input->pressure;
    ev.click_count = st->click_count;
    if (!deliver(r, client, &ev, DELIVER_RESERVE, 0)) {
        st->has_last = false;
        return false;
    }
    st->down_no = ev.number;
    st->sent = true;
    st->has_rsv = true;
    return true;
}

static void end_down(struct ws_router *r, uint32_t b)
{
    struct button_state *st = &r->buttons[b];
    st->down = false;
    st->sent = false;
    st->has_rsv = false;
    st->taken = false;
    r->held &= ~(1u << b);
}

enum ws_status ws_router_input(struct ws_router *router, const struct ws_input *input,
                               const struct ws_target *front_to_back, size_t count)
{
    if (router == NULL || input == NULL)
        return WS_ERR_INVALID;
    if (input->type < WS_INPUT_POINTER || input->type > WS_INPUT_MODIFIERS)
        return WS_ERR_INVALID;
    if (input->button >= BUTTON_COUNT)
        return WS_ERR_INVALID;
    if (!isfinite(input->x) || !isfinite(input->y) || !isfinite(input->delta_x) ||
        !isfinite(input->delta_y) || !isfinite(input->pressure))
        return WS_ERR_INVALID;

    ws_client_id ids[2 * BUTTON_COUNT + 8];
    size_t n = 0;
    collect_ids(router, front_to_back, count, ids, &n);
    if (input->type == WS_INPUT_POINTER) {
        const struct ws_target *t = target_at(front_to_back, count, input->x, input->y);
        ids[n++] = t != NULL ? t->client : 0;
    }
    if (!reserve_ids(router, ids, n))
        return WS_ERR_NO_MEMORY;

    refresh_bounds(router, front_to_back, count);
    uint64_t time_ns = input->time_ns;
    uint32_t modifiers = input->modifiers;
    router->modifiers = modifiers;

    if (input->type == WS_INPUT_POINTER) {
        router->pointer_valid = true;
        router->px = input->x;
        router->py = input->y;
        for (uint32_t b = 0; b < BUTTON_COUNT; b++) {
            struct button_state *st = &router->buttons[b];
            if (st->down && !st->strayed &&
                far_beyond(input->x, input->y, st->down_x, st->down_y,
                           router->config.click_slop))
                st->strayed = true;
        }
        if (router->held == 0) {
            hover_update(router, time_ns, modifiers, front_to_back, count);
            if (router->hover.window != 0) {
                struct ws_event ev = {0};
                ev.type = WS_EVENT_MOUSE_MOVED;
                ev.window = router->hover.window;
                ev.modifiers = modifiers;
                ev.time_ns = time_ns;
                fill_place(&ev, input->x, input->y, router->hover.bounds);
                ev.delta_x = input->delta_x;
                ev.delta_y = input->delta_y;
                deliver(router, router->hover.client, &ev, DELIVER_JOIN, 0);
            }
        } else if (router->capture_window != 0) {
            struct ws_event ev = {0};
            ev.type = WS_EVENT_MOUSE_DRAGGED;
            ev.window = router->capture_window;
            ev.button = (uint16_t)router->capture_button;
            ev.modifiers = modifiers;
            ev.time_ns = time_ns;
            fill_place(&ev, input->x, input->y, router->capture_bounds);
            ev.delta_x = input->delta_x;
            ev.delta_y = input->delta_y;
            ev.pressure = input->pressure;
            ev.click_count = router->buttons[router->capture_button].click_count;
            deliver(router, router->capture_client, &ev, DELIVER_JOIN, 0);
        }
        return WS_OK;
    }

    if (input->type == WS_INPUT_BUTTON) {
        uint32_t b = input->button;
        struct button_state *st = &router->buttons[b];
        if (input->down) {
            if (st->down)
                return WS_OK;
            if (router->held == 0) {
                hover_update(router, time_ns, modifiers, front_to_back, count);
                // The press target comes from the hit test, not from hover: a client that
                // hung with a full queue kept its ENTERED out, yet a click on it activates
                // it and its capture, drag and release all belong to the window under the
                // pointer.
                const struct ws_target *t =
                    router->pointer_valid
                        ? target_at(front_to_back, count, router->px, router->py)
                        : NULL;
                ws_window_id window = t != NULL ? t->window : 0;
                ws_client_id client = t != NULL ? t->client : 0;
                struct ws_rect bounds = t != NULL ? t->bounds : (struct ws_rect){0, 0, 0, 0};
                if (window != 0 && router->active != client) {
                    struct ws_event act = {0};
                    act.modifiers = modifiers;
                    act.time_ns = time_ns;
                    if (router->active != 0) {
                        act.type = WS_EVENT_APP_DEACTIVATED;
                        deliver(router, router->active, &act, DELIVER_NORMAL, 0);
                    }
                    if (client != 0) {
                        act.type = WS_EVENT_APP_ACTIVATED;
                        deliver(router, client, &act, DELIVER_NORMAL, 0);
                    }
                    router->active = client;
                }
                start_down(router, b, input, window, client, bounds);
                router->capture_button = b;
                router->capture_window = st->sent ? window : 0;
                router->capture_client = st->sent ? client : 0;
                router->capture_bounds = st->bounds;
                router->held |= 1u << b;
                return WS_OK;
            }
            start_down(router, b, input, router->capture_window, router->capture_client,
                       router->capture_bounds);
            router->held |= 1u << b;
            return WS_OK;
        }
        if (!st->down)
            return WS_OK;
        uint16_t count_up = st->strayed ? 0 : st->click_count;
        if (st->sent) {
            struct ws_event ev = {0};
            ev.type = WS_EVENT_MOUSE_UP;
            ev.button = (uint16_t)b;
            ev.window = st->window;
            ev.modifiers = modifiers;
            ev.time_ns = time_ns;
            fill_place(&ev, router->px, router->py, st->bounds);
            ev.pressure = input->pressure;
            ev.click_count = count_up;
            deliver(router, st->client, &ev, DELIVER_CONVERT, st->down_no);
        }
        // Only a click the client was told about (its DOWN was queued) counts towards the
        // next double click.
        st->has_last = st->sent;
        if (st->sent) {
            st->last_window = st->window;
            st->last_time = st->down_time;
            st->last_count = count_up;
            st->last_x = st->down_x;
            st->last_y = st->down_y;
        }
        end_down(router, b);
        if (router->held == 0) {
            router->capture_window = 0;
            router->capture_client = 0;
            router->capture_button = 0;
            hover_update(router, time_ns, modifiers, front_to_back, count);
        }
        return WS_OK;
    }

    if (input->type == WS_INPUT_SCROLL) {
        ws_window_id window;
        ws_client_id client;
        struct ws_rect bounds;
        if (router->held != 0) {
            window = router->capture_window;
            client = router->capture_client;
            bounds = router->capture_bounds;
        } else {
            hover_update(router, time_ns, modifiers, front_to_back, count);
            window = router->hover.window;
            client = router->hover.client;
            bounds = router->hover.bounds;
        }
        if (window == 0)
            return WS_OK;
        struct ws_event ev = {0};
        ev.type = WS_EVENT_SCROLL;
        ev.window = window;
        ev.modifiers = modifiers;
        ev.time_ns = time_ns;
        fill_place(&ev, router->px, router->py, bounds);
        ev.delta_x = input->delta_x;
        ev.delta_y = input->delta_y;
        ev.phase = input->phase;
        ev.momentum_phase = input->momentum_phase;
        deliver(router, client, &ev, DELIVER_NORMAL, 0);
        return WS_OK;
    }

    // Keys and modifier changes go to the active client, toward its key window.
    ws_client_id active = router->active;
    if (active == 0)
        return WS_OK;
    struct client *ac = find_client(router, active);
    struct ws_event ev = {0};
    if (input->type == WS_INPUT_KEY) {
        ev.type = input->down ? WS_EVENT_KEY_DOWN : WS_EVENT_KEY_UP;
        ev.repeat = input->down ? input->repeat : 0;
        ev.key_code = input->key_code;
    } else {
        ev.type = WS_EVENT_FLAGS_CHANGED;
        ev.key_code = input->key_code;
    }
    ev.window = ac != NULL ? ac->key_window : 0;
    ev.modifiers = modifiers;
    ev.time_ns = time_ns;
    deliver(router, active, &ev, DELIVER_NORMAL, 0);
    return WS_OK;
}

enum ws_status ws_router_scene_changed(struct ws_router *router, uint64_t time_ns,
                                       const struct ws_target *front_to_back, size_t count)
{
    if (router == NULL)
        return WS_ERR_INVALID;
    ws_client_id ids[2 * BUTTON_COUNT + 8];
    size_t n = 0;
    collect_ids(router, front_to_back, count, ids, &n);
    if (!reserve_ids(router, ids, n))
        return WS_ERR_NO_MEMORY;
    refresh_bounds(router, front_to_back, count);
    hover_update(router, time_ns, router->modifiers, front_to_back, count);
    return WS_OK;
}

enum ws_status ws_router_activate(struct ws_router *router, ws_client_id client, uint64_t time_ns)
{
    if (router == NULL)
        return WS_ERR_INVALID;
    if (client == router->active)
        return WS_OK;
    ws_client_id ids[2] = {router->active, client};
    if (!reserve_ids(router, ids, 2))
        return WS_ERR_NO_MEMORY;
    struct ws_event ev = {0};
    ev.modifiers = router->modifiers;
    ev.time_ns = time_ns;
    if (router->active != 0) {
        ev.type = WS_EVENT_APP_DEACTIVATED;
        deliver(router, router->active, &ev, DELIVER_NORMAL, 0);
    }
    if (client != 0) {
        ev.type = WS_EVENT_APP_ACTIVATED;
        deliver(router, client, &ev, DELIVER_NORMAL, 0);
    }
    router->active = client;
    return WS_OK;
}

ws_client_id ws_router_active(const struct ws_router *router)
{
    return router != NULL ? router->active : 0;
}

enum ws_status ws_router_set_key_window(struct ws_router *router, ws_client_id client,
                                        ws_window_id window)
{
    if (router == NULL)
        return WS_ERR_INVALID;
    if (client == 0)
        return WS_OK;
    struct client *c = client_create(router, client);
    if (c == NULL)
        return WS_ERR_NO_MEMORY;
    c->key_window = window;
    return WS_OK;
}

bool ws_router_next(struct ws_router *router, ws_client_id client, struct ws_event *out)
{
    if (router == NULL || out == NULL)
        return false;
    struct client *c = find_client(router, client);
    if (c == NULL || c->q.count == 0)
        return false;
    *out = c->q.items[c->q.head].ev;
    if (out->type == WS_EVENT_MOUSE_DOWN && out->button < BUTTON_COUNT) {
        struct button_state *st = &router->buttons[out->button];
        if (st->down && st->sent && !st->taken && st->down_no == out->number)
            st->taken = true;
    }
    c->q.head = (c->q.head + 1) % c->q.cap;
    c->q.count--;
    return true;
}

size_t ws_router_pending(const struct ws_router *router, ws_client_id client)
{
    const struct client *c = find_client(router, client);
    return c != NULL ? c->q.count : 0;
}

uint64_t ws_router_dropped(const struct ws_router *router, ws_client_id client)
{
    const struct client *c = find_client(router, client);
    return c != NULL ? c->q.dropped : 0;
}

void ws_router_window_gone(struct ws_router *router, ws_window_id window)
{
    if (router == NULL || window == 0)
        return;
    for (uint32_t b = 0; b < BUTTON_COUNT; b++) {
        struct button_state *st = &router->buttons[b];
        if (st->down && st->window == window && st->sent && !st->taken) {
            struct client *c = find_client(router, st->client);
            if (c != NULL && c->q.reserved > 0)
                c->q.reserved--;
            st->sent = false;
            st->has_rsv = false;
            st->client = 0;
        }
    }
    if (router->capture_window == window) {
        router->capture_window = 0;
        router->capture_client = 0;
    }
    for (size_t ci = 0; ci < router->client_count; ci++) {
        struct client *c = router->clients[ci];
        if (c->key_window == window)
            c->key_window = 0;
        struct queue *q = &c->q;
        if (q->count == 0)
            continue;
        size_t set_cap = 16;
        while (set_cap < q->count * 2 && set_cap <= SIZE_MAX / 2)
            set_cap *= 2;
        uint64_t *set = malloc(set_cap * sizeof(*set));
        if (set != NULL) {
            // One pass each way: collect the numbers of queued DOWN and ENTERED events,
            // then keep or drop each item in place. A DOWN or ENTERED still queued settles
            // its UP or EXITED; the pair always precedes it, so the collected set alone
            // decides, and the queue is written once.
            memset(set, 0, set_cap * sizeof(*set));
            for (size_t i = 0; i < q->count; i++) {
                const struct ws_event *ev = &q->items[(q->head + i) % q->cap].ev;
                if (ev->type == WS_EVENT_MOUSE_DOWN || ev->type == WS_EVENT_MOUSE_ENTERED)
                    pair_set_insert(set, set_cap - 1, pair_key(ev->type, ev->number));
            }
            size_t keep = 0;
            for (size_t i = 0; i < q->count; i++) {
                struct qitem item = q->items[(q->head + i) % q->cap];
                WS_WORK(1);
                bool remove = false;
                if (item.ev.window == window) {
                    switch (item.ev.type) {
                    case WS_EVENT_MOUSE_ENTERED:
                        remove = true;
                        break;
                    case WS_EVENT_MOUSE_EXITED:
                        remove = pair_set_holds(set, set_cap - 1,
                                                pair_key(WS_EVENT_MOUSE_ENTERED, item.pair_no));
                        break;
                    case WS_EVENT_MOUSE_UP:
                        remove = pair_set_holds(set, set_cap - 1,
                                                pair_key(WS_EVENT_MOUSE_DOWN, item.pair_no));
                        break;
                    default:
                        remove = true;
                        break;
                    }
                }
                if (!remove) {
                    if (keep != i)
                        q->items[(q->head + keep) % q->cap] = item;
                    keep++;
                    continue;
                }
                if (item.ev.type == WS_EVENT_MOUSE_ENTERED && router->hover.rsv &&
                    router->hover.entered_no == item.ev.number && q->reserved > 0) {
                    q->reserved--;
                    router->hover.rsv = false;
                }
            }
            q->count = keep;
            free(set);
            continue;
        }
        // No memory for the set: the same decision, back to front, in place.
        for (size_t idx = q->count; idx > 0; idx--) {
            size_t i = idx - 1;
            struct qitem *item = &q->items[(q->head + i) % q->cap];
            bool remove = false;
            if (item->ev.window == window) {
                switch (item->ev.type) {
                case WS_EVENT_MOUSE_ENTERED:
                    remove = true;
                    break;
                case WS_EVENT_MOUSE_EXITED:
                    remove = q_holds_number(q, item->pair_no, WS_EVENT_MOUSE_ENTERED);
                    break;
                case WS_EVENT_MOUSE_UP:
                    remove = q_holds_number(q, item->pair_no, WS_EVENT_MOUSE_DOWN);
                    break;
                default:
                    remove = true;
                    break;
                }
            }
            if (!remove)
                continue;
            if (item->ev.type == WS_EVENT_MOUSE_ENTERED && router->hover.rsv &&
                router->hover.entered_no == item->ev.number && q->reserved > 0) {
                q->reserved--;
                router->hover.rsv = false;
            }
            q_remove_at(q, i);
        }
    }
    if (router->hover.window == window) {
        if (router->hover.rsv) {
            struct client *c = find_client(router, router->hover.client);
            if (c != NULL && c->q.reserved > 0)
                c->q.reserved--;
        }
        router->hover.window = 0;
        router->hover.client = 0;
        router->hover.bounds = (struct ws_rect){0, 0, 0, 0};
        router->hover.rsv = false;
        router->hover.entered_no = 0;
    }
}

void ws_router_client_gone(struct ws_router *router, ws_client_id client)
{
    if (router == NULL || client == 0)
        return;
    struct client *c = find_client(router, client);
    if (c == NULL)
        return;
    if (router->active == client)
        router->active = 0;
    if (router->hover.window != 0 && router->hover.client == client) {
        router->hover.window = 0;
        router->hover.client = 0;
        router->hover.bounds = (struct ws_rect){0, 0, 0, 0};
        router->hover.rsv = false;
        router->hover.entered_no = 0;
    }
    if (router->capture_window != 0 && router->capture_client == client) {
        router->capture_window = 0;
        router->capture_client = 0;
    }
    for (uint32_t b = 0; b < BUTTON_COUNT; b++) {
        struct button_state *st = &router->buttons[b];
        if (st->down && st->client == client) {
            st->sent = false;
            st->has_rsv = false;
            st->client = 0;
        }
    }
    free(c->q.items);
    for (size_t i = 0; i < router->client_count; i++) {
        if (router->clients[i] == c) {
            for (size_t k = i; k + 1 < router->client_count; k++)
                router->clients[k] = router->clients[k + 1];
            router->client_count--;
            break;
        }
    }
    free(c);
}

struct ws_router *ws_router_create(const struct ws_router_config *config)
{
    struct ws_router *r = calloc(1, sizeof(*r));
    if (r == NULL)
        return NULL;
    r->config.double_click_ns = DEFAULT_DOUBLE_CLICK_NS;
    r->config.click_slop = DEFAULT_CLICK_SLOP;
    r->config.queue_limit = DEFAULT_QUEUE_LIMIT;
    if (config != NULL) {
        if (config->double_click_ns != 0)
            r->config.double_click_ns = config->double_click_ns;
        if (config->click_slop != 0)
            r->config.click_slop = config->click_slop;
        if (config->queue_limit != 0)
            r->config.queue_limit = config->queue_limit;
    }
    r->next_number = 1;
    return r;
}

void ws_router_destroy(struct ws_router *router)
{
    if (router == NULL)
        return;
    for (size_t i = 0; i < router->client_count; i++) {
        free(router->clients[i]->q.items);
        free(router->clients[i]);
    }
    free(router->clients);
    free(router);
}
