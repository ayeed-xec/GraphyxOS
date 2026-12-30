// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors
// The client's end of the protocol without its transport (ws_client.h). One thread uses a
// client, the caller holds the lock. The belief is what the program has asked for, waiting
// changes included; the sent state is what the server was last told and not yet refused.
// Both are rebuilt from the waiting changes after a refused commit, and from the belief
// alone after the connection is lost, so no other memory of the server is kept.

#include "ws_client.h"

#include <stdlib.h>
#include <string.h>

// Windows this client may hold: the server's limit for one client. Restore batches are
// bounded by the transport's outstanding-request budget, not by this.
#define CLIENT_WINDOWS_MAX 4096u
// Surfaces this client may hold: three for each window.
#define CLIENT_SURFACES_MAX 12288u
// Requests waiting for their answer before more restore messages go out. The wire allows
// 1024 open requests; the header asks for never more than 256 restore messages at once.
#define CLIENT_RESTORE_BATCH 256u
// Pending answers the client remembers. The server disconnects a client past 1024 open
// requests, so a caller that never takes answers cannot grow this without end; past the
// bound a request is refused instead of remembered.
#define CLIENT_PENDING_MAX 1024u
#define CLIENT_INFLIGHT_MAX 256u // the restore sends no more without an answer

// Messages the client half sends by itself, whose answers it uses or reports.
enum client_inflight_kind {
    INFLIGHT_RESTORE_WINDOW = 1,
    INFLIGHT_ADD_SURFACE,
    INFLIGHT_REMOVE_SURFACE,
    INFLIGHT_SET_KEY_WINDOW,
    INFLIGHT_SET_CURSOR,
    INFLIGHT_ACTIVATE,
    INFLIGHT_COMMIT,
};

static void restore_advance(struct ws_client *client);
static void order_apply_sent(struct ws_client *client, uint32_t place, ws_window_id relative,
                             ws_window_id id);
// Notices waiting for ws_client_next_notice. Bounded like the pending answers: the caller
// must drain, and the server never sends more notices than the client has given it cause
// for. When it is full the newest event takes the place of the oldest, as the server keeps
// only the last VISIBILITY and SURFACE_RELEASED for a number.
#define CLIENT_NOTICES_MAX 4096u

// One window the client believes in. `sent` mirrors the fields the server was last told;
// `restore_failed` marks a window whose RESTORE_WINDOW was refused, so that nothing more is
// sent for it and the program is told it is gone.
struct client_window {
    ws_window_id id;
    bool used;
    bool destroyed; // a waiting DESTROY, dropped from the belief on the next commit
    bool restore_failed;
    bool restore_sent;
    bool restore_done; // its RESTORE_WINDOW was answered, whichever way
    bool on_screen;    // the belief, waiting changes included
    bool sent_on_screen;
    bool key_window; // the belief of which window has the keys
    bool has_bounds;
    struct ws_rect bounds;      // the belief
    struct ws_rect sent_bounds; // what the server was last told, with the commit
    int32_t level;
    int32_t sent_level;
    float alpha;
    float sent_alpha;
    uint32_t flags;
    uint32_t sent_flags;
    uint32_t surface;      // the belief's contents
    uint32_t sent_surface; // what the server was last told
    uint32_t sent_width;   // the size the surface was added with
    uint32_t sent_height;
    bool sent_sets; // any SET went out for it: the restore sends them again
    bool visible;   // the last VISIBILITY, or none: not visible
    bool visible_known;
    bool entered; // the last ENTERED whose EXITED has not come
};

// One surface. `show` counts the reasons the client will still send the memory: waiting
// changes, sent commits the server has not let go, the cursor. `commit_serial` is the
// serial of the last sent COMMIT or SET_CURSOR that shows it, for matching a
// SURFACE_RELEASED (ws_wire.h); 0 when none was sent. `remove_sent` marks a REMOVE_SURFACE
// the server has; it is forgotten when its release comes.
struct client_surface {
    uint32_t number;
    bool used;
    void *memory;
    uint32_t width;
    uint32_t height;
    uint32_t row_bytes;
    uint32_t shows;        // waiting changes and sent, unreleased commits that show it
    uint32_t cursor_shows; // 1 while it is the remembered cursor
    bool added;            // ADD_SURFACE was sent and not refused or removed
    bool add_sent;         // an ADD_SURFACE is on its way, restore included
    bool remove_sent;
    bool remove_waiting; // the REMOVE_SURFACE waits for the next commit
    bool restore_done;   // its restore ADD_SURFACE was answered
    uint32_t commit_serial;
    bool ever_shown; // a COMMIT or SET_CURSOR that shows it was sent, for the release rule
};

// One request whose answer has not been taken. `kind` says what to expect: a REPLY, a
// WINDOW_INFO in place of one, or a REPLY followed by that many entries as notices.
enum client_pending_kind {
    CLIENT_PENDING_REPLY,
    CLIENT_PENDING_WINDOW_INFO, // CREATE_WINDOW, QUERY_WINDOW: the answer may be either
    CLIENT_PENDING_LIST_WINDOWS,
    CLIENT_PENDING_LIST_DISPLAYS,
};

struct client_pending {
    bool used;
    uint32_t serial;
    uint8_t kind;   // enum client_pending_kind
    bool taken;     // a reply already came, waiting to be taken once
    bool whole;     // all entries of a list have come
    uint32_t left;  // entries still owed for a list
    bool got_reply; // a reply message is stored in `reply`
    struct ws_message reply;
};

enum client_restore_step {
    CLIENT_RESTORE_HELLO = 0,
    CLIENT_RESTORE_WINDOWS, // RESTORE_WINDOW and ADD_SURFACE, in batches
    CLIENT_RESTORE_SETS,    // commits of every SET, surfaces with full damage
    CLIENT_RESTORE_ORDERS,  // windows on screen back to front, each ORDER ABOVE 0
    CLIENT_RESTORE_EXTRAS,  // SET_KEY_WINDOW, SET_CURSOR, ACTIVATE
    CLIENT_RESTORE_READY,
};

struct ws_client {
    struct ws_client_host host;

    enum ws_client_state state;
    uint8_t restore_step; // enum client_restore_step
    bool restore_again;   // lost while restoring: go through the steps once more

    // The last WELCOME, presented with every HELLO after the first (ADR-401). Zero before
    // the first one: a first HELLO has former_epoch 0 and an all-zero token.
    uint32_t welcome_epoch;
    ws_client_id welcome_client;
    uint8_t welcome_token[WS_WIRE_TOKEN_SIZE];
    bool had_welcome;

    uint32_t next_serial; // the serial for the next message, rising by 1 and skipping 0

    // Windows, by order of creation. The belief's order is `order`: on-screen windows from
    // back to front, then the others by number.
    struct client_window *windows;
    size_t window_count;
    size_t window_capacity;
    ws_window_id *order;
    size_t order_count;
    size_t order_capacity;
    ws_window_id key_window; // 0 for none
    ws_window_id sent_key_window;

    struct client_surface *surfaces;
    size_t surface_count;
    size_t surface_capacity;

    // The remembered cursor. shape WS_CURSOR_SURFACE with `cursor_surface`, else no
    // surface of ours.
    struct ws_cursor cursor;
    struct ws_cursor sent_cursor;

    // The waiting changes, in the order they were added, with SETs replaced in place.
    struct ws_op *waiting;
    size_t waiting_count;
    size_t waiting_capacity;

    // Commits sent whose PRESENTED has not come, oldest first. A refused commit is taken
    // out; one from the connection before the loss stays until the restore has shown the
    // frame (ws_client.h, ws_client_lost).
    uint32_t *presented;
    size_t presented_count;
    size_t presented_capacity;
    // Commits of the restore itself: their PRESENTED is not given out. Their serials are
    // put here instead of in `presented` while the restore runs.
    bool restoring_commit;

    // Activation between the loss and READY: what to send in step 3.
    bool activate_sent;
    bool activate_last;    // what the last ACTIVATE asked: 1 to become active
    bool activate_decided; // a ws_client_activate happened since the loss
    bool given_activated;  // the last APP_ event given out was APP_ACTIVATED

    // The pointer: the window the last ENTERED named, and the held buttons and keys, so a
    // lost connection can make good what the program waits for.
    ws_window_id entered_window;
    struct ws_event last_event;        // the last event given out, for time and place
    bool held_buttons[8];              // by button number; more buttons are not held
    ws_window_id down_window[8];       // the window each held button's down named
    bool held_keys[256];               // by key code; codes above 255 alias
    uint16_t key_down_code[256];       // the unmasked code of the key now down in this slot
    ws_window_id key_down_window[256]; // the window each held key's down named

    // The events and other messages the program has not read yet, in order. A full queue
    // takes the place of the oldest EVENT with the newest.
    struct ws_message *notices;
    size_t notice_head;
    size_t notice_count;
    size_t notice_capacity;

    struct client_pending *pending;
    size_t pending_count;
    size_t pending_capacity;

    // Bytes of the message being received, decoded when whole.
    uint8_t *receive;
    size_t receive_length;
    size_t receive_filled;

    // One buffer for building messages, one for the ops of the waiting commit. Each holds
    // the largest message the wire allows, so sending never allocates.
    uint8_t *out;
    uint8_t *ops;

    uint32_t cursor_shows_surface; // the surface of the remembered cursor, 0 for none

    // The serial of the HELLO in flight, the next surface number to give, the answers of
    // the client half's own messages, the belief of one window for ws_client_window, and
    // the windows whose DESTROY a refused commit carried.
    uint32_t hello_serial;
    uint32_t next_surface;
    struct client_inflight {
        uint32_t serial;
        uint8_t kind; // enum client_inflight_kind
        uint32_t id;  // window or surface number
        bool used;
    } inflight[CLIENT_INFLIGHT_MAX];
    size_t inflight_count;
    struct ws_window_info info_cache;
    ws_window_id *resync_destroys;
    size_t resync_destroy_count;

    // The last commit that was refused, for the corrective commits that follow it.
    bool resyncing;                  // corrective commits are on their way
    uint32_t resync_destroys_serial; // of the corrective commit that carries the DESTROYs
    uint32_t resync_sets_serial;
    uint32_t resync_orders_serial;

    // The sent order: the places the server was last told, same rules as `order`.
    ws_window_id *sent_order;
    size_t sent_order_count;
    size_t sent_order_capacity;

    // The restore's last commit, whose PRESENTED frees the pre-loss ones, and whether the
    // pre-loss PRESENTED notices may go out.
    uint32_t restore_last_commit_serial;
    bool presented_flush_ok;
};

static bool serial_after(uint32_t a, uint32_t b)
{
    return (int32_t)(a - b) > 0;
}

// A serial never comes back twice; a 0 is no message's serial.
static uint32_t client_next_serial(struct ws_client *client)
{
    uint32_t serial = client->next_serial + 1;
    if (serial == 0)
        serial = 1;
    client->next_serial = serial;
    return serial;
}

void ws_client_destroy(struct ws_client *client)
{
    if (client == NULL)
        return;
    free(client->windows);
    free(client->order);
    free(client->sent_order);
    free(client->surfaces);
    free(client->waiting);
    free(client->presented);
    free(client->notices);
    free(client->pending);
    free(client->receive);
    free(client->out);
    free(client->ops);
    free(client);
}

struct ws_client *ws_client_create(const struct ws_client_host *host)
{
    if (host == NULL || host->send == NULL || host->forget_memory == NULL)
        return NULL;
    struct ws_client *client = malloc(sizeof(*client));
    if (client == NULL)
        return NULL;
    memset(client, 0, sizeof(*client));
    client->host = *host;
    client->out = malloc(WS_WIRE_MAX_MESSAGE);
    if (client->out == NULL) {
        free(client);
        return NULL;
    }
    client->waiting = calloc(WS_WIRE_MAX_OPS, sizeof(*client->waiting));
    if (client->waiting == NULL) {
        free(client->out);
        free(client);
        return NULL;
    }
    client->ops = malloc(WS_WIRE_MAX_MESSAGE);
    if (client->ops == NULL) {
        free(client->waiting);
        free(client->out);
        free(client);
        return NULL;
    }
    return client;
}

enum ws_client_state ws_client_state(const struct ws_client *client)
{
    return client->state;
}

// ---------------------------------------------------------------- table lookups

static struct client_window *window_find(struct ws_client *client, ws_window_id id)
{
    for (size_t i = 0; i < client->window_count; i++) {
        if (client->windows[i].used && client->windows[i].id == id)
            return &client->windows[i];
    }
    return NULL;
}

static struct client_surface *surface_find(struct ws_client *client, uint32_t number)
{
    for (size_t i = 0; i < client->surface_count; i++) {
        if (client->surfaces[i].used && client->surfaces[i].number == number)
            return &client->surfaces[i];
    }
    return NULL;
}

static struct client_surface *surface_by_memory(struct ws_client *client, void *memory)
{
    if (memory == NULL)
        return NULL;
    for (size_t i = 0; i < client->surface_count; i++) {
        if (client->surfaces[i].used && client->surfaces[i].memory == memory)
            return &client->surfaces[i];
    }
    return NULL;
}

// ---------------------------------------------------------------- queues

static enum ws_status notice_push(struct ws_client *client, const struct ws_message *message)
{
    if (client->notice_count == client->notice_capacity) {
        size_t capacity = client->notice_capacity ? client->notice_capacity * 2 : 64;
        struct ws_message *notices = realloc(client->notices, capacity * sizeof(*notices));
        if (notices == NULL)
            return WS_ERR_NO_MEMORY;
        client->notices = notices;
        client->notice_capacity = capacity;
    }
    size_t tail = (client->notice_head + client->notice_count) % client->notice_capacity;
    client->notices[tail] = *message;
    client->notice_count++;
    return WS_OK;
}

// Events are never lost: when the queue is full the oldest EVENT gives its place to the
// newest, as the server joins moves and scrolls for a slow reader.
static void notice_push_event(struct ws_client *client, const struct ws_event *event)
{
    if (client->notice_count == client->notice_capacity && client->notice_capacity > 0) {
        for (size_t i = 0; i < client->notice_capacity; i++) {
            size_t at = (client->notice_head + i) % client->notice_capacity;
            if (client->notices[at].type == WS_MSG_EVENT) {
                for (size_t j = i; j > 0; j--) {
                    size_t now = (client->notice_head + j) % client->notice_capacity;
                    size_t before = (client->notice_head + j - 1) % client->notice_capacity;
                    client->notices[now] = client->notices[before];
                }
                client->notices[client->notice_head] = (struct ws_message){
                    .type = WS_MSG_EVENT,
                    .serial = 0,
                    .u.event = *event,
                };
                return;
            }
        }
    }
    struct ws_message message = {
        .type = WS_MSG_EVENT,
        .serial = 0,
        .u.event = *event,
    };
    enum ws_status status = notice_push(client, &message);
    if (status != WS_OK) {
        // No memory for the notice queue: an EVENT may not be lost, so it takes the place
        // of the oldest entry, whatever it is.
        if (client->notice_count > 0)
            client->notices[client->notice_head] = message;
        else
            client->notice_count = 0;
    }
}

bool ws_client_next_notice(struct ws_client *client, struct ws_message *out)
{
    if (client->notice_count == 0)
        return false;
    *out = client->notices[client->notice_head];
    client->notice_head = (client->notice_head + 1) % client->notice_capacity;
    client->notice_count--;
    return true;
}

static enum ws_status pending_push(struct ws_client *client, uint32_t serial, uint8_t kind,
                                   struct client_pending **out)
{
    for (size_t i = 0; i < client->pending_count; i++) {
        if (client->pending[i].used && client->pending[i].serial == serial)
            return WS_ERR_INVALID;
    }
    size_t slot = client->pending_count;
    for (size_t i = 0; i < client->pending_count; i++) {
        if (!client->pending[i].used) {
            slot = i;
            break;
        }
    }
    if (slot == client->pending_count && client->pending_count == client->pending_capacity) {
        if (client->pending_capacity >= CLIENT_PENDING_MAX)
            return WS_ERR_LIMIT;
        size_t capacity = client->pending_capacity ? client->pending_capacity * 2 : 16;
        struct client_pending *pending = realloc(client->pending, capacity * sizeof(*pending));
        if (pending == NULL)
            return WS_ERR_NO_MEMORY;
        client->pending = pending;
        client->pending_capacity = capacity;
    }
    if (slot == client->pending_count)
        client->pending_count++;
    client->pending[slot] = (struct client_pending){
        .used = true,
        .serial = serial,
        .kind = kind,
    };
    *out = &client->pending[slot];
    return WS_OK;
}

static struct client_pending *pending_find(struct ws_client *client, uint32_t serial)
{
    for (size_t i = 0; i < client->pending_count; i++) {
        if (client->pending[i].used && client->pending[i].serial == serial)
            return &client->pending[i];
    }
    return NULL;
}

static void pending_take(struct ws_client *client, struct client_pending *pending)
{
    (void)client;
    pending->used = false;
    // Keep `pending_count` as a high-water mark; the scan in pending_push reuses slots.
}

bool ws_client_take_reply(struct ws_client *client, uint32_t serial, struct ws_message *out)
{
    struct client_pending *pending = pending_find(client, serial);
    if (pending == NULL || !pending->whole)
        return false;
    if (!pending->got_reply)
        return false;
    *out = pending->reply;
    pending_take(client, pending);
    return true;
}

// ---------------------------------------------------------------- sending

// Sends one message and remembers its serial as waiting, when it has an answer. false is
// the transport saying the server is gone; ws_client_lost follows.
static bool client_send(struct ws_client *client, const struct ws_message *message, void *memory)
{
    size_t length = ws_wire_encode(message, client->out, WS_WIRE_MAX_MESSAGE);
    if (length == 0)
        return false;
    if (!client->host.send(client->host.context, client->out, length, memory)) {
        ws_client_lost(client);
        return false;
    }
    return true;
}

static bool client_send_request(struct ws_client *client, struct ws_message *message, uint8_t kind,
                                uint32_t *serial, void *memory)
{
    message->serial = client_next_serial(client);
    uint32_t want = message->serial;
    if (!client_send(client, message, memory))
        return false;
    struct client_pending *pending = NULL;
    enum ws_status status = pending_push(client, want, kind, &pending);
    if (status != WS_OK) {
        // The answer of a request the client cannot remember is a REPLY notice, so that
        // the caller is not left waiting; only WS_ERR_LIMIT and memory are possible here.
        struct ws_message refused = {
            .type = WS_MSG_REPLY,
            .serial = want,
            .u.reply.status = status == WS_ERR_LIMIT ? WS_ERR_LIMIT : WS_ERR_NO_MEMORY,
            .u.reply.value = 0,
        };
        notice_push(client, &refused);
        return true;
    }
    if (serial != NULL)
        *serial = want;
    return true;
}

static bool op_is_set(uint16_t kind);

static void client_send_commit_ops(struct ws_client *client, const struct ws_op *ops, size_t count,
                                   bool restore)
{
    uint32_t serial = client_next_serial(client);
    for (size_t i = 0; i < count; i++) {
        if (ops[i].kind == WS_OP_SET_SURFACE && ops[i].u.contents.surface != 0) {
            struct client_surface *surface = surface_find(client, ops[i].u.contents.surface);
            if (surface != NULL)
                surface->commit_serial = serial; // what the server was last told
        }
        if (op_is_set(ops[i].kind)) {
            struct client_window *window = window_find(client, ops[i].window);
            if (window != NULL)
                window->sent_sets = true; // the restore sends the SETs again
        }
    }
    struct ws_commit_writer writer;
    ws_commit_begin(&writer, client->ops, WS_WIRE_MAX_MESSAGE, serial);
    for (size_t i = 0; i < count; i++) {
        if (!ws_commit_add(&writer, &ops[i])) {
            // Cannot happen: the ops were checked when they were added, and the buffer
            // holds the largest commit.
            return;
        }
    }
    size_t length = ws_commit_end(&writer);
    if (length == 0)
        return;
    if (restore)
        client->restoring_commit = true;
    if (!client->host.send(client->host.context, client->ops, length, NULL)) {
        ws_client_lost(client);
        return;
    }
    if (restore) {
        client->restoring_commit = false;
        return; // its PRESENTED is not given out
    }
    size_t at = client->presented_count;
    if (at == client->presented_capacity) {
        size_t capacity = client->presented_capacity ? client->presented_capacity * 2 : 16;
        uint32_t *presented = realloc(client->presented, capacity * sizeof(*presented));
        if (presented == NULL) {
            // The PRESENTED of this commit cannot be matched now; say so at once, as for a
            // lost commit, rather than leave the caller waiting.
            struct ws_message given = {
                .type = WS_MSG_PRESENTED,
                .serial = serial,
                .u.presented.time_ns = 0,
            };
            notice_push(client, &given);
            return;
        }
        client->presented = presented;
        client->presented_capacity = capacity;
    }
    client->presented[at] = serial;
    client->presented_count++;
}

// ---------------------------------------------------------------- windows and surfaces

// The belief order: on-screen windows back to front, then the rest by number. `first` puts
// the window at the front of the on-screen part (the most recent ORDER ABOVE 0 or ABOVE
// another client's window), `last` behind all of them, which an ORDER BELOW writes. An
// ORDER beside one of the client's own windows moves it in the list as the scene does.
static void order_remove(struct ws_client *client, ws_window_id id)
{
    for (size_t i = 0; i < client->order_count; i++) {
        if (client->order[i] != id)
            continue;
        memmove(client->order + i, client->order + i + 1,
                (client->order_count - i - 1) * sizeof(*client->order));
        client->order_count--;
        return;
    }
}

static enum ws_status order_insert(struct ws_client *client, size_t at, ws_window_id id)
{
    if (client->order_count == client->order_capacity) {
        size_t capacity = client->order_capacity ? client->order_capacity * 2 : 16;
        ws_window_id *order = realloc(client->order, capacity * sizeof(*order));
        if (order == NULL)
            return WS_ERR_NO_MEMORY;
        client->order = order;
        client->order_capacity = capacity;
    }
    memmove(client->order + at + 1, client->order + at,
            (client->order_count - at) * sizeof(*client->order));
    client->order[at] = id;
    client->order_count++;
    return WS_OK;
}

// The window goes to the front of the on-screen part, or behind it, or out of the list.
static void order_apply(struct ws_client *client, uint32_t place, ws_window_id relative,
                        ws_window_id id)
{
    order_remove(client, id);
    struct client_window *window = window_find(client, id);
    if (place == WS_PLACE_OUT) {
        if (window != NULL)
            window->on_screen = false;
        return;
    }
    bool own = relative != 0 && window_find(client, relative) != NULL;
    size_t at;
    if (relative == 0 || !own) {
        // Beside another client's window or at the very front or back: remembered as in
        // front of (ABOVE) or behind (BELOW) all of the client's own, so the true place
        // may differ after a restart (ws_client.h, ws_client_change).
        at = place == WS_PLACE_ABOVE ? 0 : client->order_count;
    }
    else {
        at = 0;
        for (size_t i = 0; i < client->order_count; i++) {
            if (client->order[i] == relative) {
                at = place == WS_PLACE_ABOVE ? i : i + 1;
                break;
            }
        }
        if (at > client->order_count)
            at = client->order_count;
    }
    if (window != NULL)
        window->on_screen = true;
    // Cannot fail here: the entry was just removed, so the array already has room.
    (void)order_insert(client, at, id);
}

static void window_fill_info(const struct client_window *window, struct ws_window_info *info)
{
    *info = (struct ws_window_info){
        .window = window->id,
        .client = window->restore_failed ? 0 : 1,
        .bounds = window->bounds,
        .level = window->level,
        .alpha = window->alpha,
        .flags = window->flags,
        .on_screen = window->on_screen,
    };
}

// Whether anything still shows the surface: a waiting change, a window's belief or sent
// state, or the cursor (ws_client.h: "shows or was sent to show").
static bool surface_shown_by_any(struct ws_client *client, uint32_t number);
static void surface_let_go(struct ws_client *client, struct client_surface *surface,
                           uint32_t commit_serial);

static bool surface_shown_by_any(struct ws_client *client, uint32_t number)
{
    if (number == 0)
        return false;
    for (size_t i = 0; i < client->waiting_count; i++)
        if (client->waiting[i].kind == WS_OP_SET_SURFACE &&
            client->waiting[i].u.contents.surface == number)
            return true;
    for (size_t i = 0; i < client->window_count; i++) {
        const struct client_window *window = &client->windows[i];
        if (window->used && (window->surface == number || window->sent_surface == number))
            return true;
    }
    return client->cursor_shows_surface == number;
}

// The client half's own SURFACE_RELEASED: the memory right is dropped and the program is
// told, when nothing shows the surface any more and the server was never told to show it.
static void surface_release_if_unshown(struct ws_client *client, struct client_surface *surface,
                                       uint32_t commit_serial)
{
    if (surface == NULL || !surface->used || surface->memory == NULL)
        return;
    if (surface_shown_by_any(client, surface->number))
        return;
    surface_let_go(client, surface, commit_serial);
}

// One reason fewer that the client keeps the surface's memory for. When none is left the
// surface is free: the host may let its right go, and the program is told with a
// SURFACE_RELEASED notice of the client half.
static void surface_let_go(struct ws_client *client, struct client_surface *surface,
                           uint32_t commit_serial)
{
    if (surface->shows > 0)
        surface->shows--;
    if (surface->shows > 0 || surface->cursor_shows > 0 || surface->remove_waiting)
        return;
    void *memory = surface->memory;
    surface->memory = NULL;
    struct ws_message released = {
        .type = WS_MSG_SURFACE_RELEASED,
        .serial = 0,
        .u.released.surface = surface->number,
        .u.released.commit_serial = commit_serial,
    };
    notice_push(client, &released);
    if (memory != NULL)
        client->host.forget_memory(client->host.context, memory);
}

// The surface is no window's contents and not the cursor, and nothing that was sent to
// show it is still out: free at once, from the client half (ws_client.h).

// ---------------------------------------------------------------- belief changes

// Adds the window to the belief if it is not there. It starts as macOS does: off the
// screen, level 0, opaque 1, no contents.
static struct client_window *window_make(struct ws_client *client, ws_window_id id)
{
    struct client_window *window = window_find(client, id);
    if (window != NULL)
        return window;
    if (client->window_count == client->window_capacity) {
        size_t capacity = client->window_capacity ? client->window_capacity * 2 : 16;
        struct client_window *windows = realloc(client->windows, capacity * sizeof(*windows));
        if (windows == NULL)
            return NULL;
        client->windows = windows;
        client->window_capacity = capacity;
    }
    window = &client->windows[client->window_count++];
    memset(window, 0, sizeof(*window));
    window->id = id;
    window->used = true;
    window->alpha = 1.0f;
    window->sent_alpha = 1.0f;
    window->key_window = client->key_window == id;
    return window;
}

static bool op_is_set(uint16_t kind)
{
    return kind == WS_OP_SET_BOUNDS || kind == WS_OP_SET_LEVEL || kind == WS_OP_SET_ALPHA ||
           kind == WS_OP_SET_FLAGS || kind == WS_OP_SET_SURFACE;
}

static bool waiting_has_destroy(struct ws_client *client, ws_window_id id)
{
    for (size_t i = 0; i < client->waiting_count; i++) {
        if (client->waiting[i].kind == WS_OP_DESTROY && client->waiting[i].window == id)
            return true;
    }
    return false;
}

// A change whose window is gone from the belief (destroyed, refused, never known) is not
// added; the caller reports it.
static bool change_window_known(struct ws_client *client, const struct ws_op *op)
{
    if (op->window == 0)
        return false;
    struct client_window *window = window_find(client, op->window);
    return window != NULL && !window->restore_failed && !window->destroyed;
}

// ---------------------------------------------------------------- the waiting commit

// Sends the waiting changes as one commit, and makes the belief and the sent state one.
// `restore` says the PRESENTED of this commit is not given out.
static void waiting_commit_send(struct ws_client *client, bool restore)
{
    if (client->waiting_count == 0)
        return;
    client_send_commit_ops(client, client->waiting, client->waiting_count, restore);
    for (size_t i = 0; i < client->waiting_count; i++) {
        const struct ws_op *op = &client->waiting[i];
        struct client_window *window = window_find(client, op->window);
        if (op->kind == WS_OP_DESTROY) {
            if (window != NULL) {
                window->destroyed = true;
                window->on_screen = false;
                window->surface = 0;
                if (window->sent_surface != 0) {
                    struct client_surface *surface = surface_find(client, window->sent_surface);
                    window->sent_surface = 0;
                    if (surface != NULL && surface->memory != NULL)
                        surface_release_if_unshown(client, surface, client->next_serial);
                }
                if (client->sent_key_window == window->id)
                    client->sent_key_window = 0;
                if (client->entered_window == window->id)
                    client->entered_window = 0;
            }
            order_remove(client, op->window);
            continue;
        }
        if (window == NULL)
            continue;
        switch (op->kind) {
        case WS_OP_SET_BOUNDS:
            window->sent_bounds = op->u.bounds;
            break;
        case WS_OP_SET_LEVEL:
            window->sent_level = op->u.level;
            break;
        case WS_OP_SET_ALPHA:
            window->sent_alpha = op->u.alpha;
            break;
        case WS_OP_SET_FLAGS:
            window->sent_flags = op->u.flags;
            break;
        case WS_OP_SET_SURFACE:
            if (window->sent_surface != op->u.contents.surface) {
                struct client_surface *old = surface_find(client, window->sent_surface);
                window->sent_surface = op->u.contents.surface;
                if (old != NULL && old->memory != NULL)
                    surface_release_if_unshown(client, old, client->next_serial);
            }
            window->sent_width = op->u.contents.width;
            window->sent_height = op->u.contents.height;
            break;
        case WS_OP_ORDER:
            order_apply_sent(client, op->u.order.place, op->u.order.relative, op->window);
            break;
        default:
            break;
        }
    }
    client->waiting_count = 0;
}

// The sent state's order, separate from the belief's: the true places the server was told,
// with orders beside other clients' windows kept as the scene does them. Only orders of
// the client's own windows can be in it.
static void sent_order_remove(struct ws_client *client, ws_window_id id)
{
    for (size_t i = 0; i < client->sent_order_count; i++) {
        if (client->sent_order[i] != id)
            continue;
        memmove(client->sent_order + i, client->sent_order + i + 1,
                (client->sent_order_count - i - 1) * sizeof(*client->sent_order));
        client->sent_order_count--;
        return;
    }
}

static enum ws_status sent_order_insert(struct ws_client *client, size_t at, ws_window_id id)
{
    if (client->sent_order_count == client->sent_order_capacity) {
        size_t capacity = client->sent_order_capacity ? client->sent_order_capacity * 2 : 16;
        ws_window_id *order = realloc(client->sent_order, capacity * sizeof(*order));
        if (order == NULL)
            return WS_ERR_NO_MEMORY;
        client->sent_order = order;
        client->sent_order_capacity = capacity;
    }
    memmove(client->sent_order + at + 1, client->sent_order + at,
            (client->sent_order_count - at) * sizeof(*client->sent_order));
    client->sent_order[at] = id;
    client->sent_order_count++;
    return WS_OK;
}

static void order_apply_sent(struct ws_client *client, uint32_t place, ws_window_id relative,
                             ws_window_id id)
{
    sent_order_remove(client, id);
    struct client_window *window = window_find(client, id);
    if (place == WS_PLACE_OUT) {
        if (window != NULL)
            window->sent_on_screen = false;
        return;
    }
    bool own = relative != 0 && window_find(client, relative) != NULL;
    size_t at;
    if (relative == 0 || !own) {
        // Beside another client's window or at the very front or back: remembered as in
        // front of (ABOVE) or behind (BELOW) all of the client's own, so the true place
        // may differ after a restart (ws_client.h, ws_client_change).
        at = place == WS_PLACE_ABOVE ? 0 : client->sent_order_count;
    }
    else {
        at = 0;
        for (size_t i = 0; i < client->sent_order_count; i++) {
            if (client->sent_order[i] == relative) {
                at = place == WS_PLACE_ABOVE ? i : i + 1;
                break;
            }
        }
        if (at > client->sent_order_count)
            at = client->sent_order_count;
    }
    if (window != NULL)
        window->sent_on_screen = true;
    // Cannot fail here: the entry was just removed, so the array already has room.
    (void)sent_order_insert(client, at, id);
}

// ---------------------------------------------------------------- the client's own messages

static struct client_inflight *inflight_find(struct ws_client *client, uint32_t serial)
{
    for (size_t i = 0; i < CLIENT_INFLIGHT_MAX; i++) {
        if (client->inflight[i].used && client->inflight[i].serial == serial)
            return &client->inflight[i];
    }
    return NULL;
}

static struct client_inflight *inflight_add(struct ws_client *client, uint32_t serial, uint8_t kind,
                                            uint32_t id)
{
    for (size_t i = 0; i < CLIENT_INFLIGHT_MAX; i++) {
        if (client->inflight[i].used)
            continue;
        client->inflight[i] = (struct client_inflight){
            .used = true,
            .serial = serial,
            .kind = kind,
            .id = id,
        };
        client->inflight_count++;
        return &client->inflight[i];
    }
    return NULL; // the restore's own limit is CLIENT_INFLIGHT_MAX; callers check first
}

static void inflight_take(struct ws_client *client, struct client_inflight *slot)
{
    slot->used = false;
    client->inflight_count--;
}

static bool inflight_any(struct ws_client *client, uint8_t kind)
{
    for (size_t i = 0; i < CLIENT_INFLIGHT_MAX; i++) {
        if (client->inflight[i].used && client->inflight[i].kind == kind)
            return true;
    }
    return false;
}

// ---------------------------------------------------------------- the restore

// Step WINDOWS: RESTORE_WINDOW for each window, ADD_SURFACE for each surface, never more
// than CLIENT_INFLIGHT_MAX without an answer.
static void restore_send_windows(struct ws_client *client)
{
    for (size_t i = 0; i < client->window_count && client->inflight_count < CLIENT_INFLIGHT_MAX;
         i++) {
        struct client_window *window = &client->windows[i];
        if (!window->used || window->restore_sent || window->restore_done)
            continue;
        struct ws_message message = {
            .type = WS_MSG_RESTORE_WINDOW,
            .u.window.window = window->id,
        };
        uint32_t serial = 0;
        if (!client_send_request(client, &message, CLIENT_PENDING_REPLY, &serial, NULL))
            return;
        struct client_inflight *slot =
            inflight_add(client, serial, INFLIGHT_RESTORE_WINDOW, (uint32_t)window->id);
        if (slot == NULL)
            return;
        window->restore_sent = true;
    }
    for (size_t i = 0; i < client->surface_count && client->inflight_count < CLIENT_INFLIGHT_MAX;
         i++) {
        struct client_surface *surface = &client->surfaces[i];
        if (!surface->used || surface->add_sent || !surface->memory)
            continue;
        struct ws_message message = {
            .type = WS_MSG_ADD_SURFACE,
            .u.add_surface.surface = surface->number,
            .u.add_surface.width = surface->width,
            .u.add_surface.height = surface->height,
            .u.add_surface.row_bytes = surface->row_bytes,
        };
        uint32_t serial = 0;
        if (!client_send_request(client, &message, CLIENT_PENDING_REPLY, &serial, surface->memory))
            return;
        struct client_inflight *slot =
            inflight_add(client, serial, INFLIGHT_ADD_SURFACE, surface->number);
        if (slot == NULL)
            return;
        surface->add_sent = true;
    }
}

// Step SETS: one commit of every SET of the sent state, surfaces with full damage.
static void restore_send_sets(struct ws_client *client)
{
    struct ws_op ops[5];
    size_t count = 0;
    bool any = false;
    for (size_t i = 0; i < client->window_count; i++) {
        struct client_window *window = &client->windows[i];
        if (!window->used || window->restore_failed || !window->sent_sets)
            continue;
        any = true;
        count = 0;
        ops[count++] = (struct ws_op){
            .kind = WS_OP_SET_BOUNDS,
            .window = window->id,
            .u.bounds = window->sent_bounds,
        };
        ops[count++] = (struct ws_op){
            .kind = WS_OP_SET_LEVEL,
            .window = window->id,
            .u.level = window->sent_level,
        };
        ops[count++] = (struct ws_op){
            .kind = WS_OP_SET_ALPHA,
            .window = window->id,
            .u.alpha = window->sent_alpha,
        };
        ops[count++] = (struct ws_op){
            .kind = WS_OP_SET_FLAGS,
            .window = window->id,
            .u.flags = window->sent_flags,
        };
        uint32_t width = 0, height = 0;
        if (window->sent_surface != 0) {
            struct client_surface *surface = surface_find(client, window->sent_surface);
            if (surface != NULL) {
                width = surface->width;
                height = surface->height;
            }
        }
        ops[count++] = (struct ws_op){
            .kind = WS_OP_SET_SURFACE,
            .window = window->id,
            .u.contents.surface = window->sent_surface,
            .u.contents.width = width,
            .u.contents.height = height,
        };
        client_send_commit_ops(client, ops, count, true);
    }
    (void)any;
}

// Step ORDERS: one commit, the windows on screen back to front, each ORDER ABOVE 0.
static void restore_send_orders(struct ws_client *client)
{
    struct ws_op op;
    // sent_order[0] is the front-most window (order_apply_sent inserts ABOVE 0 at 0), so
    // the replay runs back to front: every ORDER ABOVE 0 lifts its window to the top, and
    // the front-most one must be lifted last to come back where it was.
    for (size_t i = client->sent_order_count; i-- > 0;) {
        ws_window_id id = client->sent_order[i];
        struct client_window *window = window_find(client, id);
        if (window == NULL || window->restore_failed || !window->sent_on_screen)
            continue;
        op = (struct ws_op){
            .kind = WS_OP_ORDER,
            .window = id,
            .u.order.place = WS_PLACE_ABOVE,
            .u.order.relative = 0,
        };
        client_send_commit_ops(client, &op, 1, true);
        client->restore_last_commit_serial = client->next_serial;
    }
    // One commit may hold many orders; here it is one per window, which the wire allows.
}

// Step EXTRAS: SET_KEY_WINDOW, SET_CURSOR, ACTIVATE as they last were.
static void restore_send_extras(struct ws_client *client)
{
    struct ws_message message;
    if (client->sent_key_window != 0) {
        struct client_window *window = window_find(client, client->sent_key_window);
        if (window != NULL && !window->restore_failed) {
            message = (struct ws_message){
                .type = WS_MSG_SET_KEY_WINDOW,
                .u.window.window = client->sent_key_window,
            };
            uint32_t serial = 0;
            if (client_send_request(client, &message, CLIENT_PENDING_REPLY, &serial, NULL))
                (void)inflight_add(client, serial, INFLIGHT_SET_KEY_WINDOW, 0);
        }
        else {
            client->sent_key_window = 0;
        }
    }
    if (client->sent_cursor.shape == WS_CURSOR_SURFACE) {
        struct client_surface *surface = surface_find(client, client->sent_cursor.surface);
        if (surface != NULL && surface->memory != NULL) {
            message = (struct ws_message){
                .type = WS_MSG_SET_CURSOR,
                .u.cursor = client->sent_cursor,
            };
            uint32_t serial = 0;
            if (client_send_request(client, &message, CLIENT_PENDING_REPLY, &serial, NULL))
                (void)inflight_add(client, serial, INFLIGHT_SET_CURSOR, 0);
        }
        else {
            client->sent_cursor = (struct ws_cursor){WS_CURSOR_ARROW, 0, 0, 0, 0};
            client->cursor = client->sent_cursor;
        }
    }
    bool want = client->activate_decided ? client->activate_last : client->given_activated;
    if (client->activate_decided || client->given_activated) {
        if (want) {
            message = (struct ws_message){
                .type = WS_MSG_ACTIVATE,
                .u.activate.active = 1,
            };
            uint32_t serial = 0;
            if (client_send_request(client, &message, CLIENT_PENDING_REPLY, &serial, NULL))
                (void)inflight_add(client, serial, INFLIGHT_ACTIVATE, 0);
        }
        // activate_last false: no ACTIVATE is sent; the deactivation is told at READY.
    }
}

static void restore_ready(struct ws_client *client)
{
    client->restore_step = CLIENT_RESTORE_READY;
    client->state = WS_CLIENT_READY;
    if (client->restore_last_commit_serial == 0)
        client->presented_flush_ok = true;
    struct ws_message changed = {
        .type = WS_MSG_DISPLAYS_CHANGED,
    };
    notice_push(client, &changed);
    if (client->activate_decided && !client->activate_last && client->given_activated) {
        struct ws_event event = {
            .type = WS_EVENT_APP_DEACTIVATED,
            .time_ns = client->last_event.time_ns,
        };
        notice_push_event(client, &event);
        client->given_activated = false;
    }
    client->restore_again = false;
    restore_advance(client);
}

// Walks the restore: sends what the current step still owes, or moves to the next one.
static void restore_advance(struct ws_client *client)
{
    if (client->state != WS_CLIENT_RESTORING)
        return;
    for (;;) {
        switch (client->restore_step) {
        case CLIENT_RESTORE_HELLO:
            client->restore_step = CLIENT_RESTORE_WINDOWS;
            continue;
        case CLIENT_RESTORE_WINDOWS:
            restore_send_windows(client);
            if (client->inflight_count >= CLIENT_INFLIGHT_MAX)
                return;
            {
                bool more = false;
                for (size_t i = 0; i < client->window_count; i++)
                    if (client->windows[i].used && !client->windows[i].restore_sent &&
                        !client->windows[i].restore_done)
                        more = true;
                for (size_t i = 0; i < client->surface_count; i++)
                    if (client->surfaces[i].used && !client->surfaces[i].add_sent &&
                        client->surfaces[i].memory != NULL)
                        more = true;
                if (more || inflight_any(client, INFLIGHT_RESTORE_WINDOW) ||
                    inflight_any(client, INFLIGHT_ADD_SURFACE))
                    return;
            }
            client->restore_step = CLIENT_RESTORE_SETS;
            continue;
        case CLIENT_RESTORE_SETS:
            restore_send_sets(client);
            client->restore_step = CLIENT_RESTORE_ORDERS;
            continue;
        case CLIENT_RESTORE_ORDERS:
            restore_send_orders(client);
            client->restore_step = CLIENT_RESTORE_EXTRAS;
            continue;
        case CLIENT_RESTORE_EXTRAS:
            restore_send_extras(client);
            if (inflight_any(client, INFLIGHT_SET_KEY_WINDOW) ||
                inflight_any(client, INFLIGHT_SET_CURSOR) ||
                inflight_any(client, INFLIGHT_ACTIVATE))
                return;
            client->restore_step = CLIENT_RESTORE_READY;
            continue;
        case CLIENT_RESTORE_READY:
            restore_ready(client);
            return;
        default:
            return;
        }
    }
}

// ---------------------------------------------------------------- lifecycle

enum ws_status ws_client_connected(struct ws_client *client)
{
    if (client == NULL)
        return WS_ERR_INVALID;
    if (client->state == WS_CLIENT_REFUSED)
        return WS_ERR_VERSION;
    if (client->state == WS_CLIENT_GREETING || client->state == WS_CLIENT_RESTORING)
        return WS_ERR_INVALID; // a greeting or restore is already standing
    // First HELLO: former 0 and an all-zero token; later ones present the last WELCOME's.
    struct ws_message hello = {
        .type = WS_MSG_HELLO,
        .u.hello.version_min = WS_WIRE_VERSION,
        .u.hello.version_max = WS_WIRE_VERSION,
        .u.hello.former_epoch = client->had_welcome ? client->welcome_epoch : 0,
        .u.hello.former_client = client->had_welcome ? client->welcome_client : 0,
    };
    memcpy(hello.u.hello.former_token,
           client->had_welcome ? client->welcome_token : (const uint8_t[WS_WIRE_TOKEN_SIZE]){0},
           WS_WIRE_TOKEN_SIZE);
    client->state = WS_CLIENT_GREETING;
    client->hello_serial = client_next_serial(client);
    hello.serial = client->hello_serial;
    if (!client_send(client, &hello, NULL))
        return WS_ERR_OFFLINE;
    return WS_OK;
}

// The up of every button and key still down, and the EXITED of every window entered.
static void synthetic_ups(struct ws_client *client)
{
    for (size_t i = 0; i < client->window_count; i++) {
        struct client_window *window = &client->windows[i];
        if (!window->used || !window->entered)
            continue;
        struct ws_event event = {
            .type = WS_EVENT_MOUSE_EXITED,
            .window = window->id,
            .time_ns = client->last_event.time_ns,
            .x = client->last_event.x,
            .y = client->last_event.y,
            .window_x = client->last_event.window_x,
            .window_y = client->last_event.window_y,
        };
        notice_push_event(client, &event);
        window->entered = false;
    }
    for (size_t i = 0; i < 8; i++) {
        if (!client->held_buttons[i])
            continue;
        struct ws_event event = {
            .type = WS_EVENT_MOUSE_UP,
            .button = (uint16_t)i,
            .modifiers = client->last_event.modifiers,
            .time_ns = client->last_event.time_ns,
            .x = client->last_event.x,
            .y = client->last_event.y,
            .window = client->down_window[i],
            .window_x = client->last_event.window_x,
            .window_y = client->last_event.window_y,
            .click_count = 0,
        };
        notice_push_event(client, &event);
        client->held_buttons[i] = false;
        client->down_window[i] = 0;
    }
    for (size_t i = 0; i < 256; i++) {
        if (!client->held_keys[i])
            continue;
        struct ws_event event = {
            .type = WS_EVENT_KEY_UP,
            .key_code = client->key_down_code[i],
            .modifiers = client->last_event.modifiers,
            .time_ns = client->last_event.time_ns,
            .window = client->key_down_window[i],
        };
        notice_push_event(client, &event);
        client->held_keys[i] = false;
        client->key_down_code[i] = 0;
        client->key_down_window[i] = 0;
    }
}

// Answers of requests without their whole answer: REPLY WS_ERR_OFFLINE.
static void pending_offline(struct ws_client *client)
{
    for (size_t i = 0; i < client->pending_count; i++) {
        struct client_pending *pending = &client->pending[i];
        if (!pending->used || pending->whole)
            continue;
        pending->reply = (struct ws_message){
            .type = WS_MSG_REPLY,
            .serial = pending->serial,
            .u.reply.status = WS_ERR_OFFLINE,
            .u.reply.value = 0,
        };
        pending->got_reply = true;
        pending->whole = true;
        pending->left = 0;
    }
}

// The PRESENTED of commits whose changes never came, from the restore's last commit on.
static void presented_offline(struct ws_client *client)
{
    if (!client->presented_flush_ok)
        return;
    // The pre-loss commits are paid with their own serials when the restore's last commit
    // is PRESENTED, or at READY when the restore has none; until then they wait.
    client->presented_flush_ok = false;
}

void ws_client_lost(struct ws_client *client)
{
    if (client == NULL)
        return;
    if (client->state == WS_CLIENT_OFFLINE)
        return;
    synthetic_ups(client);
    pending_offline(client);
    presented_offline(client);
    // Surfaces that are no window's contents and not the cursor become free.
    for (size_t i = 0; i < client->surface_count; i++) {
        struct client_surface *surface = &client->surfaces[i];
        if (!surface->used || surface->memory == NULL)
            continue;
        surface->add_sent = false;
        bool shown = false;
        for (size_t k = 0; k < client->window_count; k++) {
            struct client_window *window = &client->windows[k];
            if (window->used && !window->restore_failed && window->surface == surface->number)
                shown = true;
        }
        if (!shown && client->cursor_shows_surface != surface->number) {
            struct ws_message released = {
                .type = WS_MSG_SURFACE_RELEASED,
                .u.released.surface = surface->number,
                .u.released.commit_serial = 0,
            };
            notice_push(client, &released);
            client->host.forget_memory(client->host.context, surface->memory);
            surface->used = false;
        }
    }
    client->inflight_count = 0;
    memset(client->inflight, 0, sizeof client->inflight);
    client->restoring_commit = false;
    for (size_t i = 0; i < client->window_count; i++) {
        client->windows[i].restore_sent = false;
        client->windows[i].restore_done = false;
    }
    for (size_t i = 0; i < client->surface_count; i++) {
        client->surfaces[i].add_sent = false;
        client->surfaces[i].restore_done = false;
    }
    client->state = WS_CLIENT_OFFLINE;
    client->restore_step = CLIENT_RESTORE_HELLO;
    if (client->had_welcome)
        client->restore_again = true;
}

// ---------------------------------------------------------------- receive

// A WINDOW_INFO with client 0: the window is gone on the server; it is forgotten.
static void restore_window_refused(struct ws_client *client, ws_window_id id)
{
    struct client_window *window = window_find(client, id);
    if (window == NULL)
        return;
    window->restore_failed = true;
    struct ws_message notice = {
        .type = WS_MSG_WINDOW_INFO,
        .u.info.window = id,
        .u.info.client = 0,
    };
    notice_push(client, &notice);
}

static void restore_surface_refused(struct ws_client *client, uint32_t number)
{
    struct client_surface *surface = surface_find(client, number);
    struct ws_message notice = {
        .type = WS_MSG_REPLY,
        .serial = 0,
        .u.reply.status = WS_ERR_NOT_FOUND,
        .u.reply.value = number,
    };
    notice_push(client, &notice);
    if (surface == NULL)
        return;
    // The surface is taken from its windows, which come back without contents.
    for (size_t i = 0; i < client->window_count; i++) {
        struct client_window *window = &client->windows[i];
        if (window->used && window->surface == number) {
            window->surface = 0;
            window->sent_surface = 0;
        }
    }
    if (client->cursor_shows_surface == number) {
        client->cursor_shows_surface = 0;
        client->cursor = (struct ws_cursor){WS_CURSOR_ARROW, 0, 0, 0, 0};
        client->sent_cursor = client->cursor;
    }
    if (surface->memory != NULL) {
        client->host.forget_memory(client->host.context, surface->memory);
        surface->memory = NULL;
    }
    surface->used = false;
}

static void handle_welcome(struct ws_client *client, const struct ws_message *m)
{
    // No version in common: REFUSED, and the client never greets again (ws_client.h).
    if (m->u.welcome.version < WS_WIRE_VERSION) {
        client->state = WS_CLIENT_REFUSED;
        return;
    }
    client->welcome_epoch = m->u.welcome.epoch;
    client->welcome_client = m->u.welcome.client;
    memcpy(client->welcome_token, m->u.welcome.token, WS_WIRE_TOKEN_SIZE);
    client->had_welcome = true;
    if (client->restore_again || client->had_welcome) {
        client->state = WS_CLIENT_RESTORING;
        client->restore_step = CLIENT_RESTORE_WINDOWS;
        restore_advance(client);
    }
    else {
        client->state = WS_CLIENT_READY;
        struct ws_message changed = {
            .type = WS_MSG_DISPLAYS_CHANGED,
        };
        notice_push(client, &changed);
    }
}

static void handle_reply(struct ws_client *client, const struct ws_message *m)
{
    // The server's answer to the HELLO: no version in common, so never greet again
    // (ws_client.h, WS_CLIENT_REFUSED).
    if (m->serial == 0 && m->u.reply.status == WS_ERR_VERSION) {
        client->state = WS_CLIENT_REFUSED;
        return;
    }
    // The client half's own messages first: their answers are used or reported.
    struct client_inflight *slot = inflight_find(client, m->serial);
    if (slot != NULL) {
        uint8_t kind = slot->kind;
        uint32_t id = slot->id;
        inflight_take(client, slot);
        if (m->u.reply.status == WS_OK) {
            switch (kind) {
            case INFLIGHT_RESTORE_WINDOW: {
                struct client_window *window = window_find(client, (ws_window_id)id);
                if (window != NULL) {
                    window->restore_done = true;
                    window->restore_failed = false;
                }
                // The server's answer names the window's number of this epoch: the belief
                // moves to it (ws_client.h: the numbers change with the epoch).
                if (m->u.reply.value != 0 && m->u.reply.value != (ws_window_id)id) {
                    struct client_window *kept = window_find(client, m->u.reply.value);
                    if (kept != NULL && kept != window) {
                        // The new number is already known: it wins, the old row is dropped.
                        kept->restore_done = window != NULL ? window->restore_done : true;
                        kept->restore_failed = false;
                    }
                    else if (window != NULL) {
                        window->id = m->u.reply.value;
                    }
                }
                break;
            }
            case INFLIGHT_ADD_SURFACE: {
                struct client_surface *surface = surface_find(client, id);
                if (surface != NULL)
                    surface->restore_done = true;
                break;
            }
            case INFLIGHT_REMOVE_SURFACE: {
                struct client_surface *surface = surface_find(client, id);
                if (surface != NULL && surface->memory != NULL) {
                    client->host.forget_memory(client->host.context, surface->memory);
                    surface->memory = NULL;
                }
                break;
            }
            case INFLIGHT_SET_KEY_WINDOW:
                if (id == 0)
                    client->sent_key_window = 0;
                break;
            case INFLIGHT_SET_CURSOR:
                break;
            case INFLIGHT_ACTIVATE:
                break;
            case INFLIGHT_COMMIT:
                // The refusal of a corrective commit: it is sent again only with the next
                // ws_client_commit.
                client->resyncing = false;
                break;
            default:
                break;
            }
            restore_advance(client);
            return;
        }
        // A refusal: reported as a REPLY notice, and the restore steps on.
        switch (kind) {
        case INFLIGHT_RESTORE_WINDOW:
            restore_window_refused(client, (ws_window_id)id);
            break;
        case INFLIGHT_ADD_SURFACE:
            restore_surface_refused(client, id);
            break;
        case INFLIGHT_REMOVE_SURFACE:
        case INFLIGHT_SET_KEY_WINDOW:
        case INFLIGHT_SET_CURSOR:
        case INFLIGHT_ACTIVATE:
            if (kind == INFLIGHT_SET_KEY_WINDOW)
                client->sent_key_window = 0;
            if (kind == INFLIGHT_SET_CURSOR) {
                client->sent_cursor = (struct ws_cursor){WS_CURSOR_ARROW, 0, 0, 0, 0};
                client->cursor = client->sent_cursor;
            }
            break;
        case INFLIGHT_COMMIT:
            client->resyncing = false;
            break;
        default:
            break;
        }
        struct ws_message notice = *m;
        notice_push(client, &notice);
        restore_advance(client);
        return;
    }
    // The caller's requests: the answer is stored for ws_client_take_reply.
    struct client_pending *pending = pending_find(client, m->serial);
    if (pending == NULL)
        return; // an answer to something forgotten, or of a lost connection: dropped
    if (pending->whole)
        return;
    pending->reply = *m;
    pending->got_reply = true;
    if (pending->kind != CLIENT_PENDING_LIST_WINDOWS) {
        pending->whole = true; // one answer, no entries to wait for
        if (pending->kind == CLIENT_PENDING_REPLY && m->u.reply.value != 0) {
            // CREATE_WINDOW: the window joins the belief at once.
            struct client_window *made = window_make(client, m->u.reply.value);
            if (made == NULL) {
                // No memory for the belief: the answer stands, the window is unknown until
                // the caller asks; report the lack as a refused create.
                pending->reply.u.reply.status = WS_ERR_NO_MEMORY;
            }
        }
    }
    else if (m->u.reply.status != WS_OK) {
        pending->whole = true; // a refused list has no entries coming
    }
    // LIST_WINDOWS stays open until all WINDOW_INFO entries have come (below).
}

static void handle_window_info(struct ws_client *client, const struct ws_message *m)
{
    struct client_pending *pending = pending_find(client, m->serial);
    if (pending != NULL && pending->kind == CLIENT_PENDING_LIST_WINDOWS && !pending->whole) {
        struct ws_message copy = *m;
        notice_push(client, &copy);
        if (pending->left > 0)
            pending->left--;
        if (pending->left == 0) {
            pending->whole = true;
            pending->got_reply = false; // the REPLY of a list is not given, its entries are
        }
        return;
    }
    // A WINDOW_INFO for a restored window that was refused would have client 0 (above);
    // an entry of a QUERY is stored for take_reply and also given as a notice.
    if (pending != NULL && pending->kind == CLIENT_PENDING_WINDOW_INFO && !pending->whole) {
        pending->reply = *m;
        pending->got_reply = true;
        pending->whole = true;
        struct ws_message copy = *m;
        notice_push(client, &copy);
        return;
    }
}

static void handle_event(struct ws_client *client, const struct ws_event *event)
{
    client->last_event = *event;
    switch (event->type) {
    case WS_EVENT_MOUSE_DOWN:
        if (event->button < 8) {
            client->held_buttons[event->button] = true;
            client->down_window[event->button] = event->window;
        }
        break;
    case WS_EVENT_MOUSE_UP:
        if (event->button < 8) {
            client->held_buttons[event->button] = false;
            client->down_window[event->button] = 0;
        }
        break;
    case WS_EVENT_KEY_DOWN:
        client->held_keys[event->key_code & 0xff] = true;
        client->key_down_code[event->key_code & 0xff] = event->key_code;
        client->key_down_window[event->key_code & 0xff] = event->window;
        break;
    case WS_EVENT_KEY_UP:
        client->held_keys[event->key_code & 0xff] = false;
        client->key_down_code[event->key_code & 0xff] = 0;
        client->key_down_window[event->key_code & 0xff] = 0;
        break;
    case WS_EVENT_MOUSE_ENTERED:
        if (event->window != 0) {
            struct client_window *window = window_find(client, event->window);
            if (window != NULL)
                window->entered = true;
        }
        break;
    case WS_EVENT_MOUSE_EXITED:
        if (event->window != 0) {
            struct client_window *window = window_find(client, event->window);
            if (window != NULL)
                window->entered = false;
        }
        break;
    case WS_EVENT_APP_ACTIVATED:
        client->given_activated = true;
        break;
    case WS_EVENT_APP_DEACTIVATED:
        client->given_activated = false;
        break;
    default:
        break;
    }
    notice_push_event(client, event);
}

static void handle_visibility(struct ws_client *client, const struct ws_message *m)
{
    struct client_window *window = window_find(client, m->u.visibility.window);
    if (window == NULL)
        return; // crossed with its removal: dropped
    window->visible = m->u.visibility.visible != 0;
    window->visible_known = true;
    struct ws_message notice = *m;
    notice_push(client, &notice);
}

static void handle_released(struct ws_client *client, const struct ws_message *m)
{
    struct client_surface *surface = surface_find(client, m->u.released.surface);
    if (surface == NULL)
        return; // crossed with its removal: dropped
    if (client->cursor_shows_surface == surface->number)
        return;
    // A SURFACE_RELEASED counts only when no COMMIT or SET_CURSOR that shows the surface
    // was sent after its commit_serial; otherwise it is dropped, the surface is in use again.
    if (m->u.released.commit_serial != 0 && surface->commit_serial != 0 &&
        serial_after(surface->commit_serial, m->u.released.commit_serial))
        return;
    // A waiting (not yet sent) SET_SURFACE names it: a later commit shows it again.
    for (size_t i = 0; i < client->waiting_count; i++)
        if (client->waiting[i].kind == WS_OP_SET_SURFACE &&
            client->waiting[i].u.contents.surface == surface->number)
            return;
    // The server has let the memory go: the caller frees it, and the program is told with
    // the one notice (surface_let_go's own release does not come for a sent surface).
    if (surface->memory != NULL) {
        client->host.forget_memory(client->host.context, surface->memory);
        surface->memory = NULL;
    }
    surface->add_sent = false;
    struct ws_message notice = *m;
    notice_push(client, &notice);
}

static void handle_presented(struct ws_client *client, const struct ws_message *m)
{
    // The restore's own commits are not given out.
    if (client->state == WS_CLIENT_RESTORING) {
        if (m->u.presented.commit_serial == client->restore_last_commit_serial)
            client->presented_flush_ok = true;
        return;
    }
    struct ws_message notice = *m;
    notice_push(client, &notice);
    if (client->presented_flush_ok == false && client->restore_last_commit_serial == 0) {
        // The pre-loss commits are paid with their own serials once a real PRESENTED came.
        for (size_t i = 0; i < client->presented_count; i++) {
            struct ws_message paid = {
                .type = WS_MSG_PRESENTED,
                .u.presented.commit_serial = client->presented[i],
                .u.presented.time_ns = m->u.presented.time_ns,
            };
            notice_push(client, &paid);
        }
        client->presented_count = 0;
        client->presented_flush_ok = true;
    }
}

static void handle_displays_changed(struct ws_client *client)
{
    struct ws_message notice = {
        .type = WS_MSG_DISPLAYS_CHANGED,
    };
    notice_push(client, &notice);
}

enum ws_status ws_client_receive(struct ws_client *client, const void *bytes, size_t length)
{
    if (client == NULL || bytes == NULL)
        return WS_ERR_INVALID;
    if (client->state == WS_CLIENT_OFFLINE || client->state == WS_CLIENT_REFUSED)
        return WS_ERR_INVALID;
    struct ws_message m;
    enum ws_status status = ws_wire_decode(bytes, length, &m);
    if (status != WS_OK)
        return status;
    if (m.type < WS_MSG_WELCOME)
        return WS_ERR_INVALID; // a client's message from the server
    switch (m.type) {
    case WS_MSG_WELCOME:
        if (client->state != WS_CLIENT_GREETING)
            return WS_ERR_INVALID;
        handle_welcome(client, &m);
        return WS_OK;
    case WS_MSG_REPLY:
        handle_reply(client, &m);
        return WS_OK;
    case WS_MSG_WINDOW_INFO:
        handle_window_info(client, &m);
        return WS_OK;
    case WS_MSG_EVENT:
        handle_event(client, &m.u.event);
        return WS_OK;
    case WS_MSG_VISIBILITY:
        handle_visibility(client, &m);
        return WS_OK;
    case WS_MSG_SURFACE_RELEASED:
        handle_released(client, &m);
        return WS_OK;
    case WS_MSG_PRESENTED:
        handle_presented(client, &m);
        return WS_OK;
    case WS_MSG_DISPLAY_INFO:
    case WS_MSG_DISPLAYS_CHANGED:
        if (m.type == WS_MSG_DISPLAYS_CHANGED)
            handle_displays_changed(client);
        else {
            struct ws_message notice = m;
            notice_push(client, &notice);
        }
        return WS_OK;
    default:
        return WS_ERR_INVALID;
    }
}

// ---------------------------------------------------------------- requests and changes

enum ws_status ws_client_request(struct ws_client *client, uint16_t type, ws_window_id window,
                                 uint32_t *serial)
{
    if (client == NULL)
        return WS_ERR_INVALID;
    if (client->state != WS_CLIENT_READY)
        return WS_ERR_OFFLINE;
    uint8_t kind;
    struct ws_message message;
    memset(&message, 0, sizeof message);
    message.type = type;
    switch (type) {
    case WS_MSG_CREATE_WINDOW:
        kind = CLIENT_PENDING_REPLY;
        break;
    case WS_MSG_QUERY_WINDOW:
        kind = CLIENT_PENDING_WINDOW_INFO;
        message.u.window.window = window;
        break;
    case WS_MSG_LIST_WINDOWS:
        kind = CLIENT_PENDING_LIST_WINDOWS;
        message.u.list.all = window != 0 ? 1u : 0u; // window doubles as `all`
        break;
    case WS_MSG_LIST_DISPLAYS:
        kind = CLIENT_PENDING_LIST_DISPLAYS;
        break;
    default:
        return WS_ERR_INVALID;
    }
    return client_send_request(client, &message, kind, serial, NULL) ? WS_OK : WS_ERR_OFFLINE;
}

enum ws_status ws_client_set_key_window(struct ws_client *client, ws_window_id window)
{
    if (client == NULL)
        return WS_ERR_INVALID;
    if (window != 0 && window_find(client, window) == NULL)
        return WS_ERR_NOT_FOUND; // the window must be the client's own, or 0 (ws_client.h)
    client->sent_key_window = window;
    if (client->state != WS_CLIENT_READY)
        return WS_OK; // remembered; the restore sends it
    struct ws_message message = {
        .type = WS_MSG_SET_KEY_WINDOW,
        .u.window.window = window,
    };
    uint32_t serial = 0;
    if (!client_send_request(client, &message, CLIENT_PENDING_REPLY, &serial, NULL))
        return WS_ERR_OFFLINE;
    if (inflight_add(client, serial, INFLIGHT_SET_KEY_WINDOW, window == 0) == NULL)
        return WS_OK;
    return WS_OK;
}

enum ws_status ws_client_activate(struct ws_client *client, bool active)
{
    if (client == NULL)
        return WS_ERR_INVALID;
    client->activate_last = active;
    client->activate_decided = true;
    if (client->state != WS_CLIENT_READY)
        return WS_OK;
    struct ws_message message = {
        .type = WS_MSG_ACTIVATE,
        .u.activate.active = active ? 1u : 0u,
    };
    uint32_t serial = 0;
    if (!client_send_request(client, &message, CLIENT_PENDING_REPLY, &serial, NULL))
        return WS_ERR_OFFLINE;
    (void)inflight_add(client, serial, INFLIGHT_ACTIVATE, 0);
    if (!active && client->given_activated) {
        struct ws_event event = {
            .type = WS_EVENT_APP_DEACTIVATED,
            .time_ns = client->last_event.time_ns,
        };
        notice_push_event(client, &event);
        client->given_activated = false;
    }
    return WS_OK;
}

// The waiting commit: one entry per kind per window, in the order they were added.
static struct ws_op *waiting_slot(struct ws_client *client, const struct ws_op *op)
{
    if (!op_is_set(op->kind))
        return NULL;
    for (size_t i = 0; i < client->waiting_count; i++) {
        struct ws_op *have = &client->waiting[i];
        if (have->kind == op->kind && have->window == op->window)
            return have;
    }
    return NULL;
}

static enum ws_status waiting_add(struct ws_client *client, const struct ws_op *op)
{
    if (client->waiting_count >= WS_WIRE_MAX_OPS)
        return WS_ERR_LIMIT;
    client->waiting[client->waiting_count++] = *op;
    return WS_OK;
}

// The bounding box of two damage rectangles; an empty one does not shrink the other.
static struct ws_rect rect_join(struct ws_rect a, struct ws_rect b)
{
    if (a.width == 0 || a.height == 0)
        return b;
    if (b.width == 0 || b.height == 0)
        return a;
    int32_t left = a.x < b.x ? a.x : b.x;
    int32_t top = a.y < b.y ? a.y : b.y;
    int32_t right = a.x + a.width > b.x + b.width ? a.x + a.width : b.x + b.width;
    int32_t bottom = a.y + a.height > b.y + b.height ? a.y + a.height : b.y + b.height;
    return (struct ws_rect){.x = left, .y = top, .width = right - left, .height = bottom - top};
}

enum ws_status ws_client_change(struct ws_client *client, const struct ws_op *op)
{
    if (client == NULL || op == NULL)
        return WS_ERR_INVALID;
    // Every change names one of the client's own windows (ws_client.h); the scene refuses
    // one it does not know.
    if (op->window == 0 || !change_window_known(client, op))
        return WS_ERR_NOT_FOUND;
    struct client_window *window = window_find(client, op->window);
    switch (op->kind) {
    case WS_OP_SET_BOUNDS:
        if (!ws_rect_valid(op->u.bounds))
            return WS_ERR_INVALID;
        break;
    case WS_OP_SET_LEVEL:
    case WS_OP_SET_FLAGS:
        break;
    case WS_OP_SET_ALPHA:
        if (!(op->u.alpha >= 0.0f && op->u.alpha <= 1.0f)) // not a number or out of range
            return WS_ERR_INVALID;
        break;
    case WS_OP_SET_SURFACE: {
        // The checks of ws_scene_apply that need no other client's windows: surface 0 takes
        // the contents away, and a surface must be the client's own at the given size.
        if (op->u.contents.surface == 0) {
            if (op->u.contents.width != 0 || op->u.contents.height != 0 ||
                op->u.contents.damage.x != 0 || op->u.contents.damage.y != 0 ||
                op->u.contents.damage.width != 0 || op->u.contents.damage.height != 0)
                return WS_ERR_INVALID;
            break;
        }
        struct client_surface *surface = surface_find(client, op->u.contents.surface);
        if (surface == NULL || surface->memory == NULL)
            return WS_ERR_NOT_FOUND;
        if (op->u.contents.width == 0 || op->u.contents.height == 0)
            return WS_ERR_INVALID;
        if (surface->width != op->u.contents.width || surface->height != op->u.contents.height)
            return WS_ERR_INVALID;
        const struct ws_rect *damage = &op->u.contents.damage;
        if (damage->width < 0 || damage->height < 0)
            return WS_ERR_INVALID;
        if (damage->width != 0 && damage->height != 0 &&
            (damage->x < 0 || damage->y < 0 ||
             (int64_t)damage->x + damage->width > (int64_t)surface->width ||
             (int64_t)damage->y + damage->height > (int64_t)surface->height))
            return WS_ERR_INVALID;
        break;
    }
    case WS_OP_ORDER:
        if (op->u.order.place == WS_PLACE_OUT && op->u.order.relative != 0)
            return WS_ERR_INVALID;
        if (op->u.order.place > WS_PLACE_BELOW)
            return WS_ERR_INVALID;
        if (op->u.order.place != WS_PLACE_OUT && op->u.order.relative == op->window)
            return WS_ERR_INVALID;
        break; // beside another client's window: remembered as front or back
    case WS_OP_DESTROY:
        if (waiting_has_destroy(client, op->window))
            return WS_OK; // one destroy is already on its way
        break;
    default:
        return WS_ERR_INVALID;
    }
    struct ws_op *slot = waiting_slot(client, op);
    if (op->kind == WS_OP_SET_SURFACE && slot != NULL) {
        if (slot->u.contents.surface == op->u.contents.surface) {
            // The same surface again: only the damage joins.
            slot->u.contents.damage = rect_join(slot->u.contents.damage, op->u.contents.damage);
            return WS_OK;
        }
        struct client_surface *old = surface_find(client, slot->u.contents.surface);
        *slot = *op;
        // The old surface leaves the waiting commit unsent: it may be free at once
        // (ws_client.h).
        if (old != NULL)
            surface_release_if_unshown(client, old, old->commit_serial);
    }
    else if (slot != NULL) {
        *slot = *op;
    }
    else {
        enum ws_status status = waiting_add(client, op);
        if (status != WS_OK)
            return status;
    }
    if (op->kind == WS_OP_DESTROY) {
        // DESTROY removes the window's waiting SETs and is kept. At most one SET_SURFACE
        // waits for the window; if it leaves the commit unsent its surface may be free at
        // once (ws_client.h).
        uint32_t dropped_surface = 0;
        for (size_t i = 0; i < client->waiting_count; i++)
            if (client->waiting[i].window == op->window &&
                client->waiting[i].kind == WS_OP_SET_SURFACE)
                dropped_surface = client->waiting[i].u.contents.surface;
        size_t out = 0;
        for (size_t i = 0; i < client->waiting_count; i++) {
            if (client->waiting[i].window == op->window && client->waiting[i].kind != WS_OP_DESTROY)
                continue;
            client->waiting[out++] = client->waiting[i];
        }
        client->waiting_count = out;
        if (dropped_surface != 0) {
            struct client_surface *dropped = surface_find(client, dropped_surface);
            if (dropped != NULL)
                surface_release_if_unshown(client, dropped, dropped->commit_serial);
        }
        if (window != NULL)
            window->destroyed = true;
    }
    // The belief takes the change at once, waiting commit or not (ws_client.h). The ORDER is
    // kept by order_apply, the DESTROY by the destroyed flag.
    if (window != NULL && op->kind != WS_OP_ORDER && op->kind != WS_OP_DESTROY) {
        switch (op->kind) {
        case WS_OP_SET_BOUNDS:
            window->bounds = op->u.bounds;
            window->has_bounds = true;
            break;
        case WS_OP_SET_LEVEL:
            window->level = op->u.level;
            break;
        case WS_OP_SET_ALPHA:
            window->alpha = op->u.alpha;
            break;
        case WS_OP_SET_FLAGS:
            window->flags = op->u.flags;
            break;
        case WS_OP_SET_SURFACE:
            window->surface = op->u.contents.surface;
            break;
        default:
            break;
        }
    }
    if (op->kind == WS_OP_ORDER)
        order_apply(client, op->u.order.place, op->u.order.relative, op->window);
    return WS_OK;
}

enum ws_status ws_client_commit(struct ws_client *client, uint32_t *serial)
{
    if (client == NULL)
        return WS_ERR_INVALID;
    if (serial != NULL)
        *serial = 0;
    if (client->state != WS_CLIENT_READY)
        return WS_ERR_OFFLINE;
    // Corrective commits go first, without the changes still waiting.
    if (client->resyncing)
        return WS_OK;
    if (client->waiting_count == 0)
        return WS_OK;
    waiting_commit_send(client, false);
    if (serial != NULL)
        *serial = client->next_serial;
    return WS_OK;
}

const struct ws_window_info *ws_client_window(const struct ws_client *client, ws_window_id window)
{
    if (client == NULL || window == 0)
        return NULL;
    for (size_t i = 0; i < client->window_count; i++) {
        const struct client_window *w = &client->windows[i];
        if (!w->used || w->id != window)
            continue;
        if (w->destroyed)
            return NULL; // its DESTROY is on the wire: gone from the belief
        struct ws_window_info *info = (struct ws_window_info *)&client->info_cache;
        window_fill_info(w, info);
        info->client = w->restore_failed ? 0 : client->welcome_client;
        return info;
    }
    return NULL;
}

// ---------------------------------------------------------------- surfaces and cursor

enum ws_status ws_client_add_surface(struct ws_client *client, void *memory, uint32_t width,
                                     uint32_t height, uint32_t row_bytes, uint32_t *surface)
{
    if (client == NULL || memory == NULL || width == 0 || height == 0 || row_bytes < width * 4 ||
        row_bytes % 4 != 0 || row_bytes > WS_ROW_BYTES_MAX || width > WS_SURFACE_SIDE_MAX ||
        height > WS_SURFACE_SIDE_MAX)
        return WS_ERR_INVALID;
    if (surface == NULL)
        return WS_ERR_INVALID;
    if (surface_by_memory(client, memory) != NULL)
        return WS_ERR_INVALID;
    uint32_t number = client->next_surface + 1;
    client->next_surface = number;
    struct client_surface *slot = NULL;
    for (size_t i = 0; i < client->surface_count; i++) {
        if (!client->surfaces[i].used) {
            slot = &client->surfaces[i];
            break;
        }
    }
    if (slot == NULL) {
        if (client->surface_count >= client->surface_capacity) {
            size_t capacity = client->surface_capacity ? client->surface_capacity * 2 : 8;
            struct client_surface *grown = realloc(client->surfaces, capacity * sizeof(*grown));
            if (grown == NULL)
                return WS_ERR_NO_MEMORY;
            client->surfaces = grown;
            client->surface_capacity = capacity;
        }
        slot = &client->surfaces[client->surface_count++];
    }
    memset(slot, 0, sizeof *slot);
    slot->used = true;
    slot->number = number;
    slot->memory = memory;
    slot->width = width;
    slot->height = height;
    slot->row_bytes = row_bytes;
    *surface = number;
    // It is added on the server at once when READY, with its right to the memory.
    if (client->state == WS_CLIENT_READY) {
        struct ws_message message = {
            .type = WS_MSG_ADD_SURFACE,
            .u.add_surface.surface = number,
            .u.add_surface.width = width,
            .u.add_surface.height = height,
            .u.add_surface.row_bytes = row_bytes,
        };
        uint32_t serial = 0;
        if (!client_send_request(client, &message, CLIENT_PENDING_REPLY, &serial, slot->memory)) {
            slot->used = false;
            return WS_ERR_OFFLINE;
        }
        if (inflight_add(client, serial, INFLIGHT_ADD_SURFACE, number) == NULL) {
            slot->used = false;
            return WS_ERR_LIMIT;
        }
    }
    return WS_OK;
}

enum ws_status ws_client_remove_surface(struct ws_client *client, uint32_t surface)
{
    if (client == NULL)
        return WS_ERR_INVALID;
    struct client_surface *row = surface_find(client, surface);
    if (row == NULL || !row->used)
        return WS_ERR_NOT_FOUND;
    for (size_t i = 0; i < client->waiting_count; i++) {
        const struct ws_op *op = &client->waiting[i];
        if (op->kind == WS_OP_SET_SURFACE && op->u.contents.surface == surface)
            return WS_ERR_INVALID;
    }
    for (size_t i = 0; i < client->window_count; i++) {
        struct client_window *window = &client->windows[i];
        if (window->used && window->surface == surface)
            return WS_ERR_INVALID;
    }
    if (client->cursor_shows_surface == surface)
        return WS_ERR_INVALID;
    if (client->state != WS_CLIENT_READY) {
        // The restore will not send it; it is forgotten here.
        if (row->memory != NULL) {
            client->host.forget_memory(client->host.context, row->memory);
            row->memory = NULL;
        }
        row->used = false;
        return WS_OK;
    }
    struct ws_message message = {
        .type = WS_MSG_REMOVE_SURFACE,
        .u.surface.surface = surface,
    };
    uint32_t serial = 0;
    if (!client_send_request(client, &message, CLIENT_PENDING_REPLY, &serial, NULL))
        return WS_ERR_OFFLINE;
    (void)inflight_add(client, serial, INFLIGHT_REMOVE_SURFACE, surface);
    return WS_OK;
}

bool ws_client_surface_free(const struct ws_client *client, uint32_t surface)
{
    if (client == NULL)
        return false;
    struct client_surface *row = surface_find((struct ws_client *)client, surface);
    if (row == NULL || !row->used)
        return false; // never had it, or the server released it: the memory is gone anyway
    if (row->memory == NULL)
        return true;
    for (size_t i = 0; i < client->waiting_count; i++) {
        const struct ws_op *op = &client->waiting[i];
        if (op->kind == WS_OP_SET_SURFACE && op->u.contents.surface == surface)
            return false;
    }
    for (size_t i = 0; i < client->window_count; i++) {
        const struct client_window *window = &client->windows[i];
        if (window->used && !window->restore_failed &&
            (window->surface == surface || window->sent_surface == surface))
            return false;
    }
    if (client->cursor_shows_surface == surface)
        return false;
    return true;
}

enum ws_status ws_client_set_cursor(struct ws_client *client, const struct ws_cursor *cursor)
{
    if (client == NULL || cursor == NULL)
        return WS_ERR_INVALID;
    if (cursor->shape == WS_CURSOR_SURFACE) {
        struct client_surface *row = surface_find(client, cursor->surface);
        if (row == NULL || row->memory == NULL)
            return WS_ERR_NOT_FOUND;
        if (cursor->scale < 1 || cursor->scale > 4 || row->width % cursor->scale != 0 ||
            row->height % cursor->scale != 0 ||
            cursor->hot_x >= (int32_t)(row->width / cursor->scale) ||
            cursor->hot_y >= (int32_t)(row->height / cursor->scale))
            return WS_ERR_INVALID;
    }
    client->sent_cursor = *cursor;
    client->cursor = *cursor;
    if (cursor->shape == WS_CURSOR_SURFACE)
        client->cursor_shows_surface = cursor->surface;
    else
        client->cursor_shows_surface = 0;
    if (client->state != WS_CLIENT_READY)
        return WS_OK;
    struct ws_message message = {
        .type = WS_MSG_SET_CURSOR,
        .u.cursor = *cursor,
    };
    uint32_t serial = 0;
    if (!client_send_request(client, &message, CLIENT_PENDING_REPLY, &serial, NULL))
        return WS_ERR_OFFLINE;
    (void)inflight_add(client, serial, INFLIGHT_SET_CURSOR, 0);
    return WS_OK;
}
