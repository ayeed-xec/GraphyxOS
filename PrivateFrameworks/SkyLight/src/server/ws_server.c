// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

#include "ws_server.h"

#include <stdlib.h>
#include <string.h>

#include "../shared/ws_wire.h"
#include "ws_pacer.h"
#include "ws_scene.h"
#include "ws_shadow.h"

// The window server without its machine (ADR-400). One thread uses a server; every time
// comes from the caller, so no call blocks or reads a clock. The pieces are the scene (the
// windows and their order), the router (events for the right client), one pacer per display
// and, per client, two queues of bytes drained through the host's `send`.
//
// The outbox holds answers and notices in the order they were made; the event queue holds
// the router's events. ws_server_writable drains the outbox first, then moves the router's
// events across and drains those, so that an answer always goes out before the events its
// request caused, and an event that `send` refused goes first of the events. A request's
// answer is reserved (a ring slot and the bytes) before the request has any effect, so a
// change is never made without its REPLY.
//
// What a hostile client can make the server hold is bounded by constants here, not by what
// it sends: WS_OUTBOX_MAX queued answers and notices, WS_PRESENTED_MAX unpaid commits, the
// scene's and router's own limits, and the router's queue limit for events. A request that
// would go past one is refused before anything changes. Two refusals this adds to the
// written contract, both of requests that have no side effects:
//   - a LIST whose answer needs more than WS_OUTBOX_MAX - 1 messages is WS_ERR_NO_MEMORY
//     (the outbox is the bound);
//   - a COMMIT whose PRESENTED would make the client hold WS_PRESENTED_MAX unpaid ones is
//     WS_ERR_LIMIT (an honest client is paid as the main display refreshes).
// RESTORE_WINDOW is WS_ERR_NOT_OWNER unless the HELLO's claim stood (ADR-401, ADR-404): the
// scene would give a number this connection never owned, which is the hole the token check
// closes. A claim on this epoch stands when that client is still here with the same pid and
// its WELCOME token (the takeover, the old connection going first), or when it is gone and
// the token callback still draws exactly the presented bytes for the pair; a claim on an
// older epoch stands on the token alone. Anything else is a new connection.

#define WS_CLIENTS_MAX 4096u
#define WS_OUTBOX_MAX 1024u            // queued answers and notices of one client
#define WS_TICKET_BYTES 256u           // room for any one encoded answer or notice
#define WS_EVENT_BYTES 128u            // room for one encoded event, inside its queue slot
#define WS_PRESENTED_MAX 1024u         // unpaid commits of one client
#define WS_PID_ROWS_MAX WS_CLIENTS_MAX // ADR-403: one row per program seen this epoch
#define WS_DAMAGE_KEEP 1024u           // past this the owed damage is replaced by its bounds
#define WS_WINDOW_NUMBER_MAX 0xffffffu // as in ws_scene.c: numbers of one epoch

// The composite is built and drawn in one call; the pieces are forward-declared here.
struct ws_display_state;
static void disconnect_client(struct ws_server *s, ws_client_id id, uint64_t now);
static enum ws_status compose_one(struct ws_server *s, struct ws_display_state *d, uint64_t target,
                                  uint64_t now);
static void presented_flush(struct ws_server *s, uint64_t shown);

static bool rects_same(struct ws_rect a, struct ws_rect b)
{
    return a.x == b.x && a.y == b.y && a.width == b.width && a.height == b.height;
}

// One queued message. Answers and notices keep their bytes on the heap; events use `inl`,
// so that moving them from the router can only fail for lack of a slot, never of a small
// allocation, and no event is lost between the two queues.
struct ws_outbox {
    uint8_t *bytes; // NULL: the message is in `inl`
    uint8_t inl[WS_EVENT_BYTES];
    size_t length;
    uint32_t serial;
    uint16_t type;
    uint8_t kind; // enum out_kind
    uint32_t key;
    bool ends_request; // popping this entry completes one open request
    bool list_end;     // popping this entry frees the client for a new LIST
};

enum out_kind {
    OUT_ANSWER = 0,
    OUT_PLAIN,      // PRESENTED: never coalesced
    OUT_VISIBILITY, // key: window
    OUT_RELEASED,   // key: surface
    OUT_DISPLAYS,   // key: 0, at most one waits
};

struct ws_ring {
    struct ws_outbox *slot;
    size_t capacity, head, count;
};

// A reserved answer: one ring slot of room and the bytes to encode it into. Valid until
// commit or abort; a handler holds at most one, so nothing can move the slot meanwhile.
struct ws_ticket {
    uint8_t *bytes;
    bool held;
};

struct ws_surface_use {
    uint32_t number; // the client's own number
    uint32_t width;  // pixels, as added
    uint32_t height;
    uint32_t row_bytes;
    void *pixels; // from the host's map, until unmapped
    bool mapped;
    bool removed;         // REMOVE_SURFACE accepted: no later commit may name it
    bool reported;        // its SURFACE_RELEASED went out; false again when it is added anew
    bool cursor_held;     // shown as the cursor while this client is active
    uint32_t win_readers; // windows whose contents it is
};

struct ws_presented {
    uint32_t serial;
    uint8_t state; // enum presented_state
    uint64_t applied_at;
    uint64_t frame_vsync; // the main display's frame that took it, 0 until then
};

enum presented_state { P_UNSET = 0, P_TOUCHED, P_CLEAN };

struct ws_client {
    bool here;
    ws_client_id id;
    uint32_t pid;
    bool hello_done;
    bool refused; // the HELLO had no version in common: nothing more is accepted
    bool may_restore;
    uint32_t claim_epoch; // the epoch of the claim that stood, 0 for none
    bool list_open;       // a LIST whose entries are not all taken by `send`
    bool cursor_set;
    uint32_t created_windows;
    size_t open_count;
    uint32_t last_commit_serial; // of the last COMMIT or SET_CURSOR applied
    uint8_t welcome_token[WS_WIRE_TOKEN_SIZE];
    struct ws_cursor mine;           // the cursor this client last set, applied while it is active
    struct ws_ring out;              // answers and notices, in the order they were made
    struct ws_ring ev;               // events, drained after the outbox
    struct ws_surface_use *surfaces; // by surface number, for the binary search
    size_t surfaces_count, surfaces_capacity;
    struct ws_presented *presented;
    size_t presented_head, presented_count, presented_capacity;
    ws_window_id *wins; // the windows this connection created or restored, by number
    size_t wins_count, wins_capacity;
};

struct ws_display_state {
    uint32_t id;
    struct ws_rect bounds;
    uint32_t scale;
    uint32_t refresh_mhz;
    struct ws_pacer pacer;
    bool shadow_ready;
    struct ws_shadow shadow;
    struct ws_region owed; // the damage this display has not drawn yet, global points
    bool owed_all;         // every pixel of it
};

struct ws_pid_row { // ADR-403: creations of one program over every connection of the epoch
    uint32_t pid;
    uint32_t created;
};

struct ws_server {
    struct ws_server_config config;
    struct ws_server_host host;
    struct ws_scene *scene;
    struct ws_router *router;
    uint32_t next_client; // the number the next connect gets; never used again (ADR-402)
    size_t clients_here;
    struct ws_client *clients; // WS_CLIENTS_MAX slots, id - 1
    size_t ev_capacity;        // event slots of one client: never less than the router keeps
    struct ws_display_state displays[WS_DISPLAYS_MAX];
    size_t displays_count;
    struct ws_region pending; // damage owed to displays, global points, across compositions
    bool pending_all;         // every pixel of every display is owed
    struct ws_region part;    // scratch: one display's part of `pending`, one commit's damage
    struct ws_op *ops;        // scratch: the ops of the commit being applied
    size_t ops_capacity;
    struct ws_target *targets; // scratch: the router's view of the scene
    size_t targets_capacity, targets_count;
    const struct ws_window **front; // scratch: the scene front to back
    size_t front_capacity;
    struct ws_layer *layers; // scratch: one display's layers
    size_t layers_capacity;
    struct ws_pid_row *pids;
    size_t pids_count;
    ws_window_id max_window;    // the highest number given out this epoch
    double cursor_x, cursor_y;  // the pointer's place, whole points
    struct ws_cursor cursor;    // the applied cursor: the active client's last word
    ws_client_id cursor_client; // whose surface it holds, 0 when it is not a surface
    uint64_t last_main_vsync;   // of the last refresh of the main display
    uint64_t last_shown;        // the frame now on the glass, 0 while none is
};

// ---- the rings ----

static enum ws_status ring_grow(struct ws_ring *r, size_t most)
{
    if (r->count < r->capacity)
        return WS_OK;
    if (r->capacity >= most)
        return WS_ERR_NO_MEMORY;
    size_t want = r->capacity == 0 ? 16 : r->capacity * 2;
    if (want > most)
        want = most;
    struct ws_outbox *grown = malloc(want * sizeof *grown);
    if (grown == NULL)
        return WS_ERR_NO_MEMORY;
    for (size_t i = 0; i < r->count; i++)
        grown[i] = r->slot[(r->head + i) % r->capacity];
    free(r->slot);
    r->slot = grown;
    r->capacity = want;
    r->head = 0;
    return WS_OK;
}

static bool ring_room(struct ws_ring *r, size_t most, size_t want)
{
    return r->count + want <= r->capacity || r->capacity < most;
}

static struct ws_outbox *ring_tail(struct ws_ring *r)
{
    return &r->slot[(r->head + r->count) % r->capacity];
}

static struct ws_outbox *ring_head(struct ws_ring *r)
{
    return &r->slot[r->head];
}

static void ring_pop(struct ws_client *c, struct ws_ring *r)
{
    struct ws_outbox *e = ring_head(r);
    free(e->bytes);
    e->bytes = NULL;
    if (r == &c->out) {
        if (e->ends_request && c->open_count > 0)
            c->open_count--;
        if (e->list_end)
            c->list_open = false;
    }
    r->head = (r->head + 1) % r->capacity;
    r->count--;
}

static void ring_clear(struct ws_client *c, struct ws_ring *r)
{
    while (r->count > 0)
        ring_pop(c, r);
}

// Takes the memory an answer will need before its request has any effect.
static enum ws_status ticket_reserve(struct ws_client *c, struct ws_ticket *t)
{
    t->bytes = NULL;
    t->held = false;
    enum ws_status st = ring_grow(&c->out, WS_OUTBOX_MAX);
    if (st != WS_OK)
        return st;
    t->bytes = malloc(WS_TICKET_BYTES);
    if (t->bytes == NULL)
        return WS_ERR_NO_MEMORY;
    t->held = true;
    return WS_OK;
}

static void ticket_abort(struct ws_ticket *t)
{
    free(t->bytes);
    t->bytes = NULL;
    t->held = false;
}

static enum ws_status ticket_commit(struct ws_client *c, struct ws_ticket *t, uint16_t type,
                                    uint32_t serial, uint8_t kind, uint32_t key, size_t length,
                                    bool ends_request, bool list_end)
{
    struct ws_outbox *e = ring_tail(&c->out);
    e->bytes = t->bytes;
    e->length = length;
    e->serial = serial;
    e->type = type;
    e->kind = kind;
    e->key = key;
    e->ends_request = ends_request;
    e->list_end = list_end;
    c->out.count++;
    t->bytes = NULL;
    t->held = false;
    return WS_OK;
}

// Awaiting notices of one kind may be replaced by a newer one of the same key, so that a
// client that is slow to read still learns the last state, not a history. The slot of the
// dropped notice stays, so that nothing behind it moves.
static void notice_drop_old(struct ws_client *c, uint8_t kind, uint32_t key)
{
    for (size_t i = 0; i < c->out.count; i++) {
        struct ws_outbox *e = &c->out.slot[(c->out.head + i) % c->out.capacity];
        if (e->kind == kind && e->key == key && !e->ends_request) {
            free(e->bytes);
            e->bytes = NULL;
            return;
        }
    }
}

static enum ws_status notice_push(struct ws_client *c, uint16_t type, uint8_t kind, uint32_t key,
                                  const struct ws_message *m)
{
    if (kind != OUT_PLAIN)
        notice_drop_old(c, kind, key);
    if (!ring_room(&c->out, WS_OUTBOX_MAX, 1))
        return WS_ERR_NO_MEMORY;
    struct ws_ticket t;
    enum ws_status st = ticket_reserve(c, &t);
    if (st != WS_OK)
        return st;
    size_t length = ws_wire_encode(m, t.bytes, WS_TICKET_BYTES);
    if (length == 0) {
        ticket_abort(&t);
        return WS_ERR_NO_MEMORY;
    }
    return ticket_commit(c, &t, type, 0, kind, key, length, false, false);
}

// ---- encoding an answer ----

// Every answer of an accepted request is open until `send` has taken it.
static enum ws_status reply_commit(struct ws_client *c, struct ws_ticket *t, uint32_t serial,
                                   enum ws_status status, uint32_t value)
{
    struct ws_message m;
    memset(&m, 0, sizeof m);
    m.type = WS_MSG_REPLY;
    m.serial = serial;
    m.u.reply.status = (uint32_t)status;
    m.u.reply.value = value;
    size_t length = ws_wire_encode(&m, t->bytes, WS_TICKET_BYTES);
    if (length == 0) {
        ticket_abort(t);
        return WS_ERR_NO_MEMORY;
    }
    enum ws_status st =
        ticket_commit(c, t, WS_MSG_REPLY, serial, OUT_ANSWER, 0, length, true, false);
    if (st == WS_OK)
        c->open_count++;
    return st;
}

static enum ws_status welcome_commit(struct ws_client *c, struct ws_ticket *t, uint32_t serial,
                                     uint32_t epoch, const uint8_t token[WS_WIRE_TOKEN_SIZE])
{
    struct ws_message m;
    memset(&m, 0, sizeof m);
    m.type = WS_MSG_WELCOME;
    m.serial = serial;
    m.u.welcome.version = WS_WIRE_VERSION;
    m.u.welcome.client = c->id;
    m.u.welcome.epoch = epoch;
    memcpy(m.u.welcome.token, token, WS_WIRE_TOKEN_SIZE);
    size_t length = ws_wire_encode(&m, t->bytes, WS_TICKET_BYTES);
    if (length == 0) {
        ticket_abort(t);
        return WS_ERR_NO_MEMORY;
    }
    enum ws_status st =
        ticket_commit(c, t, WS_MSG_WELCOME, serial, OUT_ANSWER, 0, length, true, false);
    if (st == WS_OK)
        c->open_count++;
    return st;
}

static enum ws_status info_commit(struct ws_client *c, struct ws_ticket *t, uint32_t serial,
                                  const struct ws_window_info *info)
{
    struct ws_message m;
    memset(&m, 0, sizeof m);
    m.type = WS_MSG_WINDOW_INFO;
    m.serial = serial;
    m.u.info = *info;
    size_t length = ws_wire_encode(&m, t->bytes, WS_TICKET_BYTES);
    if (length == 0) {
        ticket_abort(t);
        return WS_ERR_NO_MEMORY;
    }
    enum ws_status st =
        ticket_commit(c, t, WS_MSG_WINDOW_INFO, serial, OUT_ANSWER, 0, length, true, false);
    if (st == WS_OK)
        c->open_count++;
    return st;
}

// The events: a slot of the event queue is already grown when this is called, and the bytes
// live in the slot, so nothing here can fail for lack of a small allocation.
static void event_push(struct ws_client *c, const struct ws_event *event)
{
    struct ws_message m;
    memset(&m, 0, sizeof m);
    m.type = WS_MSG_EVENT;
    m.u.event = *event;
    struct ws_outbox *e = ring_tail(&c->ev);
    e->length = ws_wire_encode(&m, e->inl, sizeof e->inl);
    if (e->length == 0)
        return; // an event always fits in WS_EVENT_BYTES; this cannot happen
    e->bytes = NULL;
    e->serial = 0;
    e->type = WS_MSG_EVENT;
    e->kind = OUT_PLAIN;
    e->key = 0;
    e->ends_request = false;
    e->list_end = false;
    c->ev.count++;
}

// ---- small lookups ----

static struct ws_client *client_of(struct ws_server *s, ws_client_id id)
{
    if (s == NULL || id == 0 || id > WS_CLIENTS_MAX)
        return NULL;
    struct ws_client *c = &s->clients[id - 1];
    return c->here ? c : NULL;
}

static struct ws_surface_use *surface_find(struct ws_client *c, uint32_t number)
{
    size_t lo = 0, hi = c->surfaces_count;
    while (lo < hi) { // the surfaces are kept by number
        size_t mid = lo + (hi - lo) / 2;
        if (c->surfaces[mid].number < number)
            lo = mid + 1;
        else
            hi = mid;
    }
    if (lo < c->surfaces_count && c->surfaces[lo].number == number)
        return &c->surfaces[lo];
    return NULL;
}

static struct ws_surface_use *held_surface(struct ws_client *c)
{
    for (size_t i = 0; i < c->surfaces_count; i++)
        if (c->surfaces[i].cursor_held)
            return &c->surfaces[i];
    return NULL;
}

// A row per program (pid stands in for the audit token until WS-20, ADR-403). Creations
// never fall while the epoch lasts.
static uint32_t *pid_row(struct ws_server *s, uint32_t pid, enum ws_status *err)
{
    for (size_t i = 0; i < s->pids_count; i++)
        if (s->pids[i].pid == pid)
            return &s->pids[i].created;
    if (s->pids_count >= WS_PID_ROWS_MAX) {
        *err = WS_ERR_LIMIT;
        return NULL;
    }
    struct ws_pid_row *grown = realloc(s->pids, (s->pids_count + 1) * sizeof *s->pids);
    if (grown == NULL) {
        *err = WS_ERR_NO_MEMORY;
        return NULL;
    }
    s->pids = grown;
    s->pids[s->pids_count].pid = pid;
    s->pids[s->pids_count].created = 0;
    return &s->pids[s->pids_count++].created;
}

// ---- the cursor ----

// The server's own arrow, ours, not measured on macOS. Black on clear, 12 by 19 points.
static const char *const arrow_rows[19] = {
    "K...........", "KK..........", "KWK.........", "KWWK........", "KWWWK.......",
    "KWWWWK......", "KWWWWWK.....", "KWWWWWWK....", "KWWWWWWWK...", "KWWWWWWWWK..",
    "KWWWWWWWWWK.", "KWWWWWWWWWWK", "KWWWWK......", "KWWKWWK.....", "KWZ.KWWK....",
    "KZ...KWWK...", "......KWWK..", ".......KWWK.", ".......KWWK.",
};
#define ARROW_W 12
#define ARROW_H 19

static uint32_t arrow_pixels[ARROW_W * ARROW_H];
static bool arrow_ready;

static const struct ws_image *arrow_image(void)
{
    if (!arrow_ready) {
        for (size_t y = 0; y < ARROW_H; y++)
            for (size_t x = 0; x < ARROW_W; x++) {
                char ch = arrow_rows[y][x];
                uint32_t px = 0;
                if (ch == 'K')
                    px = 0xFF000000u; // black
                else if (ch == 'W' || ch == 'Z')
                    px = 0xFFFFFFFFu; // white
                arrow_pixels[y * ARROW_W + x] = px;
            }
        arrow_ready = true;
    }
    static struct ws_image image;
    if (image.pixels == NULL) {
        image.pixels = arrow_pixels;
        image.width = ARROW_W;
        image.height = ARROW_H;
        image.row_bytes = ARROW_W * 4;
    }
    return &image;
}

// The rectangle of the applied cursor at the pointer's place, or an empty one.
static struct ws_rect cursor_rect(struct ws_server *s)
{
    struct ws_rect r = {0, 0, 0, 0};
    if (s->cursor.shape == WS_CURSOR_SURFACE) {
        struct ws_client *c = client_of(s, s->cursor_client);
        struct ws_surface_use *row = c ? surface_find(c, s->cursor.surface) : NULL;
        if (row == NULL || !row->mapped)
            return r;
        r.x = (int32_t)s->cursor_x - (int32_t)s->cursor.hot_x;
        r.y = (int32_t)s->cursor_y - (int32_t)s->cursor.hot_y;
        r.width = (int32_t)(row->width / s->cursor.scale);
        r.height = (int32_t)(row->height / s->cursor.scale);
    }
    else if (s->cursor.shape == WS_CURSOR_ARROW) {
        r.x = (int32_t)s->cursor_x;
        r.y = (int32_t)s->cursor_y;
        r.width = ARROW_W;
        r.height = ARROW_H;
    }
    if (ws_rect_empty(r) || !ws_rect_valid(r))
        return (struct ws_rect){0, 0, 0, 0};
    return r;
}

// What the cursor covers must be drawn again, or it leaves a trail.
static void cursor_damage(struct ws_server *s, uint64_t now)
{
    struct ws_rect r = cursor_rect(s);
    if (ws_rect_empty(r))
        return;
    for (size_t i = 0; i < s->displays_count; i++) {
        struct ws_display_state *d = &s->displays[i];
        if (ws_region_add(&d->owed, r) != WS_OK)
            d->owed_all = true;
        ws_pacer_damage(&d->pacer, now);
    }
}

// A use of a surface is let go: the one SURFACE_RELEASED, when both uses are gone, and the
// unmapping of a removed surface that nothing shows any more.
static void surface_use_dropped(struct ws_server *s, struct ws_client *c,
                                struct ws_surface_use *row)
{
    if (row->win_readers != 0 || row->cursor_held)
        return;
    if (!row->removed && !row->reported) {
        struct ws_message m;
        memset(&m, 0, sizeof m);
        m.type = WS_MSG_SURFACE_RELEASED;
        m.u.released.surface = row->number;
        m.u.released.commit_serial = c->last_commit_serial;
        notice_push(c, WS_MSG_SURFACE_RELEASED, OUT_RELEASED, row->number, &m);
        row->reported = true;
    }
    if (row->removed && row->mapped) {
        s->host.unmap_surface(s->host.context, c->id, row->number);
        row->mapped = false;
        row->pixels = NULL;
    }
}

// Applies the active client's cursor: the picture the server draws until the next change.
static void cursor_apply(struct ws_server *s, uint64_t now)
{
    ws_client_id a = ws_router_active(s->router);
    struct ws_client *c = client_of(s, a);
    struct ws_cursor want = {WS_CURSOR_ARROW, 0, 0, 0, 0};
    struct ws_surface_use *row = NULL;
    if (c != NULL && c->cursor_set) {
        want = c->mine;
        if (want.shape == WS_CURSOR_SURFACE) {
            row = surface_find(c, want.surface);
            if (row == NULL || row->removed) {
                want = (struct ws_cursor){WS_CURSOR_ARROW, 0, 0, 0, 0};
                row = NULL;
            }
        }
    }
    cursor_damage(s, now); // the old picture's place
    if (s->cursor_client != 0) {
        struct ws_client *oc = client_of(s, s->cursor_client);
        struct ws_surface_use *orow = oc ? held_surface(oc) : NULL;
        bool keep = row != NULL && oc == c && orow == row;
        if (!keep) {
            if (orow != NULL) {
                orow->cursor_held = false;
                surface_use_dropped(s, oc, orow);
            }
            s->cursor_client = 0;
        }
    }
    if (row != NULL && s->cursor_client == 0) {
        row->cursor_held = true;
        s->cursor_client = c->id;
    }
    s->cursor = want;
    cursor_damage(s, now); // and the new one's
}

// ---- the scene's view for the router and the compositor ----

static enum ws_status grow_front(struct ws_server *s, size_t n)
{
    if (n <= s->front_capacity)
        return WS_OK;
    const struct ws_window **grown = realloc(s->front, n * sizeof *s->front);
    if (grown == NULL)
        return WS_ERR_NO_MEMORY;
    s->front = grown;
    s->front_capacity = n;
    return WS_OK;
}

static enum ws_status targets_build(struct ws_server *s)
{
    size_t n = ws_scene_front_to_back(s->scene, NULL, 0);
    enum ws_status st = grow_front(s, n);
    if (st != WS_OK)
        return st;
    n = ws_scene_front_to_back(s->scene, s->front, s->front_capacity);
    if (n > s->targets_capacity) {
        struct ws_target *grown = realloc(s->targets, n * sizeof *s->targets);
        if (grown == NULL)
            return WS_ERR_NO_MEMORY;
        s->targets = grown;
        s->targets_capacity = n;
    }
    for (size_t i = 0; i < n; i++) {
        const struct ws_window *w = s->front[i];
        s->targets[i].window = w->id;
        s->targets[i].client = w->client;
        s->targets[i].bounds = w->bounds;
        s->targets[i].ignores_mouse = (w->flags & WS_WINDOW_IGNORES_MOUSE) != 0;
    }
    s->targets_count = n;
    return WS_OK;
}

// What the scene owes as reports: visibility notices to owners, and the surfaces that are no
// window's contents any more.
static void pump_reports(struct ws_server *s)
{
    ws_window_id win;
    bool visible;
    while (ws_scene_next_visibility(s->scene, &win, &visible)) {
        const struct ws_window *w = ws_scene_find(s->scene, win);
        if (w == NULL)
            continue;
        struct ws_client *oc = client_of(s, w->client);
        if (oc == NULL || !oc->hello_done)
            continue;
        struct ws_message m;
        memset(&m, 0, sizeof m);
        m.type = WS_MSG_VISIBILITY;
        m.u.visibility.window = win;
        m.u.visibility.visible = visible ? 1u : 0u;
        notice_push(oc, WS_MSG_VISIBILITY, OUT_VISIBILITY, (uint32_t)win, &m);
    }
    ws_client_id rc;
    uint32_t rs;
    while (ws_scene_next_released(s->scene, &rc, &rs)) {
        struct ws_client *oc = client_of(s, rc);
        if (oc == NULL)
            continue;
        struct ws_surface_use *row = surface_find(oc, rs);
        if (row == NULL || row->win_readers == 0)
            continue;
        row->win_readers--;
        surface_use_dropped(s, oc, row);
    }
}

// What the scene owes as pixels: this commit's damage joins what every display owes, and
// every display is told that something changed.
static void pump_damage(struct ws_server *s, uint64_t now)
{
    struct ws_region got = {NULL, 0, 0};
    bool all = false;
    if (ws_scene_take_damage(s->scene, &got) != WS_OK) {
        all = true; // no memory: every pixel is drawn, which needs none
    }
    else {
        for (size_t i = 0; i < got.count; i++)
            for (size_t k = 0; k < s->displays_count; k++) {
                struct ws_display_state *d = &s->displays[k];
                if (!ws_rect_empty(ws_rect_intersect(got.rects[i], d->bounds)) &&
                    ws_region_add(&d->owed, got.rects[i]) != WS_OK)
                    d->owed_all = true;
            }
    }
    if (all)
        for (size_t k = 0; k < s->displays_count; k++)
            s->displays[k].owed_all = true;
    ws_region_free(&got);
    for (size_t k = 0; k < s->displays_count; k++)
        if (s->displays[k].owed_all || s->displays[k].owed.count > 0)
            ws_pacer_damage(&s->displays[k].pacer, now);
}

// Moves the router's events into the clients' event queues. One that has no room stays in
// the router, which holds it until ws_server_writable tries again.
static void pump_events(struct ws_server *s)
{
    for (size_t i = 0; i < WS_CLIENTS_MAX; i++) {
        struct ws_client *c = &s->clients[i];
        if (!c->here || !c->hello_done)
            continue;
        while (c->ev.count < s->ev_capacity) {
            if (ring_grow(&c->ev, s->ev_capacity) != WS_OK)
                break; // no memory: the router keeps the events
            struct ws_event ev;
            if (!ws_router_next(s->router, c->id, &ev))
                break;
            event_push(c, &ev);
        }
    }
}

// ---- lifecycle ----

// One client is gone: its windows, surfaces, events, capture and focus go, and its number is
// not handed out again in this epoch (ADR-402). `send` is not called for it again.
static void disconnect_client(struct ws_server *s, ws_client_id id, uint64_t now)
{
    struct ws_client *c = client_of(s, id);
    if (c == NULL)
        return;
    bool was_active = ws_router_active(s->router) == id;
    ws_scene_client_gone(s->scene, id);
    ws_router_client_gone(s->router, id);
    for (size_t i = 0; i < c->surfaces_count; i++)
        if (c->surfaces[i].mapped)
            s->host.unmap_surface(s->host.context, id, c->surfaces[i].number);
    if (s->cursor_client == id) {
        s->cursor = (struct ws_cursor){WS_CURSOR_ARROW, 0, 0, 0, 0};
        s->cursor_client = 0;
    }
    ring_clear(c, &c->out);
    ring_clear(c, &c->ev);
    free(c->out.slot);
    free(c->ev.slot);
    free(c->surfaces);
    free(c->presented);
    free(c->wins);
    memset(c, 0, sizeof *c);
    s->clients_here--;
    pump_reports(s);
    pump_damage(s, now);
    if (was_active) {
        // The client of the front window on screen at level 0 becomes active, or nobody.
        ws_client_id next = 0;
        if (grow_front(s, ws_scene_front_to_back(s->scene, NULL, 0)) == WS_OK) {
            size_t n = ws_scene_front_to_back(s->scene, s->front, s->front_capacity);
            for (size_t i = 0; i < n; i++)
                if (s->front[i]->level == 0) {
                    next = s->front[i]->client;
                    break;
                }
        }
        ws_router_activate(s->router, next, now);
    }
    cursor_apply(s, now);
    pump_events(s);
}

void ws_server_disconnect(struct ws_server *server, ws_client_id client, uint64_t now)
{
    if (server == NULL)
        return;
    disconnect_client(server, client, now);
}

enum ws_status ws_server_connect(struct ws_server *server, uint32_t pid, ws_client_id *out)
{
    if (server == NULL || out == NULL)
        return WS_ERR_INVALID;
    if (server->next_client >= WS_CLIENTS_MAX + 1)
        return WS_ERR_LIMIT; // the epoch's client numbers are used up (ADR-402)
    // Number next_client lives in slot next_client-1: ids rise from 1, never reused (ADR-402),
    // and client_of indexes id-1.
    struct ws_client *c = &server->clients[server->next_client - 1];
    // Numbers are never handed out twice, so the slot cannot be in use.
    memset(c, 0, sizeof *c);
    c->here = true;
    c->id = server->next_client;
    c->pid = pid;
    server->clients_here++;
    *out = c->id;
    server->next_client++;
    return WS_OK;
}

struct ws_server *ws_server_create(const struct ws_server_config *config,
                                   const struct ws_server_host *host)
{
    if (config == NULL || host == NULL || config->token == NULL || host->send == NULL)
        return NULL;
    if (config->epoch == 0 || config->epoch > WS_EPOCH_MAX)
        return NULL;
    struct ws_server *s = malloc(sizeof *s);
    if (s == NULL)
        return NULL;
    memset(s, 0, sizeof *s);
    s->config = *config;
    s->host = *host;
    s->next_client = 1;
    s->ev_capacity = config->router.queue_limit != 0 ? config->router.queue_limit : 4096;
    s->scene = ws_scene_create(config->epoch);
    s->router = ws_router_create(&config->router);
    s->clients = calloc(WS_CLIENTS_MAX, sizeof *s->clients);
    if (s->scene == NULL || s->router == NULL || s->clients == NULL) {
        ws_scene_destroy(s->scene);
        ws_router_destroy(s->router);
        free(s->clients);
        free(s);
        return NULL;
    }
    return s;
}

void ws_server_destroy(struct ws_server *server)
{
    if (server == NULL)
        return;
    for (size_t i = 0; i < WS_CLIENTS_MAX; i++)
        if (server->clients[i].here) {
            struct ws_client *c = &server->clients[i];
            for (size_t k = 0; k < c->surfaces_count; k++)
                if (c->surfaces[k].mapped)
                    server->host.unmap_surface(server->host.context, c->id, c->surfaces[k].number);
            ring_clear(c, &c->out);
            ring_clear(c, &c->ev);
            free(c->out.slot);
            free(c->ev.slot);
            free(c->surfaces);
            free(c->presented);
            free(c->wins);
        }
    for (size_t i = 0; i < server->displays_count; i++) {
        ws_shadow_free(&server->displays[i].shadow);
        ws_region_free(&server->displays[i].owed);
    }
    ws_region_free(&server->pending);
    ws_scene_destroy(server->scene);
    ws_router_destroy(server->router);
    ws_region_free(&server->part);
    free(server->ops);
    free(server->targets);
    free(server->front);
    free(server->layers);
    free(server->pids);
    free(server->clients);
    free(server);
}

// ---- displays ----

enum ws_status ws_server_set_displays(struct ws_server *server, const struct ws_display *displays,
                                      size_t count, uint64_t now)
{
    if (server == NULL || (displays == NULL && count > 0))
        return WS_ERR_INVALID;
    if (count > WS_DISPLAYS_MAX)
        return WS_ERR_LIMIT;
    struct ws_rect rects[WS_DISPLAYS_MAX];
    for (size_t i = 0; i < count; i++) {
        const struct ws_display *d = &displays[i];
        if (d->id == 0 || d->scale < 1 || d->scale > 4 || d->refresh_mhz == 0)
            return WS_ERR_INVALID;
        if (ws_rect_empty(d->bounds) || !ws_rect_valid(d->bounds))
            return WS_ERR_INVALID;
        if (i == 0 && (d->bounds.x != 0 || d->bounds.y != 0))
            return WS_ERR_INVALID;
        rects[i] = d->bounds;
        for (size_t j = 0; j < i; j++)
            if (displays[j].id == d->id)
                return WS_ERR_INVALID;
    }
    for (size_t i = 0; i < count; i++)
        for (size_t j = 0; j < count; j++)
            if (i != j) {
                // Places so far apart that the bounds of all fail ws_rect_valid.
                struct ws_rect u;
                u.x = displays[i].bounds.x < displays[j].bounds.x ? displays[i].bounds.x
                                                                  : displays[j].bounds.x;
                u.y = displays[i].bounds.y < displays[j].bounds.y ? displays[i].bounds.y
                                                                  : displays[j].bounds.y;
                int32_t rx = displays[i].bounds.x + (int32_t)displays[i].bounds.width;
                int32_t ry = displays[i].bounds.y + (int32_t)displays[i].bounds.height;
                int32_t jx = displays[j].bounds.x + (int32_t)displays[j].bounds.width;
                int32_t jy = displays[j].bounds.y + (int32_t)displays[j].bounds.height;
                u.width = (rx > jx ? rx : jx) - u.x;
                u.height = (ry > jy ? ry : jy) - u.y;
                if (!ws_rect_valid(u))
                    return WS_ERR_INVALID;
            }
    // Every input is checked; nothing has changed yet. The old displays are kept on any
    // refusal, and the scene is told first, which can still fail.
    enum ws_status st = ws_scene_set_displays(server->scene, rects, count);
    if (st != WS_OK)
        return st;
    struct ws_display_state old[WS_DISPLAYS_MAX];
    size_t old_count = server->displays_count;
    memcpy(old, server->displays, sizeof old);
    server->displays_count = count;
    for (size_t i = 0; i < count; i++) {
        struct ws_display_state *d = &server->displays[i];
        bool same = i < old_count && old[i].id == displays[i].id &&
                    rects_same(old[i].bounds, displays[i].bounds) &&
                    old[i].refresh_mhz == displays[i].refresh_mhz;
        d->id = displays[i].id;
        d->bounds = displays[i].bounds;
        d->scale = displays[i].scale;
        d->refresh_mhz = displays[i].refresh_mhz;
        d->shadow_ready = false;
        ws_shadow_free(&d->shadow);
        d->shadow_ready = ws_shadow_init(&d->shadow, d->scale) == WS_OK;
        if (!same) {
            ws_region_clear(&d->owed);
            d->owed_all = true; // a new picture: every pixel is drawn
        }
        uint64_t refresh = 1000000000ull * 1000ull / d->refresh_mhz;
        uint64_t budget = server->config.budget_ns;
        if (budget == 0 || budget >= refresh / 2)
            budget = refresh / 4;
        if (same) {
            d->pacer = old[i].pacer; // the same display: its phase is kept
        }
        else {
            ws_pacer_init(&d->pacer, refresh, budget, now);
        }
        ws_pacer_damage(&d->pacer, now);
    }
    for (size_t i = count; i < old_count; i++)
        ws_region_free(&old[i].owed);
    for (size_t i = 0; i < WS_CLIENTS_MAX; i++) {
        struct ws_client *c = &server->clients[i];
        if (!c->here || !c->hello_done)
            continue;
        struct ws_message m;
        memset(&m, 0, sizeof m);
        m.type = WS_MSG_DISPLAYS_CHANGED;
        notice_push(c, WS_MSG_DISPLAYS_CHANGED, OUT_DISPLAYS, 0, &m);
    }
    return WS_OK;
}

// ---- HELLO: the claim is checked, never believed (ADR-401, ADR-403, ADR-404) ----

static bool token_same(const uint8_t a[WS_WIRE_TOKEN_SIZE], const uint8_t b[WS_WIRE_TOKEN_SIZE])
{
    uint8_t diff = 0;
    for (size_t i = 0; i < WS_WIRE_TOKEN_SIZE; i++)
        diff |= (uint8_t)(a[i] ^ b[i]);
    return diff == 0;
}

// Handles the takeover: the old connection goes, the new one takes its windows.
static void takeover(struct ws_server *s, ws_client_id old_id, uint64_t now)
{
    disconnect_client(s, old_id, now);
}

static enum ws_status hello_refused(struct ws_server *s, struct ws_client *c, uint32_t serial,
                                    uint32_t epoch, const uint8_t token[WS_WIRE_TOKEN_SIZE],
                                    uint64_t now);

static enum ws_status hello_handle(struct ws_server *s, struct ws_client *c, uint32_t serial,
                                   const struct ws_message *m, uint64_t now)
{
    // A version range that holds WS_WIRE_VERSION, or no deal in words.
    if (m->u.hello.version_min > WS_WIRE_VERSION || m->u.hello.version_max < WS_WIRE_VERSION)
        return hello_refused(s, c, serial, m->u.hello.former_epoch, m->u.hello.former_token, now);
    // former_epoch 0 means no claim (ws_wire.h): a fresh connection, new numbers, nothing
    // to check.
    if (m->u.hello.former_epoch != 0) {
        if (m->u.hello.former_epoch == s->config.epoch) {
            // A client of this epoch. Its token must match, and a takeover ends the old one.
            struct ws_client *other = client_of(s, m->u.hello.former_client);
            if (other != NULL && other != c) {
                if (other->pid != c->pid ||
                    !token_same(other->welcome_token, m->u.hello.former_token))
                    return hello_refused(s, c, serial, m->u.hello.former_epoch,
                                         m->u.hello.former_token, now);
                takeover(s, other->id, now);
                c->may_restore = true;
                c->claim_epoch = s->config.epoch;
            }
            else {
                // Gone, never here, or the fresh number of this very connection: the token
                // callback must draw exactly the presented bytes for the pair (ADR-401).
                uint8_t want[WS_WIRE_TOKEN_SIZE];
                s->config.token(s->host.context, m->u.hello.former_epoch, m->u.hello.former_client,
                                want);
                if (!token_same(want, m->u.hello.former_token))
                    return hello_refused(s, c, serial, m->u.hello.former_epoch,
                                         m->u.hello.former_token, now);
                c->may_restore = true;
                c->claim_epoch = m->u.hello.former_epoch;
            }
        }
        else {
            // An earlier epoch: the server has no memory of it; the token callback draws the
            // bytes for the pair, and only its saying yes lets old numbers come back.
            uint8_t want[WS_WIRE_TOKEN_SIZE];
            s->config.token(s->host.context, m->u.hello.former_epoch, m->u.hello.former_client,
                            want);
            if (!token_same(want, m->u.hello.former_token))
                return hello_refused(s, c, serial, m->u.hello.former_epoch, m->u.hello.former_token,
                                     now);
            c->may_restore = true;
            c->claim_epoch = m->u.hello.former_epoch;
        }
    }
    // The claim stood, or there was none: the new connection gets its WELCOME.
    c->hello_done = true;
    struct ws_ticket t;
    enum ws_status st = ticket_reserve(c, &t);
    if (st != WS_OK)
        return st;
    s->config.token(s->host.context, s->config.epoch, c->id, c->welcome_token);
    st = welcome_commit(c, &t, serial, s->config.epoch, c->welcome_token);
    if (st != WS_OK)
        return st;
    cursor_apply(s, now);
    pump_events(s);
    return WS_OK;
}

static enum ws_status hello_refused(struct ws_server *s, struct ws_client *c, uint32_t serial,
                                    uint32_t epoch, const uint8_t token[WS_WIRE_TOKEN_SIZE],
                                    uint64_t now)
{
    // No version in common, or a claim that did not stand: REPLY WS_ERR_VERSION, and the
    // connection stays but takes nothing more until a HELLO stands.
    (void)s;
    (void)epoch;
    (void)token;
    (void)now;
    struct ws_ticket t;
    enum ws_status st = ticket_reserve(c, &t);
    if (st != WS_OK)
        return st;
    st = reply_commit(c, &t, serial, WS_ERR_VERSION, 0);
    if (st != WS_OK) {
        ticket_abort(&t);
        return st;
    }
    (void)epoch;
    (void)token;
    (void)now;
    return WS_OK;
}

// ---- the windows of one connection ----

static enum ws_status wins_add(struct ws_client *c, ws_window_id id)
{
    if (c->wins_count == c->wins_capacity) {
        size_t want = c->wins_capacity == 0 ? 16 : c->wins_capacity * 2;
        ws_window_id *grown = realloc(c->wins, want * sizeof *c->wins);
        if (grown == NULL)
            return WS_ERR_NO_MEMORY;
        c->wins = grown;
        c->wins_capacity = want;
    }
    c->wins[c->wins_count++] = id;
    return WS_OK;
}

// Keeps only the windows the scene still has for this client.
static void wins_compact(struct ws_client *c, struct ws_scene *scene)
{
    size_t out = 0;
    for (size_t i = 0; i < c->wins_count; i++) {
        const struct ws_window *w = ws_scene_find(scene, c->wins[i]);
        if (w != NULL && w->client == c->id)
            c->wins[out++] = c->wins[i];
    }
    c->wins_count = out;
}

// The surfaces that are no window's contents have their readers counted down, and the one
// that loses its last reader gets its SURFACE_RELEASED.
static void surfaces_settle(struct ws_server *s, struct ws_client *c, struct ws_scene *scene)
{
    for (size_t i = 0; i < c->surfaces_count; i++) {
        struct ws_surface_use *row = &c->surfaces[i];
        uint32_t readers = 0;
        for (size_t k = 0; k < c->wins_count; k++) {
            const struct ws_window *w = ws_scene_find(scene, c->wins[k]);
            if (w != NULL && w->client == c->id && w->surface == row->number)
                readers++;
        }
        bool was = row->win_readers != 0;
        row->win_readers = readers;
        if (was && readers == 0)
            surface_use_dropped(s, c, row);
    }
}

// ---- COMMIT ----

static enum ws_status commit_handle(struct ws_server *s, struct ws_client *c, uint32_t serial,
                                    const struct ws_message *m, uint64_t now)
{
    size_t offset = 0;
    size_t count = 0;
    enum ws_status st;
    for (;;) { // every op is read before any is applied
        struct ws_op op;
        if (!ws_wire_next_op(m, &offset, &op))
            break;
        count++;
    }
    if (offset != m->u.commit.size || count != m->u.commit.count)
        return WS_ERR_INVALID; // the client broke the protocol: the caller disconnects it
    if (count > s->ops_capacity) {
        struct ws_op *grown = realloc(s->ops, count * sizeof *s->ops);
        if (grown == NULL) {
            // The answer comes first, so the refusal is a REPLY like any other.
            struct ws_ticket t;
            enum ws_status st2 = ticket_reserve(c, &t);
            if (st2 != WS_OK)
                return st2;
            return reply_commit(c, &t, serial, WS_ERR_NO_MEMORY, 0);
        }
        s->ops = grown;
        s->ops_capacity = count;
    }
    offset = 0;
    for (size_t i = 0; i < count; i++)
        (void)ws_wire_next_op(m, &offset, &s->ops[i]);
    // A surface the commit names must be one this client added and did not remove, with the
    // size it was added with. Checked before the scene is asked.
    for (size_t i = 0; i < count; i++) {
        struct ws_op *op = &s->ops[i];
        if (op->kind != WS_OP_SET_SURFACE)
            continue;
        struct ws_surface_use *row = surface_find(c, op->u.contents.surface);
        uint32_t bad = WS_ERR_NOT_FOUND;
        if (row == NULL || row->removed)
            ;
        else if (row->width != op->u.contents.width || row->height != op->u.contents.height)
            bad = WS_ERR_INVALID;
        else
            continue;
        struct ws_ticket t;
        st = ticket_reserve(c, &t);
        if (st != WS_OK)
            return st;
        return reply_commit(c, &t, serial, bad, (uint32_t)i);
    }
    if (c->presented_count + 1 > WS_PRESENTED_MAX) {
        struct ws_ticket t;
        st = ticket_reserve(c, &t);
        if (st != WS_OK)
            return st;
        return reply_commit(c, &t, serial, WS_ERR_LIMIT, 0);
    }
    size_t failed = 0;
    st = ws_scene_apply(s->scene, c->id, s->ops, count, &failed);
    struct ws_ticket t;
    enum ws_status st2 = ticket_reserve(c, &t);
    if (st2 != WS_OK)
        return st2;
    if (st != WS_OK)
        return reply_commit(c, &t, serial, st, (uint32_t)failed);
    c->last_commit_serial = serial;
    wins_compact(c, s->scene);
    surfaces_settle(s, c, s->scene);
    if (c->presented_count == c->presented_capacity) {
        size_t want = c->presented_capacity == 0 ? 16 : c->presented_capacity * 2;
        if (want > WS_PRESENTED_MAX)
            want = WS_PRESENTED_MAX;
        struct ws_presented *grown = realloc(c->presented, want * sizeof *c->presented);
        if (grown == NULL) {
            // Applied, but the client is told at the next refresh that can hold a record.
            ;
        }
        else {
            c->presented = grown;
            c->presented_capacity = want;
        }
    }
    if (c->presented_count < c->presented_capacity) {
        size_t tail = (c->presented_head + c->presented_count) % c->presented_capacity;
        c->presented[tail].serial = serial;
        c->presented[tail].state = P_TOUCHED;
        c->presented[tail].applied_at = now;
        c->presented[tail].frame_vsync = 0;
        c->presented_count++;
    }
    st2 = reply_commit(c, &t, serial, WS_OK, 0);
    if (st2 != WS_OK)
        return st2;
    pump_reports(s);
    pump_damage(s, now);
    pump_events(s);
    ws_router_scene_changed(s->router, now, s->targets, s->targets_count);
    cursor_damage(s, now);
    return WS_OK;
}

// ---- the other requests ----

static void fill_info(struct ws_client *c, const struct ws_window *w, struct ws_window_info *info)
{
    memset(info, 0, sizeof *info);
    info->window = w->id;
    info->client = w->client;
    info->pid = c->pid;
    info->bounds = w->bounds;
    info->level = w->level;
    info->alpha = w->alpha;
    info->flags = w->flags;
    info->on_screen = w->on_screen ? 1u : 0u;
}

static enum ws_status create_handle(struct ws_server *s, struct ws_client *c, uint32_t serial,
                                    uint64_t now)
{
    if (c->created_windows >= WS_SERVER_CREATED_WINDOWS_MAX ||
        (s->max_window & WS_WINDOW_NUMBER_MAX) >= WS_WINDOW_NUMBER_MAX) {
        struct ws_ticket t;
        enum ws_status st = ticket_reserve(c, &t);
        if (st != WS_OK)
            return st;
        return reply_commit(c, &t, serial, WS_ERR_LIMIT, 0);
    }
    uint32_t *epoch_created = NULL;
    enum ws_status st = WS_OK;
    epoch_created = pid_row(s, c->pid, &st);
    if (epoch_created == NULL) {
        struct ws_ticket t;
        enum ws_status st2 = ticket_reserve(c, &t);
        if (st2 != WS_OK)
            return st2;
        return reply_commit(c, &t, serial, st, 0);
    }
    if (*epoch_created >= WS_SERVER_CREATED_WINDOWS_MAX) {
        struct ws_ticket t;
        enum ws_status st2 = ticket_reserve(c, &t);
        if (st2 != WS_OK)
            return st2;
        return reply_commit(c, &t, serial, WS_ERR_LIMIT, 0);
    }
    ws_window_id id = 0;
    st = ws_scene_window_create(s->scene, c->id, &id);
    struct ws_ticket t;
    enum ws_status st2 = ticket_reserve(c, &t);
    if (st2 != WS_OK)
        return st2;
    if (st != WS_OK)
        return reply_commit(c, &t, serial, st, 0);
    *epoch_created += 1;
    c->created_windows += 1;
    if (id > s->max_window)
        s->max_window = id;
    st2 = reply_commit(c, &t, serial, WS_OK, (uint32_t)id);
    if (st2 != WS_OK)
        return st2;
    (void)wins_add(c, id);
    pump_events(s);
    (void)now;
    return WS_OK;
}

static enum ws_status restore_handle(struct ws_server *s, struct ws_client *c, uint32_t serial,
                                     const struct ws_message *m, uint64_t now)
{
    if (!c->may_restore) {
        struct ws_ticket t;
        enum ws_status st = ticket_reserve(c, &t);
        if (st != WS_OK)
            return st;
        // A number this connection never owned: exactly the hole the token closes.
        return reply_commit(c, &t, serial, WS_ERR_NOT_OWNER, 0);
    }
    ws_window_id id = (ws_window_id)m->u.window.window;
    enum ws_status st = ws_scene_window_restore(s->scene, c->id, id);
    struct ws_ticket t;
    enum ws_status st2 = ticket_reserve(c, &t);
    if (st2 != WS_OK)
        return st2;
    if (st != WS_OK)
        return reply_commit(c, &t, serial, st, 0);
    st2 = reply_commit(c, &t, serial, WS_OK, (uint32_t)id);
    if (st2 != WS_OK)
        return st2;
    (void)wins_add(c, id);
    if (id > s->max_window)
        s->max_window = id;
    pump_events(s);
    (void)now;
    return WS_OK;
}

static enum ws_status query_handle(struct ws_server *s, struct ws_client *c, uint32_t serial,
                                   const struct ws_message *m)
{
    const struct ws_window *w = ws_scene_find(s->scene, (ws_window_id)m->u.window.window);
    struct ws_ticket t;
    enum ws_status st = ticket_reserve(c, &t);
    if (st != WS_OK)
        return st;
    if (w == NULL || w->client != c->id)
        return reply_commit(c, &t, serial, WS_ERR_NOT_FOUND, 0);
    struct ws_window_info info;
    fill_info(c, w, &info);
    return info_commit(c, &t, serial, &info);
}

static int wins_cmp(const void *a, const void *b)
{
    ws_window_id x = *(const ws_window_id *)a, y = *(const ws_window_id *)b;
    return x < y ? -1 : (x > y ? 1 : 0);
}

static enum ws_status list_handle(struct ws_server *s, struct ws_client *c, uint32_t serial,
                                  const struct ws_message *m)
{
    if (c->list_open) {
        struct ws_ticket t;
        enum ws_status st = ticket_reserve(c, &t);
        if (st != WS_OK)
            return st;
        return reply_commit(c, &t, serial, WS_ERR_LIMIT, 0);
    }
    bool all = m->u.list.all != 0;
    // On-screen windows, front to back; then, when all is set, the others by number.
    size_t on_screen = ws_scene_front_to_back(s->scene, NULL, 0);
    size_t off_screen = 0;
    if (all)
        for (size_t i = 0; i < WS_CLIENTS_MAX; i++) {
            const struct ws_client *oc = &s->clients[i];
            if (!oc->here || !oc->hello_done)
                continue;
            for (size_t k = 0; k < oc->wins_count; k++) {
                const struct ws_window *w = ws_scene_find(s->scene, oc->wins[k]);
                if (w != NULL && w->client == oc->id && !w->on_screen)
                    off_screen++;
            }
        }
    size_t count = on_screen + off_screen;
    if (count + 1 > WS_OUTBOX_MAX)
        return WS_ERR_NO_MEMORY; // nothing sent: the client may ask again for less
    // The bytes of every message are taken before one of them goes out.
    uint8_t **slots = malloc((count + 1) * sizeof *slots);
    if (slots == NULL)
        return WS_ERR_NO_MEMORY;
    enum ws_status st = WS_OK;
    for (size_t i = 0; i <= count; i++) {
        slots[i] = malloc(WS_TICKET_BYTES);
        if (slots[i] == NULL) {
            st = WS_ERR_NO_MEMORY;
            break;
        }
    }
    if (st == WS_OK) {
        const struct ws_window **order = NULL;
        if (on_screen > s->front_capacity) {
            const struct ws_window **grown = realloc(s->front, on_screen * sizeof *s->front);
            if (grown == NULL)
                st = WS_ERR_NO_MEMORY;
            else {
                s->front = grown;
                s->front_capacity = on_screen;
            }
        }
        if (st == WS_OK) {
            order = s->front;
            size_t n = ws_scene_front_to_back(s->scene, order, s->front_capacity);
            ws_window_id *rest = NULL;
            if (off_screen > 0) {
                rest = malloc(off_screen * sizeof *rest);
                if (rest == NULL)
                    st = WS_ERR_NO_MEMORY;
            }
            if (st == WS_OK) {
                size_t rest_count = 0;
                for (size_t i = 0; all && i < WS_CLIENTS_MAX; i++) {
                    const struct ws_client *oc = &s->clients[i];
                    if (!oc->here || !oc->hello_done)
                        continue;
                    for (size_t k = 0; k < oc->wins_count; k++) {
                        const struct ws_window *w = ws_scene_find(s->scene, oc->wins[k]);
                        if (w != NULL && w->client == oc->id && !w->on_screen)
                            rest[rest_count++] = w->id;
                    }
                }
                if (rest_count > 1)
                    qsort(rest, rest_count, sizeof *rest, wins_cmp);
                // Everything is known; the messages are built and none can fail now.
                struct ws_message reply;
                memset(&reply, 0, sizeof reply);
                reply.type = WS_MSG_REPLY;
                reply.serial = serial;
                reply.u.reply.status = WS_OK;
                reply.u.reply.value = (uint32_t)count;
                size_t length = ws_wire_encode(&reply, slots[0], WS_TICKET_BYTES);
                if (length == 0)
                    st = WS_ERR_NO_MEMORY;
                else {
                    struct ws_outbox *e = ring_tail(&c->out);
                    e->bytes = slots[0];
                    e->length = length;
                    e->serial = serial;
                    e->type = WS_MSG_REPLY;
                    e->kind = OUT_ANSWER;
                    e->key = 0;
                    e->ends_request = true;
                    e->list_end = false;
                    c->out.count++;
                    c->open_count++;
                }
                for (size_t i = 0; st == WS_OK && i < count; i++) {
                    const struct ws_window *w = NULL;
                    if (i < n)
                        w = order[i];
                    else
                        w = ws_scene_find(s->scene, rest[i - n]);
                    struct ws_message mi;
                    memset(&mi, 0, sizeof mi);
                    mi.type = WS_MSG_WINDOW_INFO;
                    mi.serial = serial;
                    fill_info(c, w, &mi.u.info);
                    length = ws_wire_encode(&mi, slots[i + 1], WS_TICKET_BYTES);
                    if (length == 0) {
                        st = WS_ERR_NO_MEMORY;
                        break;
                    }
                    struct ws_outbox *e = ring_tail(&c->out);
                    e->bytes = slots[i + 1];
                    e->length = length;
                    e->serial = serial;
                    e->type = WS_MSG_WINDOW_INFO;
                    e->kind = OUT_ANSWER;
                    e->key = 0;
                    e->ends_request = false;
                    e->list_end = i + 1 == count;
                    c->out.count++;
                    slots[i + 1] = NULL; // owned by the ring now
                }
            }
            free(rest);
        }
    }
    for (size_t i = 0; i <= count; i++)
        if (slots[i] != NULL)
            free(slots[i]);
    free(slots);
    if (st == WS_OK)
        c->list_open = true; // cleared when the last WINDOW_INFO is taken by `send`
    return st;
}

static enum ws_status add_surface_handle(struct ws_server *s, struct ws_client *c, uint32_t serial,
                                         const struct ws_message *m, uint64_t now)
{
    const struct ws_surface_info *info = &m->u.add_surface;
    if (surface_find(c, info->surface) != NULL || c->surfaces_count >= WS_SURFACES_MAX) {
        struct ws_ticket t;
        enum ws_status st = ticket_reserve(c, &t);
        if (st != WS_OK)
            return st;
        return reply_commit(c, &t, serial,
                            surface_find(c, info->surface) != NULL ? WS_ERR_INVALID : WS_ERR_LIMIT,
                            0);
    }
    struct ws_image image;
    memset(&image, 0, sizeof image);
    if (!s->host.map_surface(s->host.context, c->id, info, &image)) {
        struct ws_ticket t;
        enum ws_status st = ticket_reserve(c, &t);
        if (st != WS_OK)
            return st;
        return reply_commit(c, &t, serial, WS_ERR_INVALID, 0);
    }
    if (c->surfaces_count == c->surfaces_capacity) {
        size_t want = c->surfaces_capacity == 0 ? 8 : c->surfaces_capacity * 2;
        struct ws_surface_use *grown = realloc(c->surfaces, want * sizeof *c->surfaces);
        if (grown == NULL) {
            s->host.unmap_surface(s->host.context, c->id, info->surface);
            struct ws_ticket t;
            enum ws_status st = ticket_reserve(c, &t);
            if (st != WS_OK)
                return st;
            return reply_commit(c, &t, serial, WS_ERR_NO_MEMORY, 0);
        }
        c->surfaces = grown;
        c->surfaces_capacity = want;
    }
    size_t at = c->surfaces_count++;
    while (at > 0 && c->surfaces[at - 1].number > info->surface) {
        c->surfaces[at] = c->surfaces[at - 1];
        at--;
    }
    memset(&c->surfaces[at], 0, sizeof c->surfaces[at]);
    c->surfaces[at].number = info->surface;
    c->surfaces[at].width = info->width;
    c->surfaces[at].height = info->height;
    c->surfaces[at].row_bytes = (uint32_t)info->row_bytes;
    c->surfaces[at].pixels = image.pixels;
    c->surfaces[at].mapped = true;
    struct ws_ticket t;
    enum ws_status st = ticket_reserve(c, &t);
    if (st != WS_OK)
        return st;
    st = reply_commit(c, &t, serial, WS_OK, info->surface);
    if (st != WS_OK)
        return st;
    (void)now;
    return WS_OK;
}

static enum ws_status remove_surface_handle(struct ws_server *s, struct ws_client *c,
                                            uint32_t serial, const struct ws_message *m)
{
    struct ws_surface_use *row = surface_find(c, m->u.surface.surface);
    struct ws_ticket t;
    enum ws_status st = ticket_reserve(c, &t);
    if (st != WS_OK)
        return st;
    if (row == NULL || row->removed)
        return reply_commit(c, &t, serial, WS_ERR_NOT_FOUND, 0);
    row->removed = true;
    st = reply_commit(c, &t, serial, WS_OK, row->number);
    if (st != WS_OK)
        return st;
    surface_use_dropped(s, c, row);
    return WS_OK;
}

static enum ws_status set_cursor_handle(struct ws_server *s, struct ws_client *c, uint32_t serial,
                                        const struct ws_message *m, uint64_t now)
{
    const struct ws_cursor *want = &m->u.cursor;
    bool bad = false;
    if (want->shape == WS_CURSOR_SURFACE) {
        struct ws_surface_use *row = surface_find(c, want->surface);
        if (row == NULL || row->removed || want->scale < 1 || want->scale > 4 ||
            row->width % want->scale != 0 || row->height % want->scale != 0 ||
            want->hot_x >= (int32_t)(row->width / want->scale) ||
            want->hot_y >= (int32_t)(row->height / want->scale))
            bad = true;
    }
    struct ws_ticket t;
    enum ws_status st = ticket_reserve(c, &t);
    if (st != WS_OK)
        return st;
    if (bad)
        return reply_commit(c, &t, serial, WS_ERR_INVALID, 0);
    st = reply_commit(c, &t, serial, WS_OK, want->surface);
    if (st != WS_OK)
        return st;
    c->cursor_set = true;
    c->mine = *want;
    c->last_commit_serial = serial;
    cursor_apply(s, now);
    return WS_OK;
}

static enum ws_status key_window_handle(struct ws_server *s, struct ws_client *c, uint32_t serial,
                                        const struct ws_message *m)
{
    ws_window_id window = (ws_window_id)m->u.window.window;
    enum ws_status bad = WS_OK;
    if (window != 0) {
        const struct ws_window *w = ws_scene_find(s->scene, window);
        if (w == NULL)
            bad = WS_ERR_NOT_FOUND;
        else if (w->client != c->id)
            bad = WS_ERR_NOT_OWNER;
    }
    struct ws_ticket t;
    enum ws_status st = ticket_reserve(c, &t);
    if (st != WS_OK)
        return st;
    if (bad != WS_OK)
        return reply_commit(c, &t, serial, bad, 0);
    st = ws_router_set_key_window(s->router, c->id, window);
    if (st != WS_OK)
        return reply_commit(c, &t, serial, st, 0);
    return reply_commit(c, &t, serial, WS_OK, 0);
}

static enum ws_status activate_handle(struct ws_server *s, struct ws_client *c, uint32_t serial,
                                      const struct ws_message *m, uint64_t now)
{
    bool wants = m->u.activate.active != 0;
    struct ws_ticket t;
    enum ws_status st = ticket_reserve(c, &t);
    if (st != WS_OK)
        return st;
    if (!wants && ws_router_active(s->router) != c->id)
        return reply_commit(c, &t, serial, WS_OK, 0); // 0 from one that is not active: nothing
    st = ws_router_activate(s->router, wants ? c->id : 0, now);
    if (st != WS_OK)
        return reply_commit(c, &t, serial, st, 0);
    st = reply_commit(c, &t, serial, WS_OK, 0);
    if (st != WS_OK)
        return st;
    cursor_apply(s, now);
    pump_events(s);
    return WS_OK;
}

enum ws_status ws_server_receive(struct ws_server *server, ws_client_id client, const void *bytes,
                                 size_t length, uint64_t now)
{
    if (server == NULL || bytes == NULL)
        return WS_ERR_INVALID;
    struct ws_client *c = client_of(server, client);
    if (c == NULL)
        return WS_ERR_INVALID;
    struct ws_message m;
    enum ws_status st = ws_wire_decode(bytes, length, &m);
    if (st != WS_OK)
        return st; // no message: the caller disconnects the client
    if (m.type >= WS_MSG_WELCOME)
        return WS_ERR_INVALID; // a server's message from a client
    if (m.serial == 0)
        return WS_ERR_INVALID;
    if (m.type == WS_MSG_HELLO) {
        if (c->hello_done)
            return WS_ERR_INVALID; // a second HELLO
        return hello_handle(server, c, m.serial, &m, now);
    }
    if (!c->hello_done || c->refused)
        return WS_ERR_INVALID; // anything before the HELLO, or after a refused one
    if (c->open_count >= WS_SERVER_OPEN_REQUESTS_MAX)
        return WS_ERR_INVALID;
    switch (m.type) {
    case WS_MSG_CREATE_WINDOW:
        return create_handle(server, c, m.serial, now);
    case WS_MSG_RESTORE_WINDOW:
        return restore_handle(server, c, m.serial, &m, now);
    case WS_MSG_COMMIT:
        return commit_handle(server, c, m.serial, &m, now);
    case WS_MSG_QUERY_WINDOW:
        return query_handle(server, c, m.serial, &m);
    case WS_MSG_LIST_WINDOWS:
        return list_handle(server, c, m.serial, &m);
    case WS_MSG_ADD_SURFACE:
        return add_surface_handle(server, c, m.serial, &m, now);
    case WS_MSG_REMOVE_SURFACE:
        return remove_surface_handle(server, c, m.serial, &m);
    case WS_MSG_SET_CURSOR:
        return set_cursor_handle(server, c, m.serial, &m, now);
    case WS_MSG_SET_KEY_WINDOW:
        return key_window_handle(server, c, m.serial, &m);
    case WS_MSG_ACTIVATE:
        return activate_handle(server, c, m.serial, &m, now);
    default:
        return WS_ERR_INVALID; // LIST_DISPLAYS is handled here too when its message exists
    }
}

// ---- the host's side ----

// Drains the client's queues through the host's `send`: the outbox first, then the events.
// An answer is "open" until `send` has taken it; the count falls only here.
void ws_server_writable(struct ws_server *server, ws_client_id client)
{
    if (server == NULL)
        return;
    struct ws_client *c = client_of(server, client);
    if (c == NULL)
        return;
    // A refused HELLO owes its REPLY before any HELLO stands; only events wait for one.
    while (c->out.count > 0) {
        struct ws_outbox *e = ring_head(&c->out);
        enum ws_send_result r = server->host.send(server->host.context, client,
                                                  e->bytes != NULL ? e->bytes : e->inl, e->length);
        if (r == WS_SEND_FULL)
            return;
        if (r == WS_SEND_GONE) {
            disconnect_client(server, client, 0);
            return;
        }
        ring_pop(c, &c->out);
    }
    if (!c->hello_done)
        return;
    while (c->ev.count > 0) {
        struct ws_outbox *e = ring_head(&c->ev);
        enum ws_send_result r = server->host.send(server->host.context, client, e->inl, e->length);
        if (r == WS_SEND_FULL)
            return;
        if (r == WS_SEND_GONE) {
            disconnect_client(server, client, 0);
            return;
        }
        ring_pop(c, &c->ev);
    }
}

enum ws_status ws_server_input(struct ws_server *server, const struct ws_input *input)
{
    if (server == NULL || input == NULL)
        return WS_ERR_INVALID;
    switch (input->type) {
    case WS_INPUT_POINTER:
    case WS_INPUT_KEY:
    case WS_INPUT_BUTTON:
    case WS_INPUT_SCROLL:
        break;
    default:
        return WS_ERR_INVALID;
    }
    // The router only names targets; the view of the scene is built here, front to back.
    enum ws_status st = targets_build(server);
    if (st != WS_OK)
        return st;
    if (input->type == WS_INPUT_POINTER) {
        server->cursor_x = input->x;
        server->cursor_y = input->y;
        cursor_damage(server, input->time_ns);
    }
    st = ws_router_input(server->router, input, server->targets, server->targets_count);
    if (st != WS_OK)
        return st;
    pump_events(server);
    return WS_OK;
}

void ws_server_vsync(struct ws_server *server, uint32_t display, uint64_t vsync_ns, uint64_t shown)
{
    if (server == NULL || server->displays_count == 0)
        return;
    struct ws_display_state *d = NULL;
    for (size_t i = 0; i < server->displays_count; i++)
        if (server->displays[i].id == display) {
            d = &server->displays[i];
            break;
        }
    if (d == NULL)
        return;
    ws_pacer_vsync(&d->pacer, vsync_ns, vsync_ns);
    if (display == server->displays[0].id)
        presented_flush(server, shown != 0 ? shown : vsync_ns);
}

bool ws_server_wants_vsync(const struct ws_server *server, uint32_t display)
{
    if (server == NULL || server->displays_count == 0)
        return false;
    for (size_t i = 0; i < server->displays_count; i++)
        if (server->displays[i].id == display)
            return server->displays[i].pacer.target_vsync != 0;
    return false;
}

uint64_t ws_server_wake_time(const struct ws_server *server)
{
    if (server == NULL)
        return 0;
    uint64_t soonest = 0;
    for (size_t i = 0; i < server->displays_count; i++) {
        uint64_t w = ws_pacer_wake_time(&server->displays[i].pacer);
        if (w != 0 && (soonest == 0 || w < soonest))
            soonest = w;
    }
    return soonest;
}

enum ws_status ws_server_compose(struct ws_server *server, uint64_t now)
{
    if (server == NULL)
        return WS_ERR_INVALID;
    enum ws_status first_bad = WS_OK;
    for (size_t i = 0; i < server->displays_count; i++) {
        struct ws_display_state *d = &server->displays[i];
        uint64_t target = ws_pacer_begin(&d->pacer, now);
        if (target == 0)
            continue;
        enum ws_status st = compose_one(server, d, target, now);
        if (st != WS_OK && first_bad == WS_OK)
            first_bad = st;
    }
    return first_bad;
}

// ---- presented, and one display drawn ----

// A commit's record is paid when its changes are on the glass: one PRESENTED with the time.
static void presented_flush(struct ws_server *s, uint64_t shown)
{
    for (size_t i = 0; i < WS_CLIENTS_MAX; i++) {
        struct ws_client *c = &s->clients[i];
        if (!c->here || c->presented_count == 0)
            continue;
        while (c->presented_count > 0) {
            struct ws_presented *p = &c->presented[c->presented_head];
            if (p->applied_at > shown)
                break; // applied after this frame began; waits for a later one
            struct ws_message m;
            memset(&m, 0, sizeof m);
            m.type = WS_MSG_PRESENTED;
            m.u.presented.commit_serial = p->serial;
            m.u.presented.time_ns = shown;
            enum ws_status st = notice_push(c, WS_MSG_PRESENTED, OUT_PLAIN, 0, &m);
            if (st != WS_OK)
                return; // the outbox is full; it is tried again at the next frame
            c->presented_head = (c->presented_head + 1) % c->presented_capacity;
            c->presented_count--;
        }
    }
}

// The layers of one window: its contents stretched to its bounds, then the shadow's.
static size_t window_layers(struct ws_server *s, struct ws_display_state *d,
                            const struct ws_window *w, struct ws_layer *out, size_t room)
{
    if (room < 1 + WS_SHADOW_LAYERS)
        return 0;
    size_t n = 0;
    struct ws_layer *l = &out[n++];
    l->bounds = w->bounds;
    l->alpha = w->alpha;
    l->image.pixels = NULL;
    l->opaque = false; // the contents blend with their own per-pixel alpha
    if (w->surface != 0) {
        struct ws_client *c = client_of(s, w->client);
        struct ws_surface_use *row = c ? surface_find(c, w->surface) : NULL;
        if (row != NULL && row->mapped && !row->removed) {
            // the mapped memory is the surface at its declared pixel size (ws_server.h:
            // the host checks that it holds height * row_bytes); the stretch to the
            // window's bounds is the compositor's job
            l->image.width = (uint32_t)row->width;
            l->image.height = (uint32_t)row->height;
            l->image.row_bytes = (uint32_t)(row->width * 4);
            l->image.pixels = row->pixels;
        }
        else if (row != NULL) {
            row->win_readers++;
        }
        if (row != NULL && l->image.pixels != NULL)
            row->win_readers++;
    }
    if (w->flags & WS_WINDOW_SHADOW) {
        n += ws_shadow_layers(&d->shadow, w->bounds, w->alpha, &out[n]);
    }
    return n;
}

// Draws one display if its time has come. The damage is the display's own `owed`, cut to the
// display; a failed composition keeps it all.
static enum ws_status compose_one(struct ws_server *s, struct ws_display_state *d, uint64_t target,
                                  uint64_t now)
{
    (void)now;
    if (d->owed_all) {
        ws_region_clear(&d->owed);
        d->owed_all = false;
        if (ws_region_add(&d->owed, d->bounds) != WS_OK ||
            ws_region_add(&s->part, d->bounds) != WS_OK) {
            d->owed_all = true; // the whole display stays owed
            return WS_ERR_NO_MEMORY;
        }
    }
    else {
        for (size_t i = 0; i < d->owed.count; i++) {
            struct ws_rect cut = ws_rect_intersect(d->owed.rects[i], d->bounds);
            if (ws_rect_empty(cut))
                continue;
            ws_region_add(&s->part, cut);
        }
    }
    if (s->part.count == 0) {
        // Nothing is owed, but the pacer promised a frame: the refresh goes on record.
        s->host.end_frame(s->host.context, d->id, target, &s->part);
        ws_region_clear(&s->part);
        return WS_OK;
    }
    struct ws_image target_image;
    uint32_t age = 0;
    if (!s->host.begin_frame(s->host.context, d->id, &target_image, &age)) {
        ws_region_clear(&s->part);
        return WS_OK; // no buffer free: tried again at the next refresh
    }
    size_t n = ws_scene_front_to_back(s->scene, NULL, 0);
    if (grow_front(s, n) != WS_OK) {
        s->host.end_frame(s->host.context, d->id, 0, &s->part);
        ws_region_clear(&s->part);
        return WS_ERR_NO_MEMORY;
    }
    n = ws_scene_front_to_back(s->scene, s->front, s->front_capacity);
    enum ws_status st = WS_OK;
    size_t layer_room = (1 + WS_SHADOW_LAYERS) * n + 1;
    if (layer_room > s->layers_capacity) {
        struct ws_layer *grown = realloc(s->layers, layer_room * sizeof *grown);
        if (grown == NULL) {
            s->host.end_frame(s->host.context, d->id, 0, &s->part);
            ws_region_clear(&s->part);
            return WS_ERR_NO_MEMORY;
        }
        s->layers = grown;
        s->layers_capacity = layer_room;
    }
    struct ws_layer *layers = s->layers;
    size_t layers_used = 0;
    for (size_t i = 0; i < n; i++) {
        const struct ws_window *w = s->front[i];
        if (!w->on_screen)
            continue;
        size_t got = window_layers(s, d, w, &layers[layers_used], layer_room - layers_used);
        if (got == 0)
            continue;
        layers_used += got;
    }
    // The cursor is the front-most layer (ws_composite.h: layers are given front to
    // back, so it comes first), when it is over this display.
    struct ws_rect cr = cursor_rect(s);
    if (!ws_rect_empty(cr) && !ws_rect_empty(ws_rect_intersect(cr, d->bounds)) &&
        layers_used < layer_room) {
        memmove(layers + 1, layers, layers_used * sizeof *layers);
        struct ws_layer *l = layers;
        layers_used++;
        l->bounds = cr;
        l->image = *arrow_image();
        l->alpha = 1.0f;
        l->opaque = false; // the arrow's own alpha shapes it
    }
    st = ws_composite(&target_image, d->bounds, d->scale, layers, layers_used, &s->part,
                      s->config.background, NULL);
    if (st != WS_OK) {
        s->host.end_frame(s->host.context, d->id, 0, &s->part);
        ws_region_clear(&s->part);
        return st; // the damage is kept: the next frame draws it all again
    }
    s->host.end_frame(s->host.context, d->id, target, &s->part);
    ws_region_clear(&s->part);
    return WS_OK;
}
