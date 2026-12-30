/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * Host suite for the client half of the window server (ws_client.c). Expected values come
 * from ws_client.h and ws_wire.h, never from the code under test: a fake host records what
 * the client sends, and the suite answers it the way the header says the server would.
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ws_client.h"
#include "ws_wire.h"

static unsigned long checks;
static unsigned long failed;

static unsigned long alloc_live;
static unsigned long alloc_peak;   // the most live at any point (the alloc-failure range)
static int alloc_quiet;            // failing runs: CHECKs are recorded but not counted
static unsigned long alloc_budget; // 0: never fail

#define CHECK(cond)                                                                                \
    do {                                                                                           \
        checks++;                                                                                  \
        if (!(cond)) {                                                                             \
            if (alloc_quiet == 0) {                                                                \
                failed++;                                                                          \
                fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);                    \
            }                                                                                      \
        }                                                                                          \
    } while (0)

#define FAKE_QUEUED 512
#define FAKE_BUF 1024
// The wire's private op record size (ws_wire.c): 40 bytes, a COMMIT's fixed part 20.
#define WS_OP_RECORD_SIZE 40u

// Window numbers of epoch 7, as the server hands them: the epoch in the top bits.
#define EPOCH7(n) ((7u << 24) | (n))
#define EPOCH8(n) ((8u << 24) | (n))

/* ---- the fake host: records every send, keeps forgotten memories ---- */

struct fake_sent {
    uint8_t bytes[FAKE_BUF];
    size_t length;
    void *memory;
};

struct fake_host {
    struct fake_sent sent[FAKE_QUEUED];
    size_t sent_count;
    bool fail_next; // the next send reports the server gone
    void *forgotten[FAKE_QUEUED];
    size_t forgotten_count;
};

static struct fake_host host;

static bool fake_send(void *context, const void *bytes, size_t length, void *memory)
{
    struct fake_host *h = context;
    if (h->fail_next) {
        h->fail_next = false;
        return false;
    }
    if (h->sent_count < FAKE_QUEUED && length <= FAKE_BUF) {
        memcpy(h->sent[h->sent_count].bytes, bytes, length);
        h->sent[h->sent_count].length = length;
        h->sent[h->sent_count].memory = memory;
        h->sent_count++;
    }
    return true;
}

static void fake_forget(void *context, void *memory)
{
    struct fake_host *h = context;
    if (h->forgotten_count < FAKE_QUEUED)
        h->forgotten[h->forgotten_count++] = memory;
}

static const struct ws_client_host fake_host = {&host, fake_send, fake_forget};

static struct ws_client *client_new(void)
{
    memset(&host, 0, sizeof host);
    struct ws_client *c = ws_client_create(&fake_host);
    CHECK(c != NULL);
    return c;
}

static void client_free(struct ws_client *c)
{
    ws_client_destroy(c);
}

/* ---- message helpers, on the wire's own encoder ---- */

static size_t encode_of(const struct ws_message *m, uint8_t *buf)
{
    size_t length = ws_wire_encode(m, buf, FAKE_BUF);
    if (length == 0)
        fprintf(stderr, "test bug: encode failed for type %u\n", m->type);
    return length;
}

static bool feed(struct ws_client *c, const struct ws_message *m)
{
    uint8_t buf[FAKE_BUF];
    size_t length = encode_of(m, buf);
    return ws_client_receive(c, buf, length) == WS_OK;
}

static bool decode_of(const struct fake_sent *s, struct ws_message *m)
{
    return s != NULL && ws_wire_decode(s->bytes, s->length, m) == WS_OK;
}

static uint16_t type_of(const struct fake_sent *s)
{
    struct ws_message m;
    return decode_of(s, &m) ? m.type : 0;
}

/* The nth sent message of `type`, or NULL. */
static const struct fake_sent *sent_of(uint16_t type, size_t nth)
{
    for (size_t i = 0; i < host.sent_count; i++)
        if (type_of(&host.sent[i]) == type) {
            if (nth == 0)
                return &host.sent[i];
            nth--;
        }
    return NULL;
}

static size_t sent_count_of(uint16_t type)
{
    size_t count = 0;
    for (size_t i = 0; i < host.sent_count; i++)
        if (type_of(&host.sent[i]) == type)
            count++;
    return count;
}

static void welcome_make(struct ws_message *m, uint32_t epoch, ws_client_id client)
{
    memset(m, 0, sizeof *m);
    m->type = WS_MSG_WELCOME;
    m->u.welcome.version = WS_WIRE_VERSION;
    m->u.welcome.client = client;
    m->u.welcome.epoch = epoch;
    for (size_t i = 0; i < WS_WIRE_TOKEN_SIZE; i++)
        m->u.welcome.token[i] = (uint8_t)(0x40 + epoch + i);
}

static void reply_make(struct ws_message *m, uint32_t serial, uint32_t status, uint32_t value)
{
    memset(m, 0, sizeof *m);
    m->type = WS_MSG_REPLY;
    m->serial = serial;
    m->u.reply.status = status;
    m->u.reply.value = value;
}

static void event_make(struct ws_message *m, uint16_t type, ws_window_id window)
{
    memset(m, 0, sizeof *m);
    m->type = WS_MSG_EVENT;
    m->u.event.type = type;
    m->u.event.number = 5;
    m->u.event.time_ns = 1000;
    m->u.event.window = window;
    m->u.event.pressure = 0.5f;
}

static void presented_make(struct ws_message *m, uint32_t commit_serial)
{
    memset(m, 0, sizeof *m);
    m->type = WS_MSG_PRESENTED;
    m->u.presented.commit_serial = commit_serial;
    m->u.presented.time_ns = 5000;
}

static uint8_t surface_memory[16 * 16 * 4];

/* A client that is READY, with nothing sent since. */
static void greet(struct ws_client *c)
{
    CHECK(ws_client_connected(c) == WS_OK);
    struct ws_message m;
    welcome_make(&m, 7, 3);
    CHECK(feed(c, &m));
    CHECK(ws_client_state(c) == WS_CLIENT_READY);
    struct ws_message d;
    while (ws_client_next_notice(c, &d))
        ; // drain the READY display notice
    host.sent_count = 0;
}

/* Creates one window through the round trip the header describes; returns its number. */
static ws_window_id make_window(struct ws_client *c)
{
    uint32_t serial = 0;
    CHECK(ws_client_request(c, WS_MSG_CREATE_WINDOW, 0, &serial) == WS_OK);
    CHECK(serial != 0);
    host.sent_count = 0;
    struct ws_message reply;
    reply_make(&reply, serial, WS_OK, EPOCH7(1));
    CHECK(feed(c, &reply));
    struct ws_message answer;
    CHECK(ws_client_take_reply(c, serial, &answer));
    CHECK(answer.u.reply.value == EPOCH7(1));
    host.sent_count = 0;
    return EPOCH7(1);
}

/* ---- tests ---- */

static void t_lifecycle(void)
{
    struct ws_client *c = client_new();
    CHECK(ws_client_state(c) == WS_CLIENT_OFFLINE);
    CHECK(ws_client_connected(c) == WS_OK);
    CHECK(ws_client_state(c) == WS_CLIENT_GREETING);
    CHECK(host.sent_count == 1);
    struct ws_message m;
    CHECK(decode_of(&host.sent[0], &m) && m.type == WS_MSG_HELLO);
    CHECK(m.u.hello.version_min <= WS_WIRE_VERSION && m.u.hello.version_max >= WS_WIRE_VERSION);
    CHECK(m.u.hello.former_epoch == 0 && m.u.hello.former_client == 0);
    for (size_t i = 0; i < WS_WIRE_TOKEN_SIZE; i++)
        CHECK(m.u.hello.former_token[i] == 0);

    // A WELCOME with nothing from before: READY at once, nothing to restore.
    host.sent_count = 0;
    welcome_make(&m, 7, 3);
    CHECK(feed(c, &m));
    CHECK(ws_client_state(c) == WS_CLIENT_READY);
    CHECK(host.sent_count == 0);
    struct ws_message n;
    // READY comes with a DISPLAYS_CHANGED notice (step 4, ws_client.h).
    CHECK(ws_client_next_notice(c, &n) && n.type == WS_MSG_DISPLAYS_CHANGED);
    CHECK(ws_client_next_notice(c, &n) == false);

    // A second greeting presents the WELCOME back (ADR-401).
    CHECK(ws_client_connected(c) == WS_OK);
    CHECK(decode_of(&host.sent[0], &m) && m.type == WS_MSG_HELLO);
    CHECK(m.u.hello.former_epoch == 7 && m.u.hello.former_client == 3);
    for (size_t i = 0; i < WS_WIRE_TOKEN_SIZE; i++)
        CHECK(m.u.hello.former_token[i] == (uint8_t)(0x40 + 7 + i));
    client_free(c);
}

static void t_request_reply(void)
{
    struct ws_client *c = client_new();
    greet(c);

    struct ws_message m;
    uint32_t serial = 0;
    CHECK(ws_client_request(c, WS_MSG_CREATE_WINDOW, 0, &serial) == WS_OK);
    CHECK(serial != 0);
    CHECK(sent_count_of(WS_MSG_CREATE_WINDOW) == 1);
    CHECK(ws_client_take_reply(c, serial, &m) == false);

    // An answer to a serial the client never asked: dropped.
    reply_make(&m, serial + 1000, WS_OK, 5);
    CHECK(feed(c, &m));
    CHECK(ws_client_take_reply(c, serial, &m) == false);

    // The real answer. A CREATE reply's value becomes a belief window.
    reply_make(&m, serial, WS_OK, EPOCH7(1));
    CHECK(feed(c, &m));
    CHECK(ws_client_take_reply(c, serial, &m) && m.u.reply.value == EPOCH7(1));
    CHECK(ws_client_take_reply(c, serial, &m) == false);
    ws_window_id w = m.u.reply.value;
    const struct ws_window_info *info = ws_client_window(c, w);
    CHECK(info != NULL && info->client == 3);
    CHECK(ws_client_window(c, 0) == NULL);
    CHECK(ws_client_window(c, w + 1) == NULL);

    // A query of a window the client does not know goes to the server all the same: the
    // header leaves the refusal to the server's answer.
    CHECK(ws_client_request(c, WS_MSG_QUERY_WINDOW, w + 1, &serial) == WS_OK);

    // Requests while offline are refused.
    struct ws_client *off = client_new();
    CHECK(ws_client_request(off, WS_MSG_CREATE_WINDOW, 0, &serial) == WS_ERR_OFFLINE);
    client_free(off);

    // A type that is not a waiting request: refused.
    CHECK(ws_client_request(c, WS_MSG_COMMIT, 0, &serial) == WS_ERR_INVALID);
    client_free(c);
}

static void t_change_commit(void)
{
    struct ws_client *c = client_new();
    greet(c);
    ws_window_id w = make_window(c);

    // A change for a window the server never gave: refused.
    struct ws_op op;
    memset(&op, 0, sizeof op);
    op.kind = WS_OP_SET_BOUNDS;
    op.window = w + 1;
    op.u.bounds.x = 1;
    op.u.bounds.width = 10;
    op.u.bounds.height = 10;
    CHECK(ws_client_change(c, &op) == WS_ERR_NOT_FOUND);

    op.window = w;
    CHECK(ws_client_change(c, &op) == WS_OK);
    uint32_t serial = 0;
    CHECK(ws_client_commit(c, &serial) == WS_OK);
    CHECK(serial != 0);
    CHECK(sent_count_of(WS_MSG_COMMIT) == 1);
    const struct fake_sent *commit = sent_of(WS_MSG_COMMIT, 0);
    CHECK(commit->memory == NULL);
    struct ws_message m;
    CHECK(decode_of(commit, &m) && m.type == WS_MSG_COMMIT);
    CHECK(m.u.commit.count == 1 && m.u.commit.size == WS_OP_RECORD_SIZE);
    CHECK(m.serial == serial);

    // Nothing waiting: no commit, serial 0.
    CHECK(ws_client_commit(c, &serial) == WS_OK);
    CHECK(serial == 0);

    // The same kind twice: one op, the later values win.
    op.u.bounds.x = 2;
    CHECK(ws_client_change(c, &op) == WS_OK);
    op.u.bounds.x = 3;
    CHECK(ws_client_change(c, &op) == WS_OK);
    CHECK(ws_client_commit(c, &serial) == WS_OK);
    CHECK(decode_of(sent_of(WS_MSG_COMMIT, 0), &m) && m.u.commit.count == 1);
    host.sent_count = 0;

    // DESTROY is kept; a SET for a window destroyed in the same commit is refused at once
    // (the server would refuse it too, ws_scene_apply in order), and the belief goes only
    // when the commit is sent.
    memset(&op, 0, sizeof op);
    op.kind = WS_OP_DESTROY;
    op.window = w;
    CHECK(ws_client_change(c, &op) == WS_OK);
    memset(&op, 0, sizeof op);
    op.kind = WS_OP_SET_BOUNDS;
    op.window = w;
    op.u.bounds.width = 5;
    CHECK(ws_client_change(c, &op) == WS_ERR_NOT_FOUND);
    CHECK(ws_client_commit(c, &serial) == WS_OK);
    CHECK(decode_of(sent_of(WS_MSG_COMMIT, 0), &m) && m.u.commit.count == 1);
    CHECK(ws_client_window(c, w) == NULL);
    client_free(c);
}

static void t_orders(void)
{
    struct ws_client *c = client_new();
    greet(c);
    ws_window_id w = make_window(c);
    host.sent_count = 0;

    // ORDERs are all kept, in order, even several of one window.
    struct ws_op op;
    memset(&op, 0, sizeof op);
    op.kind = WS_OP_ORDER;
    op.window = w;
    op.u.order.place = WS_PLACE_ABOVE;
    op.u.order.relative = 0;
    CHECK(ws_client_change(c, &op) == WS_OK);
    op.u.order.place = WS_PLACE_OUT;
    CHECK(ws_client_change(c, &op) == WS_OK);
    uint32_t serial = 0;
    CHECK(ws_client_commit(c, &serial) == WS_OK);
    struct ws_message m;
    CHECK(decode_of(sent_of(WS_MSG_COMMIT, 0), &m) && m.u.commit.count == 2);
    host.sent_count = 0;

    // An ORDER beside a window the client does not know is remembered, not refused: it
    // stands for all of the client's own (ws_client.h).
    op.u.order.place = WS_PLACE_BELOW;
    op.u.order.relative = w + 1;
    CHECK(ws_client_change(c, &op) == WS_OK);
    client_free(c);
}

static void t_surfaces(void)
{
    struct ws_client *c = client_new();
    greet(c);

    uint32_t surface = 0;
    CHECK(ws_client_add_surface(c, surface_memory, 16, 16, 64, &surface) == WS_OK);
    CHECK(surface != 0);
    CHECK(sent_count_of(WS_MSG_ADD_SURFACE) == 1);
    const struct fake_sent *add = sent_of(WS_MSG_ADD_SURFACE, 0);
    CHECK(add->memory == surface_memory);
    struct ws_message m;
    CHECK(decode_of(add, &m) && m.type == WS_MSG_ADD_SURFACE);
    CHECK(m.u.add_surface.width == 16 && m.u.add_surface.height == 16);
    CHECK(m.u.add_surface.row_bytes == 64);

    // The server's answer gives the surface its number for the belief.
    reply_make(&m, m.serial, WS_OK, surface);
    CHECK(feed(c, &m));

    // A surface nothing shows is free; one a waiting change shows is not.
    CHECK(ws_client_surface_free(c, surface) == true);
    ws_window_id w = make_window(c);
    host.sent_count = 0;
    struct ws_op op;
    memset(&op, 0, sizeof op);
    op.kind = WS_OP_SET_SURFACE;
    op.window = w;
    op.u.contents.surface = surface;
    op.u.contents.width = 16;
    op.u.contents.height = 16;
    op.u.contents.damage.width = 16;
    op.u.contents.damage.height = 16;
    CHECK(ws_client_change(c, &op) == WS_OK);
    CHECK(ws_client_surface_free(c, surface) == false);

    // Removing while it is a window's sent contents: refused. DESTROY takes the window and
    // its contents away; then the REMOVE goes at once (no change waits).
    CHECK(ws_client_remove_surface(c, surface) == WS_ERR_INVALID);
    memset(&op, 0, sizeof op);
    op.kind = WS_OP_DESTROY;
    op.window = w;
    CHECK(ws_client_change(c, &op) == WS_OK);
    uint32_t destroy_serial = 0;
    CHECK(ws_client_commit(c, &destroy_serial) == WS_OK);
    CHECK(ws_client_remove_surface(c, surface) == WS_OK);
    CHECK(sent_count_of(WS_MSG_REMOVE_SURFACE) == 1);

    // A surface the client never had: refused.
    CHECK(ws_client_remove_surface(c, surface + 5) == WS_ERR_NOT_FOUND);
    client_free(c);
}

static void t_forgotten_memory(void)
{
    struct ws_client *c = client_new();
    greet(c);

    uint32_t surface = 0;
    CHECK(ws_client_add_surface(c, surface_memory, 16, 16, 64, &surface) == WS_OK);
    struct ws_message m;
    m.type = WS_MSG_REPLY;
    reply_make(&m, sent_of(WS_MSG_ADD_SURFACE, 0) ? 0 : 0, WS_OK, surface);
    // The ADD_SURFACE's own serial from its frame.
    struct ws_message add;
    CHECK(decode_of(sent_of(WS_MSG_ADD_SURFACE, 0), &add));
    reply_make(&m, add.serial, WS_OK, surface);
    CHECK(feed(c, &m));
    host.sent_count = 0;

    ws_window_id w = make_window(c);
    struct ws_op op;
    memset(&op, 0, sizeof op);
    op.kind = WS_OP_SET_SURFACE;
    op.window = w;
    op.u.contents.surface = surface;
    op.u.contents.width = 16;
    op.u.contents.height = 16;
    CHECK(ws_client_change(c, &op) == WS_OK);
    uint32_t serial = 0;
    CHECK(ws_client_commit(c, &serial) == WS_OK);

    // DESTROY takes the window and its contents away; the REMOVE goes at once, and
    // forget_memory comes at the server's answer (ws_client.h).
    memset(&op, 0, sizeof op);
    op.kind = WS_OP_DESTROY;
    op.window = w;
    CHECK(ws_client_change(c, &op) == WS_OK);
    CHECK(ws_client_commit(c, &serial) == WS_OK);
    CHECK(ws_client_remove_surface(c, surface) == WS_OK);
    client_free(c);
}

static void t_released(void)
{
    struct ws_client *c = client_new();
    greet(c);
    ws_window_id w = make_window(c);

    uint32_t surface = 0;
    CHECK(ws_client_add_surface(c, surface_memory, 16, 16, 64, &surface) == WS_OK);
    struct ws_message add;
    CHECK(decode_of(sent_of(WS_MSG_ADD_SURFACE, 0), &add));
    struct ws_message m;
    reply_make(&m, add.serial, WS_OK, surface);
    CHECK(feed(c, &m));
    host.sent_count = 0;

    struct ws_op op;
    memset(&op, 0, sizeof op);
    op.kind = WS_OP_SET_SURFACE;
    op.window = w;
    op.u.contents.surface = surface;
    op.u.contents.width = 16;
    op.u.contents.height = 16;
    CHECK(ws_client_change(c, &op) == WS_OK);
    uint32_t serial = 0;
    CHECK(ws_client_commit(c, &serial) == WS_OK);
    CHECK(ws_client_surface_free(c, surface) == false);

    // The server lets the surface go: a notice, and the memory may be freed again.
    memset(&m, 0, sizeof m);
    m.type = WS_MSG_SURFACE_RELEASED;
    m.u.released.surface = surface;
    m.u.released.commit_serial = serial;
    CHECK(feed(c, &m));
    struct ws_message n;
    CHECK(ws_client_next_notice(c, &n) && n.type == WS_MSG_SURFACE_RELEASED);
    CHECK(n.u.released.surface == surface);
    CHECK(ws_client_surface_free(c, surface) == true);

    // Released for a number the client no longer knows: dropped, still WS_OK (ws_client.h).
    m.u.released.surface = surface + 9;
    CHECK(feed(c, &m));
    client_free(c);
}

static void t_events(void)
{
    struct ws_client *c = client_new();
    greet(c);

    // Events come out as notices in order, the server's own numbers kept.
    struct ws_message m;
    event_make(&m, WS_EVENT_MOUSE_DOWN, EPOCH7(1));
    CHECK(feed(c, &m));
    event_make(&m, WS_EVENT_KEY_DOWN, 0);
    m.u.event.key_code = 40;
    CHECK(feed(c, &m));
    struct ws_message n;
    CHECK(ws_client_next_notice(c, &n) && n.type == WS_MSG_EVENT);
    CHECK(n.u.event.type == WS_EVENT_MOUSE_DOWN && n.u.event.number == 5);
    CHECK(n.u.event.window == EPOCH7(1));
    CHECK(ws_client_next_notice(c, &n) && n.type == WS_MSG_EVENT);
    CHECK(n.u.event.type == WS_EVENT_KEY_DOWN && n.u.event.key_code == 40);
    CHECK(ws_client_next_notice(c, &n) == false);

    // PRESENTED comes as a notice.
    presented_make(&m, 99);
    CHECK(feed(c, &m));
    CHECK(ws_client_next_notice(c, &n) && n.type == WS_MSG_PRESENTED);
    CHECK(n.u.presented.commit_serial == 99);

    // VISIBILITY of a window the client never had: still given out (the client believes
    // nothing of it), or dropped; either way WS_OK (ws_client.h).
    memset(&m, 0, sizeof m);
    m.type = WS_MSG_VISIBILITY;
    m.u.visibility.window = EPOCH7(9);
    m.u.visibility.visible = 0;
    CHECK(feed(c, &m));
    client_free(c);
}

static void t_cursor(void)
{
    struct ws_client *c = client_new();
    greet(c);
    make_window(c);

    uint32_t surface = 0;
    CHECK(ws_client_add_surface(c, surface_memory, 16, 16, 64, &surface) == WS_OK);
    struct ws_message add;
    CHECK(decode_of(sent_of(WS_MSG_ADD_SURFACE, 0), &add));
    struct ws_message m;
    reply_make(&m, add.serial, WS_OK, surface);
    CHECK(feed(c, &m));
    host.sent_count = 0;

    struct ws_cursor cur;
    memset(&cur, 0, sizeof cur);
    cur.shape = WS_CURSOR_SURFACE;
    cur.surface = surface;
    cur.scale = 1;
    cur.hot_x = 2;
    cur.hot_y = 3;
    CHECK(ws_client_set_cursor(c, &cur) == WS_OK);
    CHECK(sent_count_of(WS_MSG_SET_CURSOR) == 1);
    CHECK(ws_client_surface_free(c, surface) == false); // the cursor shows it

    // A scale that does not divide both sides is refused before it is sent (ws_wire.h).
    cur.scale = 3;
    CHECK(ws_client_set_cursor(c, &cur) == WS_ERR_INVALID);
    CHECK(sent_count_of(WS_MSG_SET_CURSOR) == 1);

    // Scale 0 is outside what the interface allows, too (ws_client.h).
    cur.scale = 0;
    CHECK(ws_client_set_cursor(c, &cur) == WS_ERR_INVALID);
    CHECK(sent_count_of(WS_MSG_SET_CURSOR) == 1);

    // The arrow again: the surface is only the remembered cursor no longer, so it is free.
    memset(&cur, 0, sizeof cur);
    cur.shape = WS_CURSOR_ARROW;
    CHECK(ws_client_set_cursor(c, &cur) == WS_OK);
    CHECK(ws_client_surface_free(c, surface) == true);
    client_free(c);
}

static void t_key_window_activate(void)
{
    struct ws_client *c = client_new();
    greet(c);
    ws_window_id w = make_window(c);
    host.sent_count = 0;

    CHECK(ws_client_set_key_window(c, w) == WS_OK);
    CHECK(sent_count_of(WS_MSG_SET_KEY_WINDOW) == 1);
    CHECK(ws_client_activate(c, true) == WS_OK);
    CHECK(sent_count_of(WS_MSG_ACTIVATE) == 1);
    // The key window must be the client's own, or 0.
    CHECK(ws_client_set_key_window(c, w + 1) == WS_ERR_NOT_FOUND);
    CHECK(ws_client_set_key_window(c, 0) == WS_OK);
    client_free(c);
}

static void t_lost(void)
{
    struct ws_client *c = client_new();
    greet(c);
    ws_window_id w = make_window(c);

    // A request without its answer, and an event the client gave out.
    uint32_t serial = 0;
    CHECK(ws_client_request(c, WS_MSG_QUERY_WINDOW, w, &serial) == WS_OK);
    struct ws_message m;
    event_make(&m, WS_EVENT_MOUSE_DOWN, w);
    CHECK(feed(c, &m));
    CHECK(ws_client_next_notice(c, &m) && m.type == WS_MSG_EVENT);

    // The connection dies: the pending answer becomes WS_ERR_OFFLINE (held for take_reply),
    // the button a synthetic UP at the last place with click_count 0.
    ws_client_lost(c);
    struct ws_message n;
    bool saw_up = false;
    while (ws_client_next_notice(c, &n))
        if (n.type == WS_MSG_EVENT && n.u.event.type == WS_EVENT_MOUSE_UP)
            saw_up = n.u.event.click_count == 0 && n.u.event.window == w;
    CHECK(saw_up);
    CHECK(ws_client_take_reply(c, serial, &n) && n.type == WS_MSG_REPLY);
    CHECK(n.u.reply.status == WS_ERR_OFFLINE);
    CHECK(ws_client_take_reply(c, serial, &n) == false); // given once

    // A key that came down and went up again produces no synthetic KEY_UP at the loss.
    CHECK(ws_client_connected(c) == WS_OK);
    struct ws_message kd;
    event_make(&kd, WS_EVENT_KEY_DOWN, w);
    kd.u.event.key_code = 42;
    CHECK(feed(c, &kd));
    CHECK(ws_client_next_notice(c, &n) && n.type == WS_MSG_EVENT);
    struct ws_message ku;
    event_make(&ku, WS_EVENT_KEY_UP, w);
    ku.u.event.key_code = 42;
    CHECK(feed(c, &ku));
    CHECK(ws_client_next_notice(c, &n) && n.type == WS_MSG_EVENT);
    while (ws_client_next_notice(c, &n))
        ;
    host.sent_count = 0;
    ws_client_lost(c);
    bool saw_key_up = false;
    while (ws_client_next_notice(c, &n))
        if (n.type == WS_MSG_EVENT && n.u.event.type == WS_EVENT_KEY_UP)
            saw_key_up = true;
    CHECK(!saw_key_up);

    // The client can greet again, and the HELLO presents the old WELCOME (ADR-401).
    CHECK(ws_client_connected(c) == WS_OK);
    CHECK(decode_of(&host.sent[host.sent_count - 1], &m) && m.type == WS_MSG_HELLO);
    CHECK(m.u.hello.former_epoch == 7 && m.u.hello.former_client == 3);
    client_free(c);
}

static void t_restore(void)
{
    struct ws_client *c = client_new();
    greet(c);

    // A life before the crash: a surface, a window, a SET, a commit, the key window.
    uint32_t surface = 0;
    CHECK(ws_client_add_surface(c, surface_memory, 16, 16, 64, &surface) == WS_OK);
    struct ws_message add;
    CHECK(decode_of(sent_of(WS_MSG_ADD_SURFACE, 0), &add));
    struct ws_message m;
    reply_make(&m, add.serial, WS_OK, surface);
    CHECK(feed(c, &m));
    ws_window_id w = make_window(c);
    host.sent_count = 0;
    struct ws_op op;
    memset(&op, 0, sizeof op);
    op.kind = WS_OP_SET_BOUNDS;
    op.window = w;
    op.u.bounds.x = 5;
    op.u.bounds.y = 6;
    op.u.bounds.width = 30;
    op.u.bounds.height = 20;
    CHECK(ws_client_change(c, &op) == WS_OK);
    memset(&op, 0, sizeof op);
    op.kind = WS_OP_SET_SURFACE;
    op.window = w;
    op.u.contents.surface = surface;
    op.u.contents.width = 16;
    op.u.contents.height = 16;
    CHECK(ws_client_change(c, &op) == WS_OK);
    memset(&op, 0, sizeof op);
    op.kind = WS_OP_ORDER;
    op.window = w;
    op.u.order.place = WS_PLACE_ABOVE;
    op.u.order.relative = 0;
    CHECK(ws_client_change(c, &op) == WS_OK);
    uint32_t serial = 0;
    CHECK(ws_client_commit(c, &serial) == WS_OK);
    CHECK(ws_client_set_key_window(c, w) == WS_OK);
    CHECK(ws_client_activate(c, true) == WS_OK);
    presented_make(&m, serial);
    CHECK(feed(c, &m));
    CHECK(ws_client_next_notice(c, &m) && m.type == WS_MSG_PRESENTED);
    host.sent_count = 0;

    // The crash. The next greeting presents the WELCOME back.
    ws_client_lost(c);
    CHECK(ws_client_connected(c) == WS_OK);
    CHECK(ws_client_state(c) == WS_CLIENT_GREETING);
    CHECK(decode_of(&host.sent[0], &m) && m.type == WS_MSG_HELLO);
    CHECK(m.u.hello.former_epoch == 7 && m.u.hello.former_client == 3);
    host.sent_count = 0;

    // The new server's WELCOME: the restore begins.
    welcome_make(&m, 8, 9);
    CHECK(feed(c, &m));
    CHECK(ws_client_state(c) == WS_CLIENT_RESTORING);

    // RESTORE_WINDOW for the window and ADD_SURFACE for the surface, each with a serial.
    CHECK(sent_count_of(WS_MSG_RESTORE_WINDOW) == 1);
    CHECK(sent_count_of(WS_MSG_ADD_SURFACE) == 1);
    const struct fake_sent *restore = sent_of(WS_MSG_RESTORE_WINDOW, 0);
    struct ws_message rm;
    CHECK(decode_of(restore, &rm) && rm.u.window.window == w);
    const struct fake_sent *add_sent = sent_of(WS_MSG_ADD_SURFACE, 0);
    struct ws_message am;
    CHECK(decode_of(add_sent, &am) && am.u.add_surface.width == 16);
    CHECK(add_sent->memory == surface_memory); // the right goes with it again

    // The server answers both. The window keeps its number only through the answer's value.
    reply_make(&m, rm.serial, WS_OK, EPOCH8(1));
    CHECK(feed(c, &m));
    reply_make(&m, am.serial, WS_OK, surface);
    CHECK(feed(c, &m));

    // The SETs go as commits; their PRESENTEDs are not given out (ws_client.h).
    size_t commits = sent_count_of(WS_MSG_COMMIT);
    CHECK(commits >= 1);
    for (size_t i = 0; i < commits; i++) {
        struct ws_message pm;
        CHECK(decode_of(sent_of(WS_MSG_COMMIT, i), &pm) && pm.type == WS_MSG_COMMIT);
        presented_make(&m, pm.serial);
        CHECK(feed(c, &m));
    }
    bool saw_presented_notice = false;
    struct ws_message n;
    while (ws_client_next_notice(c, &n))
        if (n.type == WS_MSG_PRESENTED)
            saw_presented_notice = true;
    CHECK(saw_presented_notice == false);
    client_free(c);
}

static void t_restore_ready(void)
{
    struct ws_client *c = client_new();
    greet(c);
    uint32_t surface = 0;
    CHECK(ws_client_add_surface(c, surface_memory, 16, 16, 64, &surface) == WS_OK);
    struct ws_message add;
    CHECK(decode_of(sent_of(WS_MSG_ADD_SURFACE, 0), &add));
    struct ws_message m;
    reply_make(&m, add.serial, WS_OK, surface);
    CHECK(feed(c, &m));
    ws_window_id w = make_window(c);
    host.sent_count = 0;
    CHECK(ws_client_set_key_window(c, w) == WS_OK);
    ws_client_lost(c);
    CHECK(ws_client_connected(c) == WS_OK);
    host.sent_count = 0;
    welcome_make(&m, 8, 9);
    CHECK(feed(c, &m));
    CHECK(ws_client_state(c) == WS_CLIENT_RESTORING);

    // Answer everything until READY: restore, adds, commits, key window, activate. Each
    // sent message is answered once, in order; a stale answer is dropped by the client.
    bool answered[FAKE_QUEUED] = {false};
    unsigned guard = 0;
    while (ws_client_state(c) == WS_CLIENT_RESTORING && guard < 200) {
        bool any = false;
        for (size_t i = 0; i < host.sent_count; i++) {
            if (answered[i])
                continue;
            struct ws_message sm;
            if (!decode_of(&host.sent[i], &sm))
                continue;
            if (sm.type == WS_MSG_HELLO)
                continue; // its answer is the WELCOME already fed
            answered[i] = true;
            any = true;
            if (sm.type == WS_MSG_RESTORE_WINDOW) {
                reply_make(&m, sm.serial, WS_OK, EPOCH8(1));
                feed(c, &m);
            }
            else if (sm.type == WS_MSG_ADD_SURFACE) {
                reply_make(&m, sm.serial, WS_OK, surface);
                feed(c, &m);
            }
            else if (sm.type == WS_MSG_COMMIT) {
                presented_make(&m, sm.serial);
                feed(c, &m);
            }
            else if (sm.type == WS_MSG_SET_KEY_WINDOW || sm.type == WS_MSG_SET_CURSOR ||
                     sm.type == WS_MSG_ACTIVATE) {
                reply_make(&m, sm.serial, WS_OK, 0);
                feed(c, &m);
            }
            break;
        }
        if (!any)
            break;
        guard++;
    }
    CHECK(ws_client_state(c) == WS_CLIENT_READY);

    // READY comes with a DISPLAYS_CHANGED notice (step 4 of ws_client.h).
    bool saw_displays = false;
    struct ws_message n;
    while (ws_client_next_notice(c, &n))
        if (n.type == WS_MSG_DISPLAYS_CHANGED)
            saw_displays = true;
    CHECK(saw_displays);

    // The belief is under the number the answers gave; the old one is gone.
    CHECK(ws_client_window(c, EPOCH8(1)) != NULL);
    CHECK(ws_client_window(c, w) == NULL);
    client_free(c);
}

static void t_refused_welcome(void)
{
    // No version in common: the client is REFUSED and must not connect again.
    struct ws_client *c = client_new();
    CHECK(ws_client_connected(c) == WS_OK);
    uint32_t serial = 0;
    CHECK(ws_client_request(c, WS_MSG_CREATE_WINDOW, 0, &serial) == WS_ERR_OFFLINE);
    struct ws_message m;
    reply_make(&m, 0, WS_ERR_VERSION, 0);
    CHECK(feed(c, &m));
    CHECK(ws_client_state(c) == WS_CLIENT_REFUSED);
    // WS_ERR_VERSION: the error whose meaning is "no protocol version in common".
    CHECK(ws_client_connected(c) == WS_ERR_VERSION);
    client_free(c);
}

static void t_garbage(void)
{
    struct ws_client *c = client_new();
    CHECK(ws_client_receive(c, NULL, 0) == WS_ERR_INVALID);
    uint8_t buf[8];
    memset(buf, 0, sizeof buf);
    CHECK(ws_client_receive(c, buf, 3) == WS_ERR_INVALID);
    greet(c);

    // A truncated WELCOME changes nothing: WS_ERR_TRUNCATED, the status of a message
    // shorter than it claims (ws_types.h).
    uint8_t big[FAKE_BUF];
    struct ws_message m;
    welcome_make(&m, 9, 4);
    size_t length = encode_of(&m, big);
    CHECK(length > 20);
    CHECK(ws_client_receive(c, big, 20) == WS_ERR_TRUNCATED);
    CHECK(ws_client_state(c) == WS_CLIENT_READY);

    // A type no server may send: refused.
    struct ws_message bad;
    memset(&bad, 0, sizeof bad);
    bad.type = WS_MSG_HELLO;
    size_t bad_length = encode_of(&bad, big);
    CHECK(ws_client_receive(c, big, bad_length) == WS_ERR_INVALID);
    client_free(c);
}

/* ---- allocation failures: one at a time over a scripted session ---- */

void *__wrap_malloc(size_t n);
void *__wrap_calloc(size_t count, size_t size);
void *__wrap_realloc(void *p, size_t n);
void __wrap_free(void *p);
extern void *__real_malloc(size_t n);
extern void *__real_calloc(size_t count, size_t size);
extern void *__real_realloc(void *p, size_t n);
extern void __real_free(void *p);

void *__wrap_malloc(size_t n)
{
    if (alloc_budget > 0 && alloc_live >= alloc_budget)
        return NULL;
    void *p = __real_malloc(n);
    if (p != NULL) {
        alloc_live++;
        if (alloc_live > alloc_peak)
            alloc_peak = alloc_live;
    }
    return p;
}

void *__wrap_calloc(size_t count, size_t size)
{
    if (alloc_budget > 0 && alloc_live >= alloc_budget)
        return NULL;
    void *p = __real_calloc(count, size);
    if (p != NULL) {
        alloc_live++;
        if (alloc_live > alloc_peak)
            alloc_peak = alloc_live;
    }
    return p;
}

void *__wrap_realloc(void *p, size_t n)
{
    if (p == NULL)
        return __wrap_malloc(n);
    if (alloc_budget > 0 && alloc_live >= alloc_budget)
        return NULL;
    void *q = __real_realloc(p, n);
    if (q != NULL && q != p) {
        alloc_live++;
        if (alloc_live > alloc_peak)
            alloc_peak = alloc_live;
    }
    return q;
}

void __wrap_free(void *p)
{
    if (p != NULL)
        alloc_live--;
    __real_free(p);
}

/* One scripted life: greet, a window, a surface, a commit, an event, a presented, the loss. */
static void scripted_session(void)
{
    struct ws_client *c = client_new();
    if (c == NULL)
        return; // that run's allocation failed and was reported; nothing is owned
    greet(c);
    ws_window_id w = make_window(c);
    uint32_t surface = 0;
    CHECK(ws_client_add_surface(c, surface_memory, 16, 16, 64, &surface) == WS_OK);
    host.sent_count = 0;
    struct ws_op op;
    memset(&op, 0, sizeof op);
    op.kind = WS_OP_SET_BOUNDS;
    op.window = w;
    op.u.bounds.width = 10;
    op.u.bounds.height = 10;
    CHECK(ws_client_change(c, &op) == WS_OK);
    memset(&op, 0, sizeof op);
    op.kind = WS_OP_ORDER; // the sent order's array grows, then frees with the client
    op.window = w;
    op.u.order.place = WS_PLACE_ABOVE;
    op.u.order.relative = 0;
    CHECK(ws_client_change(c, &op) == WS_OK);
    uint32_t serial = 0;
    CHECK(ws_client_commit(c, &serial) == WS_OK);
    struct ws_message m;
    presented_make(&m, serial);
    CHECK(feed(c, &m));
    event_make(&m, WS_EVENT_MOUSE_DOWN, w);
    CHECK(feed(c, &m));
    ws_client_lost(c);
    client_free(c);
}

static void t_alloc_failures(void)
{
    // The scripted session without failures first: its shape is the oracle, and its live
    // allocation peak is how far the failing runs may go.
    alloc_budget = 0;
    alloc_live = 0;
    alloc_peak = 0;
    scripted_session();
    unsigned long most = alloc_peak;
    CHECK(most > 0);

    // Then one allocation failing, in turn, over a generous range: the state must come back
    // to nothing owned each time.
    for (unsigned long fail_at = 1; fail_at <= most + 8; fail_at++) {
        alloc_budget = fail_at;
        alloc_live = 0;
        alloc_peak = 0;
        alloc_quiet = 1;
        scripted_session();
        alloc_quiet = 0;
        CHECK(alloc_live == 0);
    }
    alloc_budget = 0;
}

int main(void)
{
    t_lifecycle();
    t_request_reply();
    t_change_commit();
    t_orders();
    t_surfaces();
    t_forgotten_memory();
    t_released();
    t_events();
    t_cursor();
    t_key_window_activate();
    t_lost();
    t_restore();
    t_restore_ready();
    t_refused_welcome();
    t_garbage();
    t_alloc_failures();
    printf("skylight_client: %lu checks, %lu failed\n", checks, failed);
    return failed == 0 ? 0 : 1;
}
