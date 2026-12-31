// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// How it holds together (ADR-594):
//
//   - a window has two states. BASE is what all commits sent so far make of it, BELIEF is what
//     the waiting changes make of that. state_apply is the only function that changes one: it
//     runs on BELIEF when the program makes a change and on BASE when that is sent. While the
//     client is not READY the two are the same;
//   - whatever the server's scene may have become, sending all of BASE puts it right. That is the
//     restore after a loss and the repair after a refused commit (send_base);
//   - every message sent has a record, and the records are in the order of the messages. The
//     server answers in that order, so an answer is always for the first one;
//   - records and notices lie in the window, surface, commit or event they are about, and those
//     that will surely be needed later are made with the first. So a loss, the restore and an
//     answer need no memory, and cannot fail half way.

#include "ws_client.h"

#include <math.h>

#include "../shared/ws_table.h"

// The server ends a client with more than 1024 open requests. The program's own messages stay
// below this, which leaves room for what the client half sends by itself.
#define OPEN_PROGRAM_MAX 640u
#define OPEN_RESTORE_MAX 256u // ws_client.h
#define OPEN_REMOVE_MAX 900u
// The windows a server lets one program have.
#define WINDOWS_MAX 4096u
// Commits of the client half. One send_base takes at most half of them: five SETs and two ORDERs,
// or one DESTROY, for each window are 28 commits.
#define OWN_COMMITS_MAX 64u

enum { BASE, BELIEF, STATES };

enum { SET_BOUNDS, SET_LEVEL, SET_ALPHA, SET_FLAGS, SET_SURFACE, SETS };

// Something for the program. What it is part of, or has its memory from, is `memory`, which is
// freed once it was read; NULL when it lives on.
struct notice {
    struct ws_link link;
    bool waiting;
    bool is_event; // counts for WS_CLIENT_EVENTS_MAX
    void *memory;
    struct ws_message message;
};

enum record_kind {
    RECORD_HELLO,
    RECORD_REQUEST,     // struct request
    RECORD_COMMIT,      // struct commit, the program's
    RECORD_OWN_COMMIT,  // struct own_commit
    RECORD_RESTORE,     // struct window
    RECORD_ADD_SURFACE, // struct surface
    RECORD_REMOVE_SURFACE,
    RECORD_WISH, // struct wish
};

// A message without its answer.
struct record {
    struct ws_link link;
    enum record_kind kind;
    uint32_t serial;
    void *owner;
};

struct window_state {
    bool exists;
    bool was_shown; // on screen, now or before: only then a server tells others its bounds
    struct ws_window_info info;
    uint32_t surface;
    struct ws_link place; // in the client's `order` of this state, when on screen
};

struct window {
    ws_window_id id; // the table's key
    uint8_t ticket[WS_WIRE_TOKEN_SIZE];
    bool sent;               // the server has it, or was asked to restore it
    uint32_t destroy_serial; // of the commit without an answer that destroys it, else 0
    bool destroy_due;        // the server refused that, or was never asked
    // The surface that the client half's own commit `own_serial` gave it, while that one has no
    // answer.
    uint32_t own_serial;
    uint32_t own_surface;
    uint16_t waiting[SETS]; // the place + 1 of its waiting SET of each kind
    // When BELIEF does not exist the program destroyed it, and it is here only until the server
    // did that too.
    struct window_state state[STATES];
    struct notice visibility; // or, for one that could not be restored, its end
    struct record restore;
    struct ws_link queue; // to be restored
};

struct surface {
    uint32_t number; // the table's key
    void *memory;
    struct ws_surface_info info;
    uint32_t windows[STATES]; // whose contents it is
    bool cursor;              // of the wish, sent or not
    uint32_t flights;         // messages without an answer that show it
    bool held;                // by the server, since `held_serial` at the latest
    uint32_t held_serial;     // of the last accepted message that shows it
    bool in_use;              // what the program was told; see surface_settle
    bool sent;                // ADD_SURFACE
    bool remove_sent;
    bool removed;           // by the program: here only until the server knows
    struct notice released; // or, for one that was refused, that
    struct record add;
    struct record remove;
    struct ws_link queue; // to be added, or to be removed
};

// A commit of the program, from ws_client_commit until its end is read as a notice.
struct commit {
    struct record record;
    struct notice end; // PRESENTED, or the refusal
    struct ws_link owed;
    uint32_t serial;
    bool destroys; // some window
    size_t surface_count;
    uint32_t surfaces[]; // that it shows
};

struct own_commit {
    struct record record;
    struct ws_link owed;
    uint32_t serial;
    bool under_way; // sent and without its PRESENTED or its refusal
    bool pays;      // the last one of a restore: with it the commits from before are PRESENTED
};

struct request {
    struct record record;
    struct ws_link link; // in the client's `requests`
    uint16_t type;
    struct window *window; // for the one that CREATE_WINDOW makes
    bool replied;          // a list's REPLY came
    uint32_t left;         // entries of a list still to come
    bool answered;
    struct ws_message answer;
};

// Something of which the server needs only the last wish.
struct wish {
    struct record record;
    bool under_way;
    bool due;         // the wish changed after the message that is under way
    uint32_t surface; // that the message under way shows, for the cursor
    struct notice refusal;
};

// A button or key that is down, a window that was entered, or being active: `end` is the event
// that ends it, kept from the start so that it can always be given out.
struct hold {
    struct ws_link link;
    struct notice end;
};

enum activity { ACTIVITY_NO_WISH, ACTIVITY_ON, ACTIVITY_OFF };

struct ws_client {
    struct ws_client_host host;
    enum ws_client_state state;
    bool broken; // a `send` failed: ws_client_lost comes
    uint32_t serial;
    uint32_t epoch;
    ws_client_id number;
    uint8_t token[WS_WIRE_TOKEN_SIZE];

    struct record hello;
    struct ws_link records; // of all messages without an answer, oldest first
    uint32_t open;          // how many
    struct ws_link notices;
    size_t events_waiting;
    struct notice displays_changed;

    struct ws_table windows;
    struct ws_table surfaces;
    uint32_t last_surface;
    struct ws_link order[STATES]; // windows on screen, front to back
    struct ws_link restores;      // windows still to be restored
    struct ws_link adds;          // surfaces still to be added
    struct ws_link removes;       // surfaces still to be removed

    struct ws_op waiting[WS_WIRE_MAX_OPS]; // the kind is 0 for one that was taken back
    size_t waiting_count;
    size_t waiting_live; // without those

    struct ws_link commits_owed; // the program's, accepted and not PRESENTED
    struct ws_link commits_lost; // the program's, from before a loss
    size_t commit_count;         // the program's in all, until their end is known
    struct ws_link own_owed;
    struct own_commit own[OWN_COMMITS_MAX];
    size_t own_under_way;
    size_t own_unanswered;
    bool repair_due;  // a commit was refused: send_base
    bool repair_held; // and that was refused too: not before the next commit of the program

    struct ws_link requests; // until their answer is taken
    size_t request_count;
    size_t creates; // requests whose window will need a place in the table

    struct ws_link holds;
    struct ws_event last_event; // for the time and modifiers of those that end holds
    bool server_active;         // what the server said last, told to the program or not

    ws_window_id key_window;
    struct ws_cursor cursor;
    enum activity activity;
    struct wish key_wish;
    struct wish cursor_wish;
    struct wish activity_wish;

    uint8_t buffer[WS_WIRE_MAX_MESSAGE];
};

// ---- notices ----

static void notice_withdraw(struct ws_client *c, struct notice *notice)
{
    if (!notice->waiting)
        return;
    ws_list_remove(&notice->link);
    notice->waiting = false;
    if (notice->is_event)
        c->events_waiting--;
}

// Puts it last, with what its message says now.
static void notice_post(struct ws_client *c, struct notice *notice)
{
    notice_withdraw(c, notice);
    ws_list_append(&c->notices, &notice->link);
    notice->waiting = true;
    if (notice->is_event)
        c->events_waiting++;
}

static void notice_reply(struct ws_client *c, struct notice *notice, uint32_t serial,
                         uint32_t status, uint32_t value)
{
    notice->message = (struct ws_message){.type = WS_MSG_REPLY, .serial = serial};
    notice->message.u.reply.status = status;
    notice->message.u.reply.value = value;
    notice_post(c, notice);
}

bool ws_client_next_notice(struct ws_client *client, struct ws_message *out)
{
    if (ws_list_empty(&client->notices))
        return false;
    struct notice *notice = WS_LINK_OWNER(client->notices.next, struct notice, link);
    *out = notice->message;
    notice_withdraw(client, notice);
    free(notice->memory);
    return true;
}

// ---- sending ----

static bool connected(const struct ws_client *c)
{
    return !c->broken && c->state != WS_CLIENT_OFFLINE && c->state != WS_CLIENT_REFUSED;
}

static uint32_t next_serial(const struct ws_client *c)
{
    return c->serial == UINT32_MAX ? 1 : c->serial + 1;
}

// Sends what is in the buffer. When that fails the record waits for ws_client_lost with the rest.
static void send_buffer(struct ws_client *c, struct record *record, size_t length, void *memory)
{
    c->serial = next_serial(c);
    record->serial = c->serial;
    ws_list_append(&c->records, &record->link);
    c->open++;
    if (!c->broken && !c->host.send(c->host.context, c->buffer, length, memory))
        c->broken = true;
}

static void send_message(struct ws_client *c, struct record *record, struct ws_message message,
                         void *memory)
{
    message.serial = next_serial(c);
    size_t length = ws_wire_encode(&message, c->buffer, sizeof c->buffer);
    send_buffer(c, record, length, memory);
}

static void record_init(struct record *record, enum record_kind kind, void *owner)
{
    record->kind = kind;
    record->owner = owner;
}

// ---- surfaces: who uses them ----

static struct surface *surface_find(const struct ws_client *c, uint32_t number)
{
    return ws_table_find(&c->surfaces, number);
}

static struct surface *surface_known(const struct ws_client *c, uint32_t number)
{
    struct surface *surface = surface_find(c, number);
    return surface == NULL || surface->removed ? NULL : surface;
}

// After any change of who uses the surface: tells the program when nobody does any more.
static void surface_settle(struct ws_client *c, struct surface *surface)
{
    bool in_use = surface->windows[BASE] > 0 || surface->windows[BELIEF] > 0 || surface->cursor ||
                  surface->flights > 0 || surface->held;
    if (in_use == surface->in_use)
        return;
    surface->in_use = in_use;
    if (in_use) {
        notice_withdraw(c, &surface->released);
        return;
    }
    if (surface->removed)
        return;
    struct ws_message *message = &surface->released.message;
    *message = (struct ws_message){.type = WS_MSG_SURFACE_RELEASED};
    message->u.released.surface = surface->number;
    message->u.released.commit_serial = c->serial;
    notice_post(c, &surface->released);
}

static void surface_free(struct ws_client *c, struct surface *surface)
{
    notice_withdraw(c, &surface->released);
    ws_table_remove(&c->surfaces, surface);
    free(surface);
}

// A message that shows the surface was sent.
static void surface_flight(struct ws_client *c, uint32_t number)
{
    struct surface *surface = surface_find(c, number);
    if (surface == NULL)
        return;
    surface->flights++;
    surface_settle(c, surface);
}

// And answered.
static void surface_landed(struct ws_client *c, uint32_t number, uint32_t serial, bool accepted)
{
    struct surface *surface = surface_find(c, number);
    if (surface == NULL) // the server refused to add it, and with it this message
        return;
    surface->flights--;
    if (accepted) {
        surface->held = true;
        surface->held_serial = serial;
    }
    surface_settle(c, surface);
}

// ---- windows and their two states ----

static struct window *window_find(const struct ws_client *c, ws_window_id id)
{
    struct window *window = ws_table_find(&c->windows, id);
    return window == NULL || !window->state[BELIEF].exists ? NULL : window;
}

static void state_init(struct window *window, int which, ws_client_id client)
{
    struct window_state *state = &window->state[which];
    memset(state, 0, sizeof *state);
    state->exists = true;
    state->info.window = window->id;
    state->info.client = client;
    state->info.alpha = 1.0f;
}

static void state_surface(struct ws_client *c, struct window *window, int which, uint32_t number)
{
    struct surface *old = surface_find(c, window->state[which].surface);
    struct surface *new = surface_find(c, number);
    window->state[which].surface = number;
    if (new != NULL) {
        new->windows[which]++;
        surface_settle(c, new);
    }
    if (old != NULL) {
        old->windows[which]--;
        surface_settle(c, old);
    }
}

static void state_order(struct ws_client *c, struct window *window, int which, uint32_t place,
                        ws_window_id relative)
{
    struct window_state *state = &window->state[which];
    if (state->info.on_screen)
        ws_list_remove(&state->place);
    state->info.on_screen = place != WS_PLACE_OUT;
    if (place == WS_PLACE_OUT)
        return;
    state->was_shown = true;
    // Beside another client's window, or one that has gone, is beside all.
    struct window *anchor = ws_table_find(&c->windows, relative);
    struct ws_link *list = &c->order[which];
    struct ws_link *next = place == WS_PLACE_ABOVE ? list->next : list;
    if (anchor != NULL && anchor->state[which].info.on_screen) {
        struct ws_link *beside = &anchor->state[which].place;
        next = place == WS_PLACE_ABOVE ? beside : beside->next;
    }
    ws_list_insert(next, &state->place);
}

static void state_end(struct ws_client *c, struct window *window, int which)
{
    state_order(c, window, which, WS_PLACE_OUT, 0);
    state_surface(c, window, which, 0);
    window->state[which].exists = false;
}

static void state_apply(struct ws_client *c, struct window *window, int which,
                        const struct ws_op *op)
{
    struct ws_window_info *info = &window->state[which].info;
    switch (op->kind) {
    case WS_OP_SET_BOUNDS:
        info->bounds = op->u.bounds;
        break;
    case WS_OP_SET_LEVEL:
        info->level = op->u.level;
        break;
    case WS_OP_SET_ALPHA:
        info->alpha = op->u.alpha;
        break;
    case WS_OP_SET_FLAGS:
        info->flags = op->u.flags;
        break;
    case WS_OP_SET_SURFACE:
        state_surface(c, window, which, op->u.contents.surface);
        break;
    case WS_OP_ORDER:
        state_order(c, window, which, op->u.order.place, op->u.order.relative);
        break;
    default: // WS_OP_DESTROY; change_check let no other through
        state_end(c, window, which);
        break;
    }
}

// Takes the window out of everything but its own memory.
static void window_remove(struct ws_client *c, struct window *window)
{
    for (int which = 0; which < STATES; which++) {
        if (window->state[which].exists)
            state_end(c, window, which);
    }
    notice_withdraw(c, &window->visibility);
    ws_table_remove(&c->windows, window);
}

static void window_free(struct ws_client *c, struct window *window)
{
    window_remove(c, window);
    free(window);
}

// ---- input that must have its end ----

static uint16_t event_end(uint16_t type)
{
    switch (type) {
    case WS_EVENT_MOUSE_DOWN:
        return WS_EVENT_MOUSE_UP;
    case WS_EVENT_KEY_DOWN:
        return WS_EVENT_KEY_UP;
    case WS_EVENT_MOUSE_ENTERED:
        return WS_EVENT_MOUSE_EXITED;
    case WS_EVENT_APP_ACTIVATED:
        return WS_EVENT_APP_DEACTIVATED;
    default:
        return 0;
    }
}

// The hold that an event of type `end` ends: that of the same button, key or window.
static struct hold *hold_find(const struct ws_client *c, uint16_t end, const struct ws_event *event)
{
    for (struct ws_link *at = c->holds.next; at != &c->holds; at = at->next) {
        struct hold *hold = WS_LINK_OWNER(at, struct hold, link);
        const struct ws_event *kept = &hold->end.message.u.event;
        if (kept->type != end)
            continue;
        if ((end == WS_EVENT_MOUSE_UP && kept->button != event->button) ||
            (end == WS_EVENT_KEY_UP && kept->key_code != event->key_code) ||
            (end == WS_EVENT_MOUSE_EXITED && kept->window != event->window))
            continue;
        return hold;
    }
    return NULL;
}

static struct hold *hold_new(const struct ws_event *event, uint16_t end)
{
    struct hold *hold = calloc(1, sizeof *hold);
    if (hold == NULL)
        return NULL;
    hold->end.is_event = true;
    hold->end.memory = hold;
    hold->end.message.type = WS_MSG_EVENT;
    struct ws_event *kept = &hold->end.message.u.event;
    kept->type = end;
    kept->button = event->button;
    kept->key_code = event->key_code;
    kept->window = event->window;
    kept->x = event->x;
    kept->y = event->y;
    kept->window_x = event->window_x;
    kept->window_y = event->window_y;
    return hold;
}

// Ends it without the server: the last place, the last event's time.
static void hold_end(struct ws_client *c, struct hold *hold)
{
    struct ws_event *event = &hold->end.message.u.event;
    if (++c->last_event.number == 0)
        c->last_event.number = 1;
    event->number = c->last_event.number;
    event->time_ns = c->last_event.time_ns;
    event->modifiers = c->last_event.modifiers;
    ws_list_remove(&hold->link);
    notice_post(c, &hold->end);
}

static bool told_active(const struct ws_client *c)
{
    return hold_find(c, WS_EVENT_APP_DEACTIVATED, &c->last_event) != NULL;
}

static void deactivate(struct ws_client *c)
{
    struct hold *hold = hold_find(c, WS_EVENT_APP_DEACTIVATED, &c->last_event);
    if (hold != NULL)
        hold_end(c, hold);
}

static enum ws_status receive_event(struct ws_client *c, const struct ws_message *message)
{
    const struct ws_event *event = &message->u.event;
    if (c->events_waiting >= WS_CLIENT_EVENTS_MAX)
        return WS_ERR_LIMIT;
    uint16_t end = event_end(event->type);
    struct hold *ended = hold_find(c, event->type, event);
    struct hold *hold = NULL;
    bool drop = false;
    if (event->type == WS_EVENT_APP_ACTIVATED)
        drop = told_active(c);
    else if (event->type == WS_EVENT_APP_DEACTIVATED)
        drop = ended == NULL;
    if (!drop && end != 0 && hold_find(c, end, event) == NULL &&
        (event->type != WS_EVENT_MOUSE_ENTERED || window_find(c, event->window) != NULL)) {
        hold = hold_new(event, end);
        if (hold == NULL)
            return WS_ERR_NO_MEMORY;
    }
    if (!drop && ended == NULL) {
        struct notice *notice = calloc(1, sizeof *notice);
        if (notice == NULL) {
            free(hold);
            return WS_ERR_NO_MEMORY;
        }
        notice->is_event = true;
        notice->memory = notice;
        notice->message = *message;
        notice_post(c, notice);
    }
    // Nothing below can fail.
    if (ended != NULL) {
        ws_list_remove(&ended->link);
        ended->end.message = *message;
        notice_post(c, &ended->end);
    }
    if (hold != NULL)
        ws_list_append(&c->holds, &hold->link);
    if (event->type == WS_EVENT_APP_ACTIVATED || event->type == WS_EVENT_APP_DEACTIVATED) {
        c->server_active = event->type == WS_EVENT_APP_ACTIVATED;
        if (!c->activity_wish.under_way && !c->activity_wish.due)
            c->activity = ACTIVITY_NO_WISH;
    }
    c->last_event = *event;
    if (event->type >= WS_EVENT_MOUSE_DOWN && event->type <= WS_EVENT_SCROLL) {
        for (struct ws_link *at = c->holds.next; at != &c->holds; at = at->next) {
            struct ws_event *kept = &WS_LINK_OWNER(at, struct hold, link)->end.message.u.event;
            if (kept->window != event->window || kept->type == WS_EVENT_KEY_UP)
                continue;
            kept->x = event->x;
            kept->y = event->y;
            kept->window_x = event->window_x;
            kept->window_y = event->window_y;
        }
    }
    return WS_OK;
}

// ---- commits of the client half ----

struct base_writer {
    struct ws_client *client;
    struct own_commit *own; // being written
    struct own_commit *last;
    struct ws_commit_writer writer;
    uint32_t count;
};

static void base_flush(struct base_writer *base)
{
    struct ws_client *c = base->client;
    struct own_commit *own = base->own;
    if (own == NULL)
        return;
    size_t length = ws_commit_end(&base->writer);
    own->under_way = true;
    own->pays = false;
    own->serial = next_serial(c);
    record_init(&own->record, RECORD_OWN_COMMIT, own);
    c->own_under_way++;
    c->own_unanswered++;
    send_buffer(c, &own->record, length, NULL);
    base->last = own;
    base->own = NULL;
}

// Returns the serial of the commit the op goes with.
static uint32_t base_put(struct base_writer *base, const struct ws_op *op)
{
    struct ws_client *c = base->client;
    if (base->own == NULL) {
        base->own = c->own;
        while (base->own->under_way) // own_room has seen that there are enough
            base->own++;
        ws_commit_begin(&base->writer, c->buffer, sizeof c->buffer, next_serial(c));
        base->count = 0;
    }
    uint32_t serial = next_serial(c);
    ws_commit_add(&base->writer, op);
    if (++base->count == WS_WIRE_MAX_OPS)
        base_flush(base);
    return serial;
}

static bool own_room(const struct ws_client *c)
{
    return c->own_unanswered == 0 && c->own_under_way <= OWN_COMMITS_MAX / 2;
}

static void base_put_window(struct base_writer *base, struct window *window, bool restored)
{
    struct ws_client *c = base->client;
    const struct window_state *state = &window->state[BASE];
    const struct ws_window_info *info = &state->info;
    struct ws_op op = {.window = window->id};
    // One that was just restored is as a new one.
    if (!restored || info->bounds.x != 0 || info->bounds.y != 0 || info->bounds.width != 0 ||
        info->bounds.height != 0) {
        op.kind = WS_OP_SET_BOUNDS;
        op.u.bounds = info->bounds;
        base_put(base, &op);
    }
    if (!restored || info->level != 0) {
        op.kind = WS_OP_SET_LEVEL;
        op.u.level = info->level;
        base_put(base, &op);
    }
    if (!restored || info->alpha < 1.0f) {
        op.kind = WS_OP_SET_ALPHA;
        op.u.alpha = info->alpha;
        base_put(base, &op);
    }
    if (!restored || info->flags != 0) {
        op.kind = WS_OP_SET_FLAGS;
        op.u.flags = info->flags;
        base_put(base, &op);
    }
    if (!restored || state->surface != 0) {
        const struct surface *surface = surface_find(c, state->surface);
        op.kind = WS_OP_SET_SURFACE;
        memset(&op.u, 0, sizeof op.u);
        if (surface != NULL) {
            op.u.contents.surface = surface->number;
            op.u.contents.width = surface->info.width;
            op.u.contents.height = surface->info.height;
            op.u.contents.damage.width = (int32_t)surface->info.width;
            op.u.contents.damage.height = (int32_t)surface->info.height;
        }
        window->own_surface = state->surface;
        window->own_serial = base_put(base, &op);
        surface_flight(c, state->surface);
    }
    if (info->on_screen != 0 || (restored && !state->was_shown))
        return; // it gets its place with the others, or never had one
    op.kind = WS_OP_ORDER;
    memset(&op.u, 0, sizeof op.u);
    if (state->was_shown) { // in and out in one commit: it counts as shown, and nobody sees it
        if (base->own != NULL && base->count + 2 > WS_WIRE_MAX_OPS)
            base_flush(base);
        op.u.order.place = WS_PLACE_ABOVE;
        base_put(base, &op);
        op.u.order.place = WS_PLACE_OUT;
    }
    base_put(base, &op);
}

// Makes the server's windows what BASE says. `restored`: the server has them as new. Returns the
// last commit, or NULL when there was nothing to say.
static struct own_commit *send_base(struct ws_client *c, bool restored)
{
    struct base_writer base = {.client = c};
    struct ws_op op = {.kind = WS_OP_DESTROY};
    for (size_t i = 0; i < c->windows.count; i++) {
        struct window *window = c->windows.items[i];
        if (!window->destroy_due)
            continue;
        op.window = window->id;
        window->destroy_due = false;
        window->destroy_serial = base_put(&base, &op);
    }
    for (size_t i = 0; i < c->windows.count; i++) {
        struct window *window = c->windows.items[i];
        if (window->state[BASE].exists)
            base_put_window(&base, window, restored);
    }
    op.kind = WS_OP_ORDER;
    op.u.order.place = WS_PLACE_ABOVE;
    op.u.order.relative = 0;
    for (struct ws_link *at = c->order[BASE].previous; at != &c->order[BASE]; at = at->previous) {
        op.window = WS_LINK_OWNER(at, struct window, state[BASE].place)->id;
        base_put(&base, &op);
    }
    base_flush(&base);
    return base.last;
}

// The commits from before a loss, which nobody else will answer.
static void commits_pay(struct ws_client *c, uint64_t time)
{
    while (!ws_list_empty(&c->commits_lost)) {
        struct commit *commit = WS_LINK_OWNER(c->commits_lost.next, struct commit, owed);
        ws_list_remove(&commit->owed);
        c->commit_count--;
        commit->end.message = (struct ws_message){.type = WS_MSG_PRESENTED};
        commit->end.message.u.presented.commit_serial = commit->serial;
        commit->end.message.u.presented.time_ns = time;
        notice_post(c, &commit->end);
    }
}

// ---- what is sent when it can be ----

static void send_wish(struct ws_client *c, struct wish *wish)
{
    struct ws_message message = {0};
    if (wish == &c->key_wish) {
        message.type = WS_MSG_SET_KEY_WINDOW;
        message.u.window.window = c->key_window;
    }
    else if (wish == &c->cursor_wish) {
        message.type = WS_MSG_SET_CURSOR;
        message.u.cursor = c->cursor;
        wish->surface = c->cursor.surface;
        surface_flight(c, wish->surface);
    }
    else {
        message.type = WS_MSG_ACTIVATE;
        message.u.activate.active = c->activity == ACTIVITY_ON;
    }
    wish->due = false;
    wish->under_way = true;
    send_message(c, &wish->record, message, NULL);
}

static void send_add(struct ws_client *c, struct surface *surface)
{
    struct ws_message message = {.type = WS_MSG_ADD_SURFACE};
    message.u.add_surface = surface->info;
    surface->sent = true;
    send_message(c, &surface->add, message, surface->memory);
}

static void send_removes(struct ws_client *c)
{
    for (struct ws_link *at = c->removes.next, *next; at != &c->removes; at = next) {
        struct surface *surface = WS_LINK_OWNER(at, struct surface, queue);
        next = at->next;
        if (surface->windows[BASE] > 0) // the commit that replaces it still waits
            continue;
        if (c->open >= OPEN_REMOVE_MAX)
            return;
        ws_list_remove(at);
        surface->remove_sent = true;
        struct ws_message message = {.type = WS_MSG_REMOVE_SURFACE};
        message.u.surface.surface = surface->number;
        send_message(c, &surface->remove, message, NULL);
    }
}

// Windows, then surfaces, then their state and what else was wished: ws_client_connected.
static void restore_continue(struct ws_client *c)
{
    while (c->open < OPEN_RESTORE_MAX && !ws_list_empty(&c->restores)) {
        struct window *window = WS_LINK_OWNER(c->restores.next, struct window, queue);
        ws_list_remove(&window->queue);
        window->sent = true;
        struct ws_message message = {.type = WS_MSG_RESTORE_WINDOW};
        message.u.ticket.window = window->id;
        memcpy(message.u.ticket.ticket, window->ticket, sizeof window->ticket);
        send_message(c, &window->restore, message, NULL);
    }
    while (c->open < OPEN_RESTORE_MAX && !ws_list_empty(&c->adds)) {
        struct surface *surface = WS_LINK_OWNER(c->adds.next, struct surface, queue);
        ws_list_remove(&surface->queue);
        send_add(c, surface);
    }
    if (c->open > 0)
        return;
    struct own_commit *last = send_base(c, true);
    if (last != NULL)
        last->pays = true;
    else
        commits_pay(c, 0);
    c->state = WS_CLIENT_READY;
    c->key_wish.due = c->key_window != 0;
    c->cursor_wish.due = c->cursor.shape != WS_CURSOR_ARROW;
    if (c->activity == ACTIVITY_NO_WISH && told_active(c))
        c->activity = ACTIVITY_ON;
    c->activity_wish.due = c->activity == ACTIVITY_ON;
    if (c->activity == ACTIVITY_OFF) // the program was told, and a new server knows no other
        c->activity = ACTIVITY_NO_WISH;
    notice_post(c, &c->displays_changed);
}

// Sends all that waits for something and need not wait any more.
static void send_due(struct ws_client *c)
{
    if (c->state == WS_CLIENT_RESTORING && !c->broken)
        restore_continue(c);
    if (c->state != WS_CLIENT_READY || c->broken)
        return;
    if (c->repair_due && !c->repair_held && own_room(c)) {
        c->repair_due = false;
        send_base(c, false);
    }
    send_removes(c);
    struct wish *const wishes[] = {&c->key_wish, &c->cursor_wish, &c->activity_wish};
    for (size_t i = 0; i < sizeof wishes / sizeof wishes[0]; i++) {
        if (wishes[i]->due && !wishes[i]->under_way)
            send_wish(c, wishes[i]);
    }
}

// ---- answers ----

static void record_done(struct ws_client *c, struct record *record)
{
    ws_list_remove(&record->link);
    c->open--;
}

static enum ws_status answer_hello(struct ws_client *c, const struct ws_message *message)
{
    if (message->type == WS_MSG_REPLY && message->u.reply.status == WS_ERR_VERSION) {
        record_done(c, &c->hello);
        c->state = WS_CLIENT_REFUSED;
        commits_pay(c, 0);
        return WS_OK;
    }
    if (message->type != WS_MSG_WELCOME || message->u.welcome.version != WS_WIRE_VERSION ||
        message->u.welcome.client == 0 || message->u.welcome.epoch == 0)
        return WS_ERR_INVALID;
    record_done(c, &c->hello);
    c->state = WS_CLIENT_RESTORING;
    c->epoch = message->u.welcome.epoch;
    c->number = message->u.welcome.client;
    memcpy(c->token, message->u.welcome.token, sizeof c->token);
    for (size_t i = 0; i < c->windows.count; i++) {
        struct window *window = c->windows.items[i];
        for (int which = 0; which < STATES; which++)
            window->state[which].info.client = c->number;
        ws_list_append(&c->restores, &window->queue);
    }
    for (size_t i = 0; i < c->surfaces.count; i++) {
        struct surface *surface = c->surfaces.items[i];
        ws_list_append(&c->adds, &surface->queue);
    }
    return WS_OK;
}

static void request_finish(struct ws_client *c, struct request *request,
                           const struct ws_message *answer)
{
    if (request->type == WS_MSG_CREATE_WINDOW)
        c->creates--;
    free(request->window);
    request->window = NULL;
    request->answered = true;
    request->answer = *answer;
}

static enum ws_status answer_create(struct ws_client *c, struct request *request,
                                    const struct ws_message *message)
{
    struct ws_message answer = *message;
    if (message->type == WS_MSG_WINDOW_CREATED) {
        ws_window_id id = message->u.ticket.window;
        if (id == 0 || c->windows.count >= WINDOWS_MAX || ws_table_find(&c->windows, id) != NULL)
            return WS_ERR_INVALID;
        struct window *window = request->window;
        request->window = NULL;
        window->id = id;
        memcpy(window->ticket, message->u.ticket.ticket, sizeof window->ticket);
        window->sent = true;
        record_init(&window->restore, RECORD_RESTORE, window);
        for (int which = 0; which < STATES; which++)
            state_init(window, which, c->number);
        ws_table_add(&c->windows, window);
        // The program is not told the ticket.
        answer = (struct ws_message){.type = WS_MSG_REPLY, .serial = message->serial};
        answer.u.reply.value = id;
    }
    else if (message->type != WS_MSG_REPLY || message->u.reply.status == WS_OK) {
        return WS_ERR_INVALID;
    }
    record_done(c, &request->record);
    request_finish(c, request, &answer);
    return WS_OK;
}

static enum ws_status answer_list(struct ws_client *c, struct request *request,
                                  const struct ws_message *message)
{
    if (!request->replied) {
        if (message->type != WS_MSG_REPLY)
            return WS_ERR_INVALID;
        request->replied = true;
        request->answer = *message;
        request->left = message->u.reply.status == WS_OK ? message->u.reply.value : 0;
    }
    else {
        uint16_t entry =
            request->type == WS_MSG_LIST_WINDOWS ? WS_MSG_WINDOW_INFO : WS_MSG_DISPLAY_INFO;
        if (message->type != entry)
            return WS_ERR_INVALID;
        struct notice *notice = calloc(1, sizeof *notice);
        if (notice == NULL)
            return WS_ERR_NO_MEMORY;
        notice->memory = notice;
        notice->message = *message;
        notice_post(c, notice);
        request->left--;
    }
    if (request->left == 0) {
        struct ws_message answer = request->answer;
        record_done(c, &request->record);
        request_finish(c, request, &answer);
    }
    return WS_OK;
}

static enum ws_status answer_request(struct ws_client *c, struct request *request,
                                     const struct ws_message *message)
{
    if (request->type == WS_MSG_CREATE_WINDOW)
        return answer_create(c, request, message);
    if (request->type != WS_MSG_QUERY_WINDOW)
        return answer_list(c, request, message);
    if (message->type != WS_MSG_WINDOW_INFO &&
        (message->type != WS_MSG_REPLY || message->u.reply.status == WS_OK))
        return WS_ERR_INVALID;
    record_done(c, &request->record);
    request_finish(c, request, message);
    return WS_OK;
}

// The windows that a commit destroyed are gone, or must be destroyed again.
static void destroys_answered(struct ws_client *c, uint32_t serial, bool accepted)
{
    for (size_t i = c->windows.count; i > 0; i--) {
        struct window *window = c->windows.items[i - 1];
        if (window->destroy_serial != serial)
            continue;
        window->destroy_serial = 0;
        if (accepted)
            window_free(c, window);
        else
            window->destroy_due = true;
    }
}

static void answer_commit(struct ws_client *c, struct commit *commit,
                          const struct ws_message *message)
{
    bool accepted = message->u.reply.status == WS_OK;
    for (size_t i = 0; i < commit->surface_count; i++)
        surface_landed(c, commit->surfaces[i], commit->serial, accepted);
    if (commit->destroys)
        destroys_answered(c, commit->serial, accepted);
    if (accepted) {
        ws_list_append(&c->commits_owed, &commit->owed);
        return;
    }
    c->commit_count--;
    c->repair_due = true;
    commit->end.message = *message;
    notice_post(c, &commit->end);
}

static enum ws_status answer_own_commit(struct ws_client *c, struct own_commit *own,
                                        const struct ws_message *message)
{
    bool accepted = message->u.reply.status == WS_OK;
    struct notice *refusal = NULL;
    if (!accepted) {
        refusal = calloc(1, sizeof *refusal);
        if (refusal == NULL)
            return WS_ERR_NO_MEMORY;
        refusal->memory = refusal;
        refusal->message = *message;
        refusal->message.u.reply.value = 0; // an op that the program did not write
        notice_post(c, refusal);
    }
    record_done(c, &own->record);
    c->own_unanswered--;
    for (size_t i = 0; i < c->windows.count; i++) {
        struct window *window = c->windows.items[i];
        if (window->own_serial != own->serial)
            continue;
        window->own_serial = 0;
        surface_landed(c, window->own_surface, own->serial, accepted);
    }
    destroys_answered(c, own->serial, accepted);
    if (accepted) {
        ws_list_append(&c->own_owed, &own->owed);
        return WS_OK;
    }
    own->under_way = false;
    c->own_under_way--;
    c->repair_due = true;
    c->repair_held = true;
    if (own->pays)
        commits_pay(c, 0);
    return WS_OK;
}

static void answer_restore(struct ws_client *c, struct window *window,
                           const struct ws_message *message)
{
    if (message->u.reply.status == WS_OK)
        return;
    bool known = window->state[BELIEF].exists;
    window_remove(c, window);
    if (!known) { // the program destroyed it meanwhile
        free(window);
        return;
    }
    if (c->key_window == window->id)
        c->key_window = 0;
    window->visibility.message = (struct ws_message){.type = WS_MSG_WINDOW_INFO};
    window->visibility.message.u.info.window = window->id;
    window->visibility.memory = window;
    notice_post(c, &window->visibility);
}

static void cursor_change(struct ws_client *c, const struct ws_cursor *cursor)
{
    struct surface *old = surface_find(c, c->cursor.surface);
    struct surface *new = surface_find(c, cursor->surface);
    c->cursor = *cursor;
    if (old != NULL)
        old->cursor = false;
    if (new != NULL) {
        new->cursor = true;
        surface_settle(c, new);
    }
    if (old != NULL)
        surface_settle(c, old);
    c->cursor_wish.due = c->state == WS_CLIENT_READY;
}

static void answer_add(struct ws_client *c, struct surface *surface,
                       const struct ws_message *message)
{
    if (message->u.reply.status == WS_OK)
        return;
    if (surface->removed) {
        if (!surface->remove_sent) {
            ws_list_remove(&surface->queue);
            surface_free(c, surface);
        }
        return;
    }
    uint32_t number = surface->number;
    for (size_t i = 0; i < c->windows.count; i++) {
        struct window *window = c->windows.items[i];
        for (int which = 0; which < STATES; which++) {
            if (window->state[which].surface == number)
                state_surface(c, window, which, 0);
        }
        if (window->waiting[SET_SURFACE] != 0) {
            struct ws_op *op = &c->waiting[window->waiting[SET_SURFACE] - 1];
            if (op->u.contents.surface == number)
                memset(&op->u, 0, sizeof op->u);
        }
    }
    if (c->cursor.surface == number)
        cursor_change(c, &(struct ws_cursor){.shape = WS_CURSOR_ARROW});
    c->host.forget_memory(c->host.context, surface->memory);
    ws_table_remove(&c->surfaces, surface);
    surface->released.memory = surface;
    notice_reply(c, &surface->released, message->serial, message->u.reply.status, number);
}

static void answer_wish(struct ws_client *c, struct wish *wish, const struct ws_message *message)
{
    bool accepted = message->u.reply.status == WS_OK;
    wish->under_way = false;
    if (wish == &c->cursor_wish)
        surface_landed(c, wish->surface, message->serial, accepted);
    if (!accepted) {
        notice_reply(c, &wish->refusal, message->serial, message->u.reply.status,
                     message->u.reply.value);
    }
    if (wish != &c->activity_wish)
        return;
    // After a restore the program still believes that it is active.
    if (!accepted && !c->server_active && !wish->due)
        deactivate(c);
    // One that was accepted stands until the event that comes of it: that may still be lost.
    if (!wish->due && (!accepted || told_active(c) == (c->activity == ACTIVITY_ON)))
        c->activity = ACTIVITY_NO_WISH;
}

static enum ws_status receive_answer(struct ws_client *c, const struct ws_message *message)
{
    if (ws_list_empty(&c->records))
        return WS_ERR_INVALID;
    struct record *record = WS_LINK_OWNER(c->records.next, struct record, link);
    if (record->serial != message->serial)
        return WS_ERR_INVALID;
    if (record->kind == RECORD_HELLO)
        return answer_hello(c, message);
    if (record->kind == RECORD_REQUEST)
        return answer_request(c, record->owner, message);
    if (message->type != WS_MSG_REPLY)
        return WS_ERR_INVALID;
    if (record->kind == RECORD_OWN_COMMIT)
        return answer_own_commit(c, record->owner, message);
    record_done(c, record);
    switch (record->kind) {
    case RECORD_COMMIT:
        answer_commit(c, record->owner, message);
        break;
    case RECORD_RESTORE:
        answer_restore(c, record->owner, message);
        break;
    case RECORD_ADD_SURFACE:
        answer_add(c, record->owner, message);
        break;
    case RECORD_REMOVE_SURFACE:
        surface_free(c, record->owner);
        break;
    default: // RECORD_WISH
        answer_wish(c, record->owner, message);
        break;
    }
    return WS_OK;
}

// ---- what the server sends by itself ----

static enum ws_status receive_presented(struct ws_client *c, uint32_t serial, uint64_t time)
{
    for (struct ws_link *at = c->commits_owed.next; at != &c->commits_owed; at = at->next) {
        struct commit *commit = WS_LINK_OWNER(at, struct commit, owed);
        if (commit->serial != serial)
            continue;
        ws_list_remove(at);
        c->commit_count--;
        commit->end.message = (struct ws_message){.type = WS_MSG_PRESENTED};
        commit->end.message.u.presented.commit_serial = serial;
        commit->end.message.u.presented.time_ns = time;
        notice_post(c, &commit->end);
        return WS_OK;
    }
    for (struct ws_link *at = c->own_owed.next; at != &c->own_owed; at = at->next) {
        struct own_commit *own = WS_LINK_OWNER(at, struct own_commit, owed);
        if (own->serial != serial)
            continue;
        ws_list_remove(at);
        own->under_way = false;
        c->own_under_way--;
        if (own->pays)
            commits_pay(c, time);
        return WS_OK;
    }
    return WS_ERR_INVALID;
}

static enum ws_status receive_unasked(struct ws_client *c, const struct ws_message *message)
{
    if (c->state == WS_CLIENT_GREETING)
        return WS_ERR_INVALID;
    switch (message->type) {
    case WS_MSG_EVENT:
        return receive_event(c, message);
    case WS_MSG_VISIBILITY: {
        struct window *window = window_find(c, message->u.visibility.window);
        if (window != NULL) {
            window->visibility.message = *message;
            notice_post(c, &window->visibility);
        }
        return WS_OK;
    }
    case WS_MSG_SURFACE_RELEASED: {
        struct surface *surface = surface_find(c, message->u.released.surface);
        // One that a later message shows again is not free.
        if (surface != NULL && surface->held &&
            (int32_t)(surface->held_serial - message->u.released.commit_serial) <= 0) {
            surface->held = false;
            surface_settle(c, surface);
        }
        return WS_OK;
    }
    case WS_MSG_PRESENTED:
        return receive_presented(c, message->u.presented.commit_serial,
                                 message->u.presented.time_ns);
    case WS_MSG_DISPLAYS_CHANGED:
        notice_post(c, &c->displays_changed);
        return WS_OK;
    default:
        return WS_ERR_INVALID;
    }
}

enum ws_status ws_client_receive(struct ws_client *client, const void *bytes, size_t length)
{
    struct ws_message message;
    if (!connected(client))
        return WS_ERR_OFFLINE;
    enum ws_status status = ws_wire_decode(bytes, length, &message);
    if (status != WS_OK)
        return status == WS_ERR_LIMIT ? WS_ERR_INVALID : status; // LIMIT means "later" here
    status =
        message.serial == 0 ? receive_unasked(client, &message) : receive_answer(client, &message);
    if (status == WS_OK)
        send_due(client);
    return status;
}

// ---- the connection ----

enum ws_status ws_client_connected(struct ws_client *client)
{
    if (client->state == WS_CLIENT_REFUSED)
        return WS_ERR_VERSION;
    if (client->state != WS_CLIENT_OFFLINE)
        return WS_ERR_INVALID;
    struct ws_message hello = {.type = WS_MSG_HELLO};
    hello.u.hello.version_min = WS_WIRE_VERSION;
    hello.u.hello.version_max = WS_WIRE_VERSION;
    hello.u.hello.former_epoch = client->epoch;
    hello.u.hello.former_client = client->number;
    memcpy(hello.u.hello.former_token, client->token, sizeof client->token);
    client->state = WS_CLIENT_GREETING;
    send_message(client, &client->hello, hello, NULL);
    return client->broken ? WS_ERR_OFFLINE : WS_OK;
}

enum ws_client_state ws_client_state(const struct ws_client *client)
{
    return client->broken ? WS_CLIENT_OFFLINE : client->state;
}

static void windows_lost(struct ws_client *c)
{
    for (size_t i = c->windows.count; i > 0; i--) {
        struct window *window = c->windows.items[i - 1];
        if (!window->state[BELIEF].exists)
            window_free(c, window);
    }
    // What was wished is what will be restored.
    for (size_t i = 0; i < c->windows.count; i++) {
        struct window *window = c->windows.items[i];
        window->sent = false;
        window->own_serial = 0;
        memset(window->waiting, 0, sizeof window->waiting);
        notice_withdraw(c, &window->visibility);
        window->state[BASE] = window->state[BELIEF];
    }
    ws_list_init(&c->order[BASE]);
    for (struct ws_link *at = c->order[BELIEF].next; at != &c->order[BELIEF]; at = at->next) {
        struct window *window = WS_LINK_OWNER(at, struct window, state[BELIEF].place);
        ws_list_append(&c->order[BASE], &window->state[BASE].place);
    }
    c->waiting_count = 0;
    c->waiting_live = 0;
}

static void surfaces_lost(struct ws_client *c)
{
    for (size_t i = c->surfaces.count; i > 0; i--) {
        struct surface *surface = c->surfaces.items[i - 1];
        if (surface->removed) {
            surface_free(c, surface);
            continue;
        }
        surface->sent = false;
        surface->flights = 0;
        surface->held = false;
        surface->windows[BASE] = surface->windows[BELIEF];
        surface_settle(c, surface);
    }
}

static void commits_lost(struct ws_client *c)
{
    while (!ws_list_empty(&c->commits_owed)) {
        struct ws_link *first = c->commits_owed.next;
        ws_list_remove(first);
        ws_list_append(&c->commits_lost, first);
    }
    for (struct ws_link *at = c->records.next; at != &c->records; at = at->next) {
        const struct record *record = WS_LINK_OWNER(at, struct record, link);
        if (record->kind == RECORD_COMMIT)
            ws_list_append(&c->commits_lost, &((struct commit *)record->owner)->owed);
    }
    for (size_t i = 0; i < OWN_COMMITS_MAX; i++)
        c->own[i].under_way = false;
    ws_list_init(&c->own_owed);
    c->own_under_way = 0;
    c->own_unanswered = 0;
    c->repair_due = false;
    c->repair_held = false;
}

static void input_lost(struct ws_client *c)
{
    // First the ups, then the exits. Being active lasts until the restore says otherwise.
    for (int exits = 0; exits < 2; exits++) {
        for (struct ws_link *at = c->holds.next, *next; at != &c->holds; at = next) {
            struct hold *hold = WS_LINK_OWNER(at, struct hold, link);
            uint16_t type = hold->end.message.u.event.type;
            next = at->next;
            if (type != WS_EVENT_APP_DEACTIVATED && (type == WS_EVENT_MOUSE_EXITED) == exits)
                hold_end(c, hold);
        }
    }
    c->server_active = false;
}

void ws_client_lost(struct ws_client *client)
{
    if (client->state == WS_CLIENT_OFFLINE || client->state == WS_CLIENT_REFUSED)
        return;
    for (struct ws_link *at = client->requests.next; at != &client->requests; at = at->next) {
        struct request *request = WS_LINK_OWNER(at, struct request, link);
        if (request->answered)
            continue;
        struct ws_message offline = {.type = WS_MSG_REPLY, .serial = request->record.serial};
        offline.u.reply.status = WS_ERR_OFFLINE;
        request_finish(client, request, &offline);
    }
    commits_lost(client);
    ws_list_init(&client->records);
    client->open = 0;
    ws_list_init(&client->restores);
    ws_list_init(&client->adds);
    ws_list_init(&client->removes);
    windows_lost(client);
    surfaces_lost(client);
    input_lost(client);
    if (client->activity == ACTIVITY_OFF)
        deactivate(client); // as nobody else will say it
    struct wish *const wishes[] = {&client->key_wish, &client->cursor_wish, &client->activity_wish};
    for (size_t i = 0; i < sizeof wishes / sizeof wishes[0]; i++) {
        wishes[i]->under_way = false;
        wishes[i]->due = false;
    }
    client->state = WS_CLIENT_OFFLINE;
    client->broken = false;
}

// ---- the program's requests ----

enum ws_status ws_client_request(struct ws_client *client, uint16_t type, ws_window_id window,
                                 uint32_t *serial)
{
    struct ws_message message = {.type = type};
    switch (type) {
    case WS_MSG_CREATE_WINDOW:
    case WS_MSG_LIST_DISPLAYS:
        break;
    case WS_MSG_QUERY_WINDOW:
        message.u.window.window = window;
        break;
    case WS_MSG_LIST_WINDOWS:
        if (window > 1)
            return WS_ERR_INVALID;
        message.u.list.all = window;
        break;
    default:
        return WS_ERR_INVALID;
    }
    if (ws_client_state(client) != WS_CLIENT_READY)
        return WS_ERR_OFFLINE;
    if (client->request_count >= WS_CLIENT_REQUESTS_MAX || client->open >= OPEN_PROGRAM_MAX)
        return WS_ERR_LIMIT;
    struct request *request = calloc(1, sizeof *request);
    if (request == NULL)
        return WS_ERR_NO_MEMORY;
    if (type == WS_MSG_CREATE_WINDOW) {
        // The window's place is kept now, so that its number cannot come in vain.
        request->window = calloc(1, sizeof *request->window);
        if (request->window == NULL || !ws_table_reserve(&client->windows, client->creates + 1)) {
            free(request->window);
            free(request);
            return WS_ERR_NO_MEMORY;
        }
        client->creates++;
    }
    request->type = type;
    record_init(&request->record, RECORD_REQUEST, request);
    send_message(client, &request->record, message, NULL);
    if (client->broken) {
        record_done(client, &request->record);
        request_finish(client, request, &message);
        free(request);
        return WS_ERR_OFFLINE;
    }
    ws_list_append(&client->requests, &request->link);
    client->request_count++;
    *serial = request->record.serial;
    return WS_OK;
}

bool ws_client_take_reply(struct ws_client *client, uint32_t serial, struct ws_message *out)
{
    for (struct ws_link *at = client->requests.next; at != &client->requests; at = at->next) {
        struct request *request = WS_LINK_OWNER(at, struct request, link);
        if (request->record.serial != serial)
            continue;
        if (!request->answered)
            return false;
        *out = request->answer;
        ws_list_remove(at);
        client->request_count--;
        free(request);
        return true;
    }
    return false;
}

// ---- the program's wishes ----

enum ws_status ws_client_set_key_window(struct ws_client *client, ws_window_id window)
{
    if (window != 0 && window_find(client, window) == NULL)
        return WS_ERR_NOT_FOUND;
    client->key_window = window;
    client->key_wish.due = client->state == WS_CLIENT_READY;
    send_due(client);
    return WS_OK;
}

enum ws_status ws_client_activate(struct ws_client *client, bool active)
{
    client->activity = active ? ACTIVITY_ON : ACTIVITY_OFF;
    client->activity_wish.due = client->state == WS_CLIENT_READY;
    if (client->state != WS_CLIENT_READY && !active)
        deactivate(client);
    send_due(client);
    return WS_OK;
}

enum ws_status ws_client_set_cursor(struct ws_client *client, const struct ws_cursor *cursor)
{
    if (cursor->shape == WS_CURSOR_SURFACE) {
        const struct surface *surface = surface_known(client, cursor->surface);
        if (surface == NULL)
            return WS_ERR_NOT_FOUND;
        const struct ws_surface_info *info = &surface->info;
        if (cursor->scale < 1 || cursor->scale > 4 || info->width % cursor->scale != 0 ||
            info->height % cursor->scale != 0)
            return WS_ERR_INVALID;
        uint32_t width = info->width / cursor->scale;
        uint32_t height = info->height / cursor->scale;
        if (width > WS_CURSOR_SIDE_MAX || height > WS_CURSOR_SIDE_MAX || cursor->hot_x < 0 ||
            (uint32_t)cursor->hot_x >= width || cursor->hot_y < 0 ||
            (uint32_t)cursor->hot_y >= height)
            return WS_ERR_INVALID;
    }
    else if (cursor->shape > WS_CURSOR_SURFACE || cursor->surface != 0 || cursor->scale != 0 ||
             cursor->hot_x != 0 || cursor->hot_y != 0) {
        return WS_ERR_INVALID;
    }
    cursor_change(client, cursor);
    send_due(client);
    return WS_OK;
}

// ---- changes ----

static enum ws_status contents_check(const struct ws_client *c, const struct ws_op *op)
{
    struct ws_rect damage = op->u.contents.damage;
    uint32_t width = op->u.contents.width;
    uint32_t height = op->u.contents.height;
    if (op->u.contents.surface == 0) {
        bool empty = width == 0 && height == 0 && damage.x == 0 && damage.y == 0 &&
                     damage.width == 0 && damage.height == 0;
        return empty ? WS_OK : WS_ERR_INVALID;
    }
    const struct surface *surface = surface_known(c, op->u.contents.surface);
    if (surface == NULL)
        return WS_ERR_NOT_FOUND;
    if (surface->info.width != width || surface->info.height != height || damage.x < 0 ||
        damage.y < 0 || damage.width < 0 || damage.height < 0 ||
        (int64_t)damage.x + damage.width > width || (int64_t)damage.y + damage.height > height)
        return WS_ERR_INVALID;
    return WS_OK;
}

// What the server would say of the op, and *op as it would do it.
static enum ws_status change_check(const struct ws_client *c, struct ws_op *op)
{
    if (op->kind < WS_OP_SET_BOUNDS || op->kind > WS_OP_DESTROY)
        return WS_ERR_INVALID;
    if (window_find(c, op->window) == NULL)
        return WS_ERR_NOT_FOUND;
    switch (op->kind) {
    case WS_OP_SET_BOUNDS:
        return ws_rect_valid(op->u.bounds) ? WS_OK : WS_ERR_INVALID;
    case WS_OP_SET_ALPHA:
        if (!isfinite(op->u.alpha))
            return WS_ERR_INVALID;
        op->u.alpha = fminf(fmaxf(op->u.alpha, 0.0f), 1.0f);
        return WS_OK;
    case WS_OP_SET_FLAGS:
        return (op->u.flags & ~WS_WINDOW_FLAGS_ALL) == 0 ? WS_OK : WS_ERR_INVALID;
    case WS_OP_SET_SURFACE:
        return contents_check(c, op);
    case WS_OP_ORDER: {
        ws_window_id relative = op->u.order.relative;
        if (op->u.order.place > WS_PLACE_BELOW || relative == op->window ||
            (op->u.order.place == WS_PLACE_OUT && relative != 0))
            return WS_ERR_INVALID;
        const struct window *beside = ws_table_find(&c->windows, relative);
        if (beside != NULL && !beside->state[BELIEF].exists)
            return WS_ERR_NOT_FOUND;
        if (beside != NULL && beside->state[BELIEF].info.on_screen == 0)
            return WS_ERR_INVALID;
        return WS_OK;
    }
    default:
        return WS_OK;
    }
}

static int set_of(uint16_t kind)
{
    switch (kind) {
    case WS_OP_SET_BOUNDS:
        return SET_BOUNDS;
    case WS_OP_SET_LEVEL:
        return SET_LEVEL;
    case WS_OP_SET_ALPHA:
        return SET_ALPHA;
    case WS_OP_SET_FLAGS:
        return SET_FLAGS;
    case WS_OP_SET_SURFACE:
        return SET_SURFACE;
    default:
        return -1;
    }
}

static struct ws_rect rect_join(struct ws_rect a, struct ws_rect b)
{
    if (ws_rect_empty(a))
        return b;
    if (ws_rect_empty(b))
        return a;
    int32_t left = a.x < b.x ? a.x : b.x;
    int32_t top = a.y < b.y ? a.y : b.y;
    int32_t right = a.x + a.width > b.x + b.width ? a.x + a.width : b.x + b.width;
    int32_t bottom = a.y + a.height > b.y + b.height ? a.y + a.height : b.y + b.height;
    return (struct ws_rect){left, top, right - left, bottom - top};
}

// Closes the gaps of the changes that were taken back.
static void waiting_compact(struct ws_client *c)
{
    size_t kept = 0;
    for (size_t i = 0; i < c->waiting_count; i++) {
        struct ws_op op = c->waiting[i];
        if (op.kind == 0)
            continue;
        c->waiting[kept++] = op;
        int set = set_of(op.kind);
        if (set >= 0) {
            struct window *window = ws_table_find(&c->windows, op.window);
            window->waiting[set] = (uint16_t)kept;
        }
    }
    c->waiting_count = kept;
}

// Puts the change with the waiting ones. false: there is no room for it.
static bool waiting_add(struct ws_client *c, struct window *window, const struct ws_op *op)
{
    int set = set_of(op->kind);
    if (set >= 0 && window->waiting[set] != 0) {
        struct ws_op *earlier = &c->waiting[window->waiting[set] - 1];
        struct ws_op newer = *op;
        if (set == SET_SURFACE && op->u.contents.surface != 0) {
            bool same = earlier->u.contents.surface == op->u.contents.surface;
            struct ws_rect full = {0, 0, (int32_t)op->u.contents.width,
                                   (int32_t)op->u.contents.height};
            newer.u.contents.damage =
                same ? rect_join(earlier->u.contents.damage, op->u.contents.damage) : full;
        }
        *earlier = newer;
        return true;
    }
    if (op->kind == WS_OP_DESTROY) {
        for (int i = 0; i < SETS; i++) {
            if (window->waiting[i] == 0)
                continue;
            c->waiting[window->waiting[i] - 1].kind = 0;
            window->waiting[i] = 0;
            c->waiting_live--;
        }
    }
    if (c->waiting_live == WS_WIRE_MAX_OPS)
        return false;
    if (c->waiting_count == WS_WIRE_MAX_OPS)
        waiting_compact(c);
    c->waiting[c->waiting_count++] = *op;
    c->waiting_live++;
    if (set >= 0)
        window->waiting[set] = (uint16_t)c->waiting_count;
    return true;
}

// The program destroyed it. The state that is sent, if any, still has it.
static void window_destroyed(struct ws_client *c, const struct window *window)
{
    struct ws_event entered = {.window = window->id};
    struct hold *hold = hold_find(c, WS_EVENT_MOUSE_EXITED, &entered);
    if (hold != NULL) { // the server makes no EXITED for it either
        ws_list_remove(&hold->link);
        free(hold);
    }
    if (c->key_window == window->id)
        c->key_window = 0;
}

enum ws_status ws_client_change(struct ws_client *client, const struct ws_op *op)
{
    struct ws_op change = *op;
    enum ws_status status = change_check(client, &change);
    if (status != WS_OK)
        return status;
    struct window *window = window_find(client, op->window);
    bool waits = ws_client_state(client) == WS_CLIENT_READY;
    if (waits && !waiting_add(client, window, &change))
        return WS_ERR_LIMIT;
    state_apply(client, window, BELIEF, &change);
    if (!waits)
        state_apply(client, window, BASE, &change);
    if (op->kind != WS_OP_DESTROY)
        return WS_OK;
    notice_withdraw(client, &window->visibility);
    window_destroyed(client, window);
    if (waits)
        return WS_OK;
    if (window->sent) { // the restore gives it back, and must then end it
        window->destroy_due = true;
        return WS_OK;
    }
    if (client->state == WS_CLIENT_RESTORING)
        ws_list_remove(&window->queue);
    window_free(client, window);
    send_due(client);
    return WS_OK;
}

enum ws_status ws_client_commit(struct ws_client *client, uint32_t *serial)
{
    struct ws_client *c = client;
    *serial = 0;
    if (ws_client_state(c) != WS_CLIENT_READY)
        return WS_OK;
    c->repair_held = false;
    if (c->waiting_live == 0) {
        c->waiting_count = 0;
        send_due(c);
        return WS_OK;
    }
    if (c->commit_count >= WS_CLIENT_COMMITS_MAX || c->open >= OPEN_PROGRAM_MAX)
        return WS_ERR_LIMIT;
    size_t surfaces = 0;
    for (size_t i = 0; i < c->waiting_count; i++) {
        if (c->waiting[i].kind == WS_OP_SET_SURFACE && c->waiting[i].u.contents.surface != 0)
            surfaces++;
    }
    struct commit *commit = calloc(1, sizeof *commit + surfaces * sizeof commit->surfaces[0]);
    if (commit == NULL)
        return WS_ERR_NO_MEMORY;
    record_init(&commit->record, RECORD_COMMIT, commit);
    commit->end.memory = commit;
    send_due(c); // a repair goes first, for it is of the state before this commit

    struct ws_commit_writer writer;
    commit->serial = next_serial(c);
    ws_commit_begin(&writer, c->buffer, sizeof c->buffer, commit->serial);
    for (size_t i = 0; i < c->waiting_count; i++) {
        const struct ws_op *op = &c->waiting[i];
        if (op->kind == 0)
            continue;
        struct window *window = ws_table_find(&c->windows, op->window);
        ws_commit_add(&writer, op);
        state_apply(c, window, BASE, op);
        memset(window->waiting, 0, sizeof window->waiting);
        if (op->kind == WS_OP_DESTROY) {
            window->destroy_serial = commit->serial;
            commit->destroys = true;
        }
        else if (op->kind == WS_OP_SET_SURFACE && op->u.contents.surface != 0) {
            commit->surfaces[commit->surface_count++] = op->u.contents.surface;
            surface_flight(c, op->u.contents.surface);
        }
    }
    c->waiting_count = 0;
    c->waiting_live = 0;
    c->commit_count++;
    send_buffer(c, &commit->record, ws_commit_end(&writer), NULL);
    *serial = commit->serial;
    send_due(c);
    return WS_OK;
}

const struct ws_window_info *ws_client_window(const struct ws_client *client, ws_window_id window)
{
    const struct window *found = window_find(client, window);
    return found == NULL ? NULL : &found->state[BELIEF].info;
}

// ---- the program's surfaces ----

enum ws_status ws_client_add_surface(struct ws_client *client, void *memory, uint32_t width,
                                     uint32_t height, uint32_t row_bytes, uint32_t *surface)
{
    struct ws_client *c = client;
    if (memory == NULL || width == 0 || width > WS_SURFACE_SIDE_MAX || height == 0 ||
        height > WS_SURFACE_SIDE_MAX || row_bytes % 4 != 0 || row_bytes < width * 4 ||
        row_bytes > WS_ROW_BYTES_MAX)
        return WS_ERR_INVALID;
    if (c->surfaces.count >= WS_SURFACES_MAX ||
        (c->state == WS_CLIENT_READY && c->open >= OPEN_PROGRAM_MAX))
        return WS_ERR_LIMIT;
    struct surface *new = calloc(1, sizeof *new);
    if (new == NULL || !ws_table_reserve(&c->surfaces, 1)) {
        free(new);
        return WS_ERR_NO_MEMORY;
    }
    do {
        c->last_surface++;
    } while (c->last_surface == 0 || surface_find(c, c->last_surface) != NULL);
    new->number = c->last_surface;
    new->memory = memory;
    new->info = (struct ws_surface_info){new->number, width, height, row_bytes};
    record_init(&new->add, RECORD_ADD_SURFACE, new);
    record_init(&new->remove, RECORD_REMOVE_SURFACE, new);
    ws_table_add(&c->surfaces, new);
    if (c->state == WS_CLIENT_READY)
        send_add(c, new);
    else if (c->state == WS_CLIENT_RESTORING)
        ws_list_append(&c->adds, &new->queue);
    *surface = new->number;
    send_due(c);
    return WS_OK;
}

enum ws_status ws_client_remove_surface(struct ws_client *client, uint32_t surface)
{
    struct ws_client *c = client;
    struct surface *old = surface_known(c, surface);
    if (old == NULL)
        return WS_ERR_NOT_FOUND;
    if (old->windows[BELIEF] > 0 || old->cursor)
        return WS_ERR_INVALID;
    c->host.forget_memory(c->host.context, old->memory);
    old->removed = true;
    notice_withdraw(c, &old->released);
    if (old->sent) {
        ws_list_append(&c->removes, &old->queue);
        send_due(c);
        return WS_OK;
    }
    if (c->state == WS_CLIENT_RESTORING)
        ws_list_remove(&old->queue);
    surface_free(c, old);
    send_due(c);
    return WS_OK;
}

bool ws_client_surface_free(const struct ws_client *client, uint32_t surface)
{
    const struct surface *found = surface_known(client, surface);
    return found != NULL && !found->in_use;
}

// ---- making and ending a client ----

struct ws_client *ws_client_create(const struct ws_client_host *host)
{
    if (host == NULL || host->send == NULL || host->forget_memory == NULL)
        return NULL;
    struct ws_client *c = calloc(1, sizeof *c);
    if (c == NULL)
        return NULL;
    c->host = *host;
    struct ws_link *const lists[] = {&c->records,      &c->notices,       &c->restores,
                                     &c->adds,         &c->removes,       &c->order[BASE],
                                     &c->commits_owed, &c->commits_lost,  &c->own_owed,
                                     &c->requests,     &c->order[BELIEF], &c->holds};
    for (size_t i = 0; i < sizeof lists / sizeof lists[0]; i++)
        ws_list_init(lists[i]);
    record_init(&c->hello, RECORD_HELLO, NULL);
    record_init(&c->key_wish.record, RECORD_WISH, &c->key_wish);
    record_init(&c->cursor_wish.record, RECORD_WISH, &c->cursor_wish);
    record_init(&c->activity_wish.record, RECORD_WISH, &c->activity_wish);
    c->displays_changed.message.type = WS_MSG_DISPLAYS_CHANGED;
    return c;
}

void ws_client_destroy(struct ws_client *client)
{
    if (client == NULL)
        return;
    ws_client_lost(client); // from here on nothing is with the server
    commits_pay(client, 0);
    deactivate(client);
    struct ws_message unread;
    while (ws_client_next_notice(client, &unread)) {
    }
    while (!ws_list_empty(&client->requests)) {
        struct request *request = WS_LINK_OWNER(client->requests.next, struct request, link);
        ws_list_remove(&request->link);
        free(request);
    }
    while (client->windows.count > 0)
        window_free(client, client->windows.items[client->windows.count - 1]);
    while (client->surfaces.count > 0) {
        struct surface *surface = client->surfaces.items[client->surfaces.count - 1];
        client->host.forget_memory(client->host.context, surface->memory);
        surface_free(client, surface);
    }
    free(client->windows.items);
    free(client->surfaces.items);
    free(client);
}
