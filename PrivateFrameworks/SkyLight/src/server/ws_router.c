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
// A place kept apart from normal events so an APP_ event is never lost.
#define APP_RESERVE 1u

struct qitem {
    struct ws_event ev;
    uint32_t pair_no; // EXITED: its ENTERED; UP: its DOWN; KEY_UP: its KEY_DOWN; else 0
};

struct queue {
    struct qitem *items;
    size_t cap;
    size_t head;
    size_t count;
    size_t reserved; // places kept for a DOWN's UP, a KEY_DOWN's KEY_UP and an ENTERED's EXITED
    uint64_t dropped;
};

// A key press whose KEY_DOWN was queued: its release has a kept place on this client
// until the KEY_UP is queued.
struct key_slot {
    uint16_t key_code;
    uint32_t down_no;
    bool taken; // the client has taken its KEY_DOWN
};

struct client {
    ws_client_id id;
    ws_window_id key_window;
    struct queue q;
    struct key_slot *keys;
    size_t key_cap;
    size_t key_count;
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
    struct client **clients; // by number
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
    DELIVER_APP,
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

// The place in the table of the first client whose number is not below `id`.
static size_t client_place(const struct ws_router *r, ws_client_id id)
{
    size_t low = 0;
    size_t high = r->client_count;
    while (low < high) {
        size_t middle = low + (high - low) / 2;
        if (r->clients[middle]->id < id)
            low = middle + 1;
        else
            high = middle;
    }
    return low;
}

static struct client *find_client(const struct ws_router *r, ws_client_id id)
{
    size_t at = client_place(r, id);
    if (id == 0 || at == r->client_count || r->clients[at]->id != id)
        return NULL;
    return r->clients[at];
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
    size_t at = client_place(r, id);
    memmove(&r->clients[at + 1], &r->clients[at], (r->client_count - at) * sizeof(*r->clients));
    r->clients[at] = c;
    r->client_count++;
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

static struct key_slot *key_find(struct client *c, uint16_t key_code, size_t *at)
{
    for (size_t i = 0; i < c->key_count; i++) {
        WS_WORK(1);
        if (c->keys[i].key_code == key_code) {
            if (at != NULL)
                *at = i;
            return &c->keys[i];
        }
    }
    return NULL;
}

static void key_remove(struct client *c, size_t at)
{
    c->keys[at] = c->keys[--c->key_count];
}

static size_t app_places(const struct ws_router *r)
{
    return r->config.queue_limit > APP_RESERVE ? APP_RESERVE : 0;
}

// Frees `need` places under the limit by dropping, in order: the oldest move or drag, the
// oldest scroll, the oldest entered with its exited queued, or the oldest key press whose
// KEY_DOWN the client has not taken, with the place kept for its KEY_UP. Only a full queue
// pays for the scan.
static bool make_room(struct ws_router *r, struct client *c, size_t need)
{
    struct queue *q = &c->q;
    size_t limit = r->config.queue_limit;
    while (q->count + q->reserved + need > limit) {
        size_t moved = SIZE_MAX;
        size_t scroll = SIZE_MAX;
        size_t press = SIZE_MAX;
        for (size_t i = 0; i < q->count; i++) {
            struct qitem *item = &q->items[(q->head + i) % q->cap];
            uint16_t type = item->ev.type;
            if (moved == SIZE_MAX &&
                (type == WS_EVENT_MOUSE_MOVED || type == WS_EVENT_MOUSE_DRAGGED)) {
                moved = i;
            }
            else if (scroll == SIZE_MAX && type == WS_EVENT_SCROLL) {
                scroll = i;
            }
            else if (press == SIZE_MAX && type == WS_EVENT_KEY_DOWN && item->ev.repeat == 0) {
                size_t at;
                struct key_slot *slot = key_find(c, item->ev.key_code, &at);
                if (slot != NULL && slot->down_no == item->ev.number && !slot->taken)
                    press = i;
            }
        }
        if (moved != SIZE_MAX) {
            q_remove_at(q, moved);
            continue;
        }
        if (scroll != SIZE_MAX) {
            q_remove_at(q, scroll);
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
                if (later->ev.type == WS_EVENT_MOUSE_EXITED && later->pair_no == item->ev.number) {
                    entered = i;
                    exited = j;
                    break;
                }
            }
        }
        if (entered != SIZE_MAX) {
            q_remove_at(q, exited);
            q_remove_at(q, entered);
            continue;
        }
        if (press == SIZE_MAX)
            return false;
        struct qitem *item = &q->items[(q->head + press) % q->cap];
        size_t at;
        if (key_find(c, item->ev.key_code, &at) != NULL)
            key_remove(c, at);
        if (q->reserved > 0)
            q->reserved--;
        q_remove_at(q, press);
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
        if (last->type == ev->type && last->window == ev->window && last->button == ev->button &&
            last->modifiers == ev->modifiers && last->phase == ev->phase &&
            last->momentum_phase == ev->momentum_phase) {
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
    if (kind == DELIVER_APP) {
        if (q->count + q->reserved + 1 > r->config.queue_limit) {
            struct ws_event *last = NULL;
            if (q->count > 0)
                last = &q->items[(q->head + q->count - 1) % q->cap].ev;
            if (last != NULL &&
                ((last->type == WS_EVENT_APP_ACTIVATED && ev->type == WS_EVENT_APP_DEACTIVATED) ||
                 (last->type == WS_EVENT_APP_DEACTIVATED && ev->type == WS_EVENT_APP_ACTIVATED))) {
                // The queue is full and the client has not read the state before this one:
                // the newest state replaces it, so the client still ends in the right one.
                *last = *ev;
                return true;
            }
            if (!make_room(r, c, 1)) {
                q->dropped++;
                return false;
            }
        }
    }
    else if (kind == DELIVER_CONVERT && q->reserved > 0) {
        q->reserved--;
    }
    else {
        size_t need = (kind == DELIVER_RESERVE ? 2u : 1u) + app_places(r);
        if (q->count + q->reserved + need > r->config.queue_limit && !make_room(r, c, need)) {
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

static bool key_grow(struct client *c, size_t entries, size_t limit)
{
    size_t target = entries < limit ? entries : limit;
    if (target <= c->key_cap)
        return true;
    size_t cap = c->key_cap == 0 ? 4 : c->key_cap * 2;
    if (cap < target)
        cap = target;
    if (cap > limit)
        cap = limit;
    struct key_slot *keys = realloc(c->keys, cap * sizeof(*keys));
    if (keys == NULL)
        return false;
    c->keys = keys;
    c->key_cap = cap;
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
        if (!key_grow(c, c->key_count + RESERVE_EXTRA, r->config.queue_limit))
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
                far_beyond(input->x, input->y, st->down_x, st->down_y, router->config.click_slop))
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
        }
        else if (router->capture_window != 0) {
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
                    router->pointer_valid ? target_at(front_to_back, count, router->px, router->py)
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
                        deliver(router, router->active, &act, DELIVER_APP, 0);
                    }
                    if (client != 0) {
                        act.type = WS_EVENT_APP_ACTIVATED;
                        deliver(router, client, &act, DELIVER_APP, 0);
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
        }
        else {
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
        deliver(router, client, &ev, DELIVER_JOIN, 0);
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
    }
    else {
        ev.type = WS_EVENT_FLAGS_CHANGED;
        ev.key_code = input->key_code;
    }
    ev.window = ac != NULL ? ac->key_window : 0;
    ev.modifiers = modifiers;
    ev.time_ns = time_ns;
    if (input->type != WS_INPUT_KEY) {
        deliver(router, active, &ev, DELIVER_NORMAL, 0);
        return WS_OK;
    }
    if (input->down) {
        if (input->repeat || ac == NULL || key_find(ac, input->key_code, NULL) != NULL) {
            deliver(router, active, &ev, DELIVER_NORMAL, 0);
            return WS_OK;
        }
        // A press keeps a place for its KEY_UP.
        if (deliver(router, active, &ev, DELIVER_RESERVE, 0)) {
            if (ac->key_count < ac->key_cap) {
                ac->keys[ac->key_count].key_code = input->key_code;
                ac->keys[ac->key_count].down_no = ev.number;
                ac->keys[ac->key_count].taken = false;
                ac->key_count++;
            }
            else if (ac->q.reserved > 0) {
                ac->q.reserved--;
            }
        }
        return WS_OK;
    }
    // The release goes to the active client. Its kept place is on the client that got the
    // press; when that is another client the place moves here first.
    size_t at = 0;
    if (ac != NULL && key_find(ac, input->key_code, &at) != NULL) {
        uint32_t down_no = ac->keys[at].down_no;
        key_remove(ac, at);
        deliver(router, active, &ev, DELIVER_CONVERT, down_no);
        return WS_OK;
    }
    struct client *holder = NULL;
    size_t holder_at = 0;
    for (size_t i = 0; i < router->client_count && holder == NULL; i++) {
        struct client *c = router->clients[i];
        if (c == ac)
            continue;
        if (key_find(c, input->key_code, &holder_at) != NULL)
            holder = c;
    }
    if (holder != NULL) {
        key_remove(holder, holder_at);
        if (holder->q.reserved > 0)
            holder->q.reserved--;
        if (ac != NULL) {
            size_t need = 1u + app_places(router);
            if (ac->q.count + ac->q.reserved + need <= router->config.queue_limit ||
                make_room(router, ac, need)) {
                ac->q.reserved++;
                deliver(router, active, &ev, DELIVER_CONVERT, 0);
                return WS_OK;
            }
        }
    }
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
        deliver(router, router->active, &ev, DELIVER_APP, 0);
    }
    if (client != 0) {
        ev.type = WS_EVENT_APP_ACTIVATED;
        deliver(router, client, &ev, DELIVER_APP, 0);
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
    if (out->type == WS_EVENT_KEY_DOWN && out->repeat == 0) {
        size_t at;
        struct key_slot *slot = key_find(c, out->key_code, &at);
        if (slot != NULL && slot->down_no == out->number)
            slot->taken = true;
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

ws_client_id ws_router_waiting(const struct ws_router *router, ws_client_id after)
{
    if (after == UINT32_MAX)
        return 0;
    for (size_t i = client_place(router, after + 1); i < router->client_count; i++) {
        if (router->clients[i]->q.count > 0)
            return router->clients[i]->id;
    }
    return 0;
}

uint64_t ws_router_dropped(const struct ws_router *router, ws_client_id client)
{
    const struct client *c = find_client(router, client);
    return c != NULL ? c->q.dropped : 0;
}

// A queued KEY_DOWN that is removed (its window went away) also gives up the place kept
// for its KEY_UP.
static void drop_key_press(struct client *c, const struct qitem *item)
{
    if (item->ev.type != WS_EVENT_KEY_DOWN || item->ev.repeat != 0)
        return;
    size_t at;
    struct key_slot *slot = key_find(c, item->ev.key_code, &at);
    if (slot != NULL && slot->down_no == item->ev.number) {
        key_remove(c, at);
        if (c->q.reserved > 0)
            c->q.reserved--;
    }
}

static bool holds_window(const ws_window_id *windows, size_t count, ws_window_id window)
{
    size_t low = 0;
    while (count > 0) {
        size_t half = count / 2;
        if (windows[low + half] == window)
            return true;
        if (windows[low + half] < window) {
            low += half + 1;
            count -= half + 1;
        }
        else {
            count = half;
        }
    }
    return false;
}

// Takes out the events of the windows, but an UP, KEY_UP or EXITED only when its press or
// ENTERED goes too.
static void queue_windows_gone(struct ws_router *router, struct client *c,
                               const ws_window_id *windows, size_t count)
{
    struct queue *q = &c->q;
    size_t first = 0;
    while (first < q->count &&
           !holds_window(windows, count, q->items[(q->head + first) % q->cap].ev.window)) {
        WS_WORK(1);
        first++;
    }
    if (first == q->count)
        return;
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
            if (ev->type == WS_EVENT_MOUSE_DOWN || ev->type == WS_EVENT_MOUSE_ENTERED ||
                ev->type == WS_EVENT_KEY_DOWN)
                pair_set_insert(set, set_cap - 1, pair_key(ev->type, ev->number));
        }
        size_t keep = 0;
        for (size_t i = 0; i < q->count; i++) {
            struct qitem item = q->items[(q->head + i) % q->cap];
            WS_WORK(1);
            bool remove = false;
            if (holds_window(windows, count, item.ev.window)) {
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
                case WS_EVENT_KEY_UP: // without a pair the client had no KEY_DOWN
                    remove =
                        item.pair_no == 0 ||
                        pair_set_holds(set, set_cap - 1, pair_key(WS_EVENT_KEY_DOWN, item.pair_no));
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
            drop_key_press(c, &item);
        }
        q->count = keep;
        free(set);
        return;
    }
    // No memory for the set: the same decision, back to front, in place.
    for (size_t idx = q->count; idx > 0; idx--) {
        size_t i = idx - 1;
        struct qitem *item = &q->items[(q->head + i) % q->cap];
        bool remove = false;
        if (holds_window(windows, count, item->ev.window)) {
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
            case WS_EVENT_KEY_UP:
                remove = item->pair_no == 0 || q_holds_number(q, item->pair_no, WS_EVENT_KEY_DOWN);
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
        drop_key_press(c, item);
        q_remove_at(q, i);
    }
}

void ws_router_windows_gone(struct ws_router *router, ws_client_id client,
                            const ws_window_id *windows, size_t count)
{
    if (router == NULL || count == 0)
        return;
    for (uint32_t b = 0; b < BUTTON_COUNT; b++) {
        struct button_state *st = &router->buttons[b];
        if (st->down && holds_window(windows, count, st->window) && st->sent && !st->taken) {
            struct client *c = find_client(router, st->client);
            if (c != NULL && c->q.reserved > 0)
                c->q.reserved--;
            st->sent = false;
            st->has_rsv = false;
            st->client = 0;
        }
    }
    if (holds_window(windows, count, router->capture_window)) {
        router->capture_window = 0;
        router->capture_client = 0;
    }
    struct client *c = find_client(router, client);
    if (c == NULL)
        return;
    if (holds_window(windows, count, c->key_window))
        c->key_window = 0;
    queue_windows_gone(router, c, windows, count);
    if (holds_window(windows, count, router->hover.window)) {
        if (router->hover.rsv) {
            struct client *over = find_client(router, router->hover.client);
            if (over != NULL && over->q.reserved > 0)
                over->q.reserved--;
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
    free(c->keys);
    size_t at = client_place(router, client);
    router->client_count--;
    memmove(&router->clients[at], &router->clients[at + 1],
            (router->client_count - at) * sizeof(*router->clients));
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
        free(router->clients[i]->keys);
        free(router->clients[i]);
    }
    free(router->clients);
    free(router);
}
