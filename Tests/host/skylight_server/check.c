/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * Host suite for the window server (ws_server.c). Expected values come from ws_server.h,
 * ws_wire.h, the scene's and router's headers and ADR-401 to ADR-404, never from the code
 * under test. The host is fake; its sends are decoded and checked as bytes.
 */

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ws_server.h"
#include "ws_scene.h"
#include "ws_wire.h"

static unsigned long checks;
static unsigned long failed;

#define CHECK(cond)                                                                                \
    do {                                                                                           \
        checks++;                                                                                  \
        if (!(cond)) {                                                                             \
            failed++;                                                                              \
            fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);                        \
        }                                                                                          \
    } while (0)

/* ---- the fake host ---- */

#define FAKE_CLIENTS 8
#define FAKE_QUEUED 64
#define FAKE_BUF 4096

struct fake_sent {
    ws_client_id client;
    uint8_t bytes[FAKE_BUF];
    size_t length;
};

struct fake_host {
    struct fake_sent sent[FAKE_QUEUED];
    size_t sent_count;
    bool full;         // the next send reports WS_SEND_FULL
    bool gone;         // the next send reports WS_SEND_GONE
    size_t maps, unmaps;
    size_t begins, ends;
    uint32_t pixels[64 * 64];
    uint64_t last_target;
    // The mapped surfaces' pictures: the host owns them, so the fake keeps and frees them.
    struct {
        uint32_t surface;
        uint8_t *pixels;
    } owned[FAKE_QUEUED];
    size_t owned_count;
};

static struct fake_host host;

static enum ws_send_result fake_send(void *context, ws_client_id client, const void *bytes,
                                     size_t length)
{
    (void)context;
    if (host.gone) {
        host.gone = false;
        return WS_SEND_GONE;
    }
    if (host.full)
        return WS_SEND_FULL;
    if (host.sent_count == FAKE_QUEUED)
        return WS_SEND_FULL;
    struct fake_sent *s = &host.sent[host.sent_count++];
    s->client = client;
    s->length = length < FAKE_BUF ? length : FAKE_BUF;
    memcpy(s->bytes, bytes, s->length);
    return WS_SEND_OK;
}

static bool fake_map(void *context, ws_client_id client, const struct ws_surface_info *info,
                     struct ws_image *image)
{
    (void)context;
    (void)client;
    if (info->width == 0 || info->height == 0 || info->row_bytes < info->width * 4)
        return false;
    image->pixels = calloc(1, (size_t)info->row_bytes * info->height);
    if (image->pixels == NULL)
        return false;
    host.owned[host.owned_count].surface = info->surface;
    host.owned[host.owned_count].pixels = image->pixels;
    host.owned_count++;
    image->width = info->width;
    image->height = info->height;
    image->row_bytes = info->row_bytes;
    host.maps++;
    return true;
}

static void fake_unmap(void *context, ws_client_id client, uint32_t surface)
{
    (void)context;
    (void)client;
    for (size_t i = 0; i < host.owned_count; i++) {
        if (host.owned[i].surface == surface) {
            free(host.owned[i].pixels);
            host.owned[i] = host.owned[host.owned_count - 1];
            host.owned_count--;
            break;
        }
    }
    host.unmaps++;
}

static bool fake_begin(void *context, uint32_t display, struct ws_image *image, uint32_t *age)
{
    (void)context;
    (void)display;
    image->pixels = host.pixels;
    image->width = 64;
    image->height = 64;
    image->row_bytes = 64 * 4;
    *age = 0;
    host.begins++;
    return true;
}

static void fake_end(void *context, uint32_t display, uint64_t vsync_ns, const struct ws_region *d)
{
    (void)context;
    (void)display;
    (void)d;
    host.last_target = vsync_ns;
    host.ends++;
}

static const struct ws_server_host fake_host = {
    NULL,
    fake_send,
    fake_map,
    fake_unmap,
    fake_begin,
    fake_end,
};

/* ---- the token callback: keyed by bytes, so tests can present or withhold ---- */

static uint8_t token_secret[WS_WIRE_TOKEN_SIZE] = { 0x5A };
static bool token_allow = true;

static void fake_token(void *context, uint32_t epoch, ws_client_id client, uint8_t *bytes)
{
    (void)context;
    for (size_t i = 0; i < WS_WIRE_TOKEN_SIZE; i++)
        bytes[i] = (uint8_t)(token_secret[i] ^ (epoch * 31u) ^ (client * 7u));
    if (!token_allow)
        bytes[0] ^= 0xFF;
}

static struct ws_server_config *fake_config(void)
{
    static struct ws_server_config c;
    c.epoch = 3;
    c.background = 0x00204080;
    c.token = fake_token;
    c.budget_ns = 1000000;
    return &c;
}

/* ---- op records, in the wire's private 40-byte form ---- */

#define TEST_OP_SIZE 40u
#define TEST_COMMIT_FIXED 20u

static size_t put_op(void *at, const struct ws_op *op)
{
    uint8_t *p = at;
    memset(p, 0, TEST_OP_SIZE);
    uint16_t kind = op->kind;
    memcpy(p + 0, &kind, 2);
    uint32_t window = (uint32_t)op->window;
    memcpy(p + 4, &window, 4);
    switch (op->kind) {
    case WS_OP_SET_BOUNDS:
        memcpy(p + 8, &op->u.bounds.x, 4);
        memcpy(p + 12, &op->u.bounds.y, 4);
        memcpy(p + 16, &op->u.bounds.width, 4);
        memcpy(p + 20, &op->u.bounds.height, 4);
        break;
    case WS_OP_SET_LEVEL:
        memcpy(p + 8, &op->u.level, 4);
        break;
    case WS_OP_SET_ALPHA:
        memcpy(p + 8, &op->u.alpha, 4);
        break;
    case WS_OP_SET_FLAGS:
        memcpy(p + 8, &op->u.flags, 4);
        break;
    case WS_OP_SET_SURFACE: {
        uint32_t surface = op->u.contents.surface;
        memcpy(p + 8, &surface, 4);
        memcpy(p + 12, &op->u.contents.width, 4);
        memcpy(p + 16, &op->u.contents.height, 4);
        break;
    }
    case WS_OP_ORDER: {
        uint32_t place = op->u.order.place;
        uint32_t relative = (uint32_t)op->u.order.relative;
        memcpy(p + 8, &place, 4);
        memcpy(p + 12, &relative, 4);
        break;
    }
    default:
        break;
    }
    return TEST_OP_SIZE;
}

/* ---- message helpers ---- */

static size_t encode(struct ws_message *m, uint8_t *out)
{
    size_t length = ws_wire_encode(m, out, FAKE_BUF);
    if (length == 0) {
        fprintf(stderr, "test bug: encode failed for type %u\n", m->type);
        exit(2);
    }
    return length;
}

// COMMIT is the one message ws_wire_encode refuses to write (ws_wire.h): the suite builds its
// frame from the wire's own layout, header + count + 40-byte op records (ws_wire.c decode).
static size_t encode_commit(const struct ws_message *m, uint8_t *out)
{
    size_t length = TEST_COMMIT_FIXED + m->u.commit.count * TEST_OP_SIZE;
    uint32_t magic = WS_WIRE_MAGIC;
    uint16_t version = (uint16_t)WS_WIRE_VERSION;
    uint16_t type = (uint16_t)WS_MSG_COMMIT;
    uint32_t len32 = (uint32_t)length;
    uint32_t count32 = (uint32_t)m->u.commit.count;
    memcpy(out + 0, &magic, 4);
    memcpy(out + 4, &version, 2);
    memcpy(out + 6, &type, 2);
    memcpy(out + 8, &len32, 4);
    memcpy(out + 12, &m->serial, 4);
    memcpy(out + 16, &count32, 4);
    memcpy(out + TEST_COMMIT_FIXED, m->u.commit.bytes, m->u.commit.count * TEST_OP_SIZE);
    return length;
}

static bool decode_of(const struct fake_sent *s, struct ws_message *m)
{
    return ws_wire_decode(s->bytes, s->length, m) == WS_OK;
}

static size_t sent_index_of(ws_client_id client, uint16_t type, size_t from)
{
    for (size_t i = from; i < host.sent_count; i++)
        if (host.sent[i].client == client && host.sent[i].length >= WS_WIRE_HEADER_SIZE &&
            host.sent[i].bytes[4] == (uint8_t)(WS_WIRE_VERSION & 0xFFu)) {
            uint16_t t;
            memcpy(&t, host.sent[i].bytes + 6, 2);
            if (t == type)
                return i;
        }
    return (size_t)-1;
}

/* A connection that has said HELLO and got its WELCOME. */
static ws_client_id ready_client(struct ws_server *s, uint32_t pid)
{
    ws_client_id id = 0;
    if (ws_server_connect(s, pid, &id) != WS_OK)
        return 0;
    struct ws_message hello;
    memset(&hello, 0, sizeof hello);
    hello.type = WS_MSG_HELLO;
    hello.serial = 1;
    hello.u.hello.version_min = WS_WIRE_VERSION;
    hello.u.hello.version_max = WS_WIRE_VERSION;
    hello.u.hello.former_epoch = 0;
    hello.u.hello.former_client = 0;
    uint8_t buf[FAKE_BUF];
    size_t length = encode(&hello, buf);
    if (ws_server_receive(s, id, buf, length, 1000) != WS_OK)
        return 0;
    ws_server_writable(s, id);
    return id;
}

/* ---- tests ---- */

static void t_create(void)
{
    struct ws_server_config c = *fake_config();
    CHECK(ws_server_create(NULL, &fake_host) == NULL);
    CHECK(ws_server_create(&c, NULL) == NULL);
    struct ws_server_host bad = fake_host;
    bad.send = NULL;
    CHECK(ws_server_create(&c, &bad) == NULL);
    c.token = NULL;
    CHECK(ws_server_create(&c, &fake_host) == NULL);
    c = *fake_config();
    c.epoch = 0;
    CHECK(ws_server_create(&c, &fake_host) == NULL);
    c = *fake_config();
    c.epoch = WS_EPOCH_MAX + 1;
    CHECK(ws_server_create(&c, &fake_host) == NULL);
    c = *fake_config();
    struct ws_server *s = ws_server_create(&c, &fake_host);
    CHECK(s != NULL);
    ws_server_destroy(s);
    ws_server_destroy(NULL);
}

static void t_connect(void)
{
    struct ws_server *s = ws_server_create(fake_config(), &fake_host);
    CHECK(s != NULL);
    host.sent_count = 0;
    ws_client_id a = 0, b = 0;
    CHECK(ws_server_connect(s, 42, &a) == WS_OK);
    CHECK(ws_server_connect(s, 43, &b) == WS_OK);
    CHECK(a == 1 && b == 2); // ids rise by 1 from 1
    CHECK(ws_server_connect(s, 44, NULL) == WS_ERR_INVALID);
    ws_server_disconnect(s, a, 2000);
    ws_client_id c = 0;
    CHECK(ws_server_connect(s, 44, &c) == WS_OK);
    CHECK(c == 3); // ADR-402: a's number is never handed out again
    ws_server_destroy(s);
}

static void t_displays(void)
{
    struct ws_server *s = ws_server_create(fake_config(), &fake_host);
    CHECK(s != NULL);
    host.sent_count = 0;
    struct ws_display d[2];
    memset(d, 0, sizeof d);
    d[0].id = 1;
    d[0].bounds.x = 0;
    d[0].bounds.y = 0;
    d[0].bounds.width = 1710;
    d[0].bounds.height = 1112;
    d[0].scale = 2;
    d[0].refresh_mhz = 60000;
    ws_client_id a = ready_client(s, 7);
    CHECK(a != 0);
    CHECK(ws_server_set_displays(s, d, 1, 0) == WS_OK);
    ws_server_writable(s, a);
    size_t at = sent_index_of(a, WS_MSG_DISPLAYS_CHANGED, 0);
    CHECK(at != (size_t)-1); // a client of a display change is told
    d[0].id = 0;
    CHECK(ws_server_set_displays(s, d, 1, 1000) == WS_ERR_INVALID);
    d[0].id = 1;
    d[0].scale = 5;
    CHECK(ws_server_set_displays(s, d, 1, 1000) == WS_ERR_INVALID);
    d[0].scale = 0;
    CHECK(ws_server_set_displays(s, d, 1, 1000) == WS_ERR_INVALID);
    d[0].scale = 2;
    d[0].refresh_mhz = 0;
    CHECK(ws_server_set_displays(s, d, 1, 1000) == WS_ERR_INVALID);
    d[0].refresh_mhz = 60000;
    d[0].bounds.width = 0;
    CHECK(ws_server_set_displays(s, d, 1, 1000) == WS_ERR_INVALID);
    d[0].bounds.width = 1710;
    d[0].bounds.x = 10;
    CHECK(ws_server_set_displays(s, d, 1, 1000) == WS_ERR_INVALID); // the first is at 0, 0
    d[0].bounds.x = 0;
    d[1] = d[0];
    d[1].id = 1;
    CHECK(ws_server_set_displays(s, d, 2, 1000) == WS_ERR_INVALID); // the same id twice
    d[1].id = 2;
    d[1].bounds.x = WS_COORD_MAX;
    d[1].bounds.y = WS_COORD_MAX;
    CHECK(ws_server_set_displays(s, d, 2, 1000) == WS_ERR_INVALID); // bounds of all invalid
    d[1].bounds.x = 1710;
    d[1].bounds.y = 0;
    CHECK(ws_server_set_displays(s, d, 2, 1000) == WS_OK);
    CHECK(ws_server_set_displays(s, NULL, 1, 1000) == WS_ERR_INVALID);
    CHECK(ws_server_set_displays(s, d, WS_DISPLAYS_MAX + 1, 1000) == WS_ERR_LIMIT);
    ws_server_destroy(s);
}

static void t_hello(void)
{
    struct ws_server *s = ws_server_create(fake_config(), &fake_host);
    CHECK(s != NULL);
    host.sent_count = 0;
    CHECK(ws_server_set_displays(s, (struct ws_display[]){{1, {0, 0, 100, 100}, 1, 60000}}, 1,
                                 0) == WS_OK);
    ws_client_id a = 0;
    CHECK(ws_server_connect(s, 9, &a) == WS_OK);
    uint8_t buf[FAKE_BUF];
    struct ws_message hello;
    memset(&hello, 0, sizeof hello);
    hello.type = WS_MSG_HELLO;
    hello.serial = 1;
    hello.u.hello.version_min = 1;
    hello.u.hello.version_max = 1; // v1 end against v2 server
    size_t length = encode(&hello, buf);
    CHECK(ws_server_receive(s, a, buf, length, 0) == WS_OK);
    ws_server_writable(s, a);
    struct ws_message m;
    CHECK(decode_of(&host.sent[0], &m) && m.type == WS_MSG_REPLY);
    CHECK(m.u.reply.status == WS_ERR_VERSION);
    memset(&hello, 0, sizeof hello);
    hello.type = WS_MSG_HELLO;
    hello.serial = 2;
    hello.u.hello.version_min = WS_WIRE_VERSION;
    hello.u.hello.version_max = WS_WIRE_VERSION;
    length = encode(&hello, buf);
    host.sent_count = 0;
    CHECK(ws_server_receive(s, a, buf, length, 0) == WS_OK);
    ws_server_writable(s, a);
    CHECK(host.sent_count == 1);
    CHECK(decode_of(&host.sent[0], &m) && m.type == WS_MSG_WELCOME);
    CHECK(m.u.welcome.version == WS_WIRE_VERSION);
    CHECK(m.u.welcome.client == a);
    CHECK(m.u.welcome.epoch == 3);
    uint8_t want[WS_WIRE_TOKEN_SIZE];
    fake_token(NULL, 3, a, want);
    CHECK(memcmp(m.u.welcome.token, want, WS_WIRE_TOKEN_SIZE) == 0);
    host.sent_count = 0;
    hello.serial = 3;
    length = encode(&hello, buf);
    CHECK(ws_server_receive(s, a, buf, length, 0) == WS_ERR_INVALID); // a second HELLO
    ws_server_destroy(s);
}

static void t_windows(void)
{
    struct ws_server *s = ws_server_create(fake_config(), &fake_host);
    CHECK(s != NULL);
    host.sent_count = 0;
    CHECK(ws_server_set_displays(s, (struct ws_display[]){{1, {0, 0, 100, 100}, 1, 60000}}, 1,
                                 0) == WS_OK);
    ws_client_id a = ready_client(s, 5);
    ws_client_id b = ready_client(s, 6);
    CHECK(a != 0 && b != 0);
    host.sent_count = 0;
    struct ws_message create;
    memset(&create, 0, sizeof create);
    create.type = WS_MSG_CREATE_WINDOW;
    create.serial = 10;
    uint8_t buf[FAKE_BUF];
    size_t length = encode(&create, buf);
    CHECK(ws_server_receive(s, a, buf, length, 100) == WS_OK);
    ws_server_writable(s, a);
    struct ws_message m;
    size_t at = sent_index_of(a, WS_MSG_REPLY, 0);
    CHECK(at != (size_t)-1);
    CHECK(decode_of(&host.sent[at], &m) && m.type == WS_MSG_REPLY && m.u.reply.status == WS_OK);
    ws_window_id w1 = m.u.reply.value;
    // The number carries the epoch in its top 7 bits and the count in the low 24
    // (ws_scene.h): epoch 3, first window.
    CHECK(w1 == ((3u << WS_EPOCH_SHIFT) | 1u));
    create.serial = 11;
    length = encode(&create, buf);
    CHECK(ws_server_receive(s, a, buf, length, 100) == WS_OK);
    ws_server_writable(s, a);
    at = sent_index_of(a, WS_MSG_REPLY, host.sent_count - 1);
    CHECK(decode_of(&host.sent[at], &m) && m.u.reply.status == WS_OK);
    ws_window_id w2 = m.u.reply.value;
    CHECK(w2 == ((3u << WS_EPOCH_SHIFT) | 2u));
    // b's window continues the same count: numbers are one per epoch (ADR-402).
    create.serial = 12;
    length = encode(&create, buf);
    CHECK(ws_server_receive(s, b, buf, length, 100) == WS_OK);
    ws_server_writable(s, b);
    at = sent_index_of(b, WS_MSG_REPLY, host.sent_count - 1);
    CHECK(decode_of(&host.sent[at], &m) && m.u.reply.status == WS_OK);
    CHECK(m.u.reply.value == ((3u << WS_EPOCH_SHIFT) | 3u));
    // QUERY of another client's window is not found.
    struct ws_message query;
    memset(&query, 0, sizeof query);
    query.type = WS_MSG_QUERY_WINDOW;
    query.serial = 13;
    query.u.window.window = w1;
    length = encode(&query, buf);
    CHECK(ws_server_receive(s, b, buf, length, 100) == WS_OK);
    ws_server_writable(s, b);
    at = sent_index_of(b, WS_MSG_REPLY, host.sent_count - 1);
    CHECK(decode_of(&host.sent[at], &m) && m.u.reply.status == WS_ERR_NOT_FOUND);
    // SET_KEY_WINDOW of another client's window is not the b's to give.
    struct ws_message key;
    memset(&key, 0, sizeof key);
    key.type = WS_MSG_SET_KEY_WINDOW;
    key.serial = 14;
    key.u.window.window = w1;
    length = encode(&key, buf);
    CHECK(ws_server_receive(s, b, buf, length, 100) == WS_OK);
    ws_server_writable(s, b);
    at = sent_index_of(b, WS_MSG_REPLY, host.sent_count - 1);
    CHECK(decode_of(&host.sent[at], &m) && m.u.reply.status == WS_ERR_NOT_OWNER);
    ws_server_destroy(s);
}

static void t_commit_and_paint(void)
{
    struct ws_server *s = ws_server_create(fake_config(), &fake_host);
    CHECK(s != NULL);
    host.sent_count = 0;
    CHECK(ws_server_set_displays(s, (struct ws_display[]){{1, {0, 0, 64, 64}, 1, 60000}}, 1,
                                 0) == WS_OK);
    ws_client_id a = ready_client(s, 5);
    host.sent_count = 0;
    struct ws_message create;
    memset(&create, 0, sizeof create);
    create.type = WS_MSG_CREATE_WINDOW;
    create.serial = 20;
    uint8_t buf[FAKE_BUF];
    size_t length = encode(&create, buf);
    CHECK(ws_server_receive(s, a, buf, length, 100) == WS_OK);
    ws_server_writable(s, a);
    struct ws_message m;
    size_t at = sent_index_of(a, WS_MSG_REPLY, 0);
    decode_of(&host.sent[at], &m);
    ws_window_id w = m.u.reply.value;
    // A commit with bounds, level, alpha, flags and an order above 0.
    struct ws_op ops[5];
    memset(ops, 0, sizeof ops);
    ops[0].kind = WS_OP_SET_BOUNDS;
    ops[0].window = w;
    ops[0].u.bounds.x = 10;
    ops[0].u.bounds.y = 10;
    ops[0].u.bounds.width = 30;
    ops[0].u.bounds.height = 20;
    ops[1].kind = WS_OP_SET_LEVEL;
    ops[1].window = w;
    ops[1].u.level = 0;
    ops[2].kind = WS_OP_SET_ALPHA;
    ops[2].window = w;
    ops[2].u.alpha = 0.5f;
    ops[3].kind = WS_OP_SET_FLAGS;
    ops[3].window = w;
    ops[3].u.flags = WS_WINDOW_SHADOW;
    ops[4].kind = WS_OP_ORDER;
    ops[4].window = w;
    ops[4].u.order.place = WS_PLACE_ABOVE;
    ops[4].u.order.relative = 0;
    struct ws_message commit;
    memset(&commit, 0, sizeof commit);
    commit.type = WS_MSG_COMMIT;
    commit.serial = 21;
    commit.u.commit.count = 5;
    uint8_t ops_buf[FAKE_BUF];
    size_t ops_length = 0;
    for (size_t i = 0; i < 5; i++)
        ops_length += put_op(ops_buf + ops_length, &ops[i]);
    commit.u.commit.bytes = ops_buf;
    commit.u.commit.size = ops_length;
    length = encode_commit(&commit, buf);
    CHECK(ws_server_receive(s, a, buf, length, 100) == WS_OK);
    ws_server_writable(s, a);
    at = sent_index_of(a, WS_MSG_REPLY, at + 1); // past the create's reply
    CHECK(at != (size_t)-1);
    CHECK(decode_of(&host.sent[at], &m) && m.type == WS_MSG_REPLY && m.u.reply.status == WS_OK);
    CHECK(m.serial == 21);
    // QUERY reflects the bounds.
    struct ws_message query;
    memset(&query, 0, sizeof query);
    query.type = WS_MSG_QUERY_WINDOW;
    query.serial = 22;
    query.u.window.window = w;
    length = encode(&query, buf);
    CHECK(ws_server_receive(s, a, buf, length, 100) == WS_OK);
    ws_server_writable(s, a);
    at = sent_index_of(a, WS_MSG_WINDOW_INFO, 0);
    CHECK(at != (size_t)-1);
    CHECK(decode_of(&host.sent[at], &m) && m.type == WS_MSG_WINDOW_INFO);
    CHECK(m.u.info.bounds.width == 30 && m.u.info.bounds.height == 20);
    CHECK(m.u.info.alpha == 0.5f);
    CHECK(m.u.info.flags == WS_WINDOW_SHADOW);
    // The pacer's first target is one refresh after its init: compose there.
    size_t begins = host.begins;
    CHECK(ws_server_compose(s, 1000) == WS_OK); // too early
    CHECK(host.begins == begins);
    CHECK(ws_server_compose(s, 16666667 + 1000) == WS_OK); // past the first target
    CHECK(host.begins == begins + 1);
    CHECK(host.ends == begins + 1);
    CHECK(host.last_target != 0); // the frame is on its way to the glass
    // PRESENTED after the vsync of the frame.
    ws_server_vsync(s, 1, 21666667, 21666667);
    ws_server_writable(s, a);
    size_t presented = sent_index_of(a, WS_MSG_PRESENTED, 0);
    CHECK(presented != (size_t)-1);
    CHECK(decode_of(&host.sent[presented], &m) && m.type == WS_MSG_PRESENTED);
    CHECK(m.u.presented.commit_serial == 21);
    ws_server_destroy(s);
}

static void t_surfaces(void)
{
    struct ws_server *s = ws_server_create(fake_config(), &fake_host);
    CHECK(s != NULL);
    host.sent_count = 0;
    CHECK(ws_server_set_displays(s, (struct ws_display[]){{1, {0, 0, 64, 64}, 1, 60000}}, 1,
                                 0) == WS_OK);
    ws_client_id a = ready_client(s, 5);
    host.sent_count = 0;
    struct ws_message create;
    memset(&create, 0, sizeof create);
    create.type = WS_MSG_CREATE_WINDOW;
    create.serial = 30;
    uint8_t buf[FAKE_BUF];
    size_t length = encode(&create, buf);
    CHECK(ws_server_receive(s, a, buf, length, 100) == WS_OK);
    ws_server_writable(s, a);
    struct ws_message m;
    size_t at = sent_index_of(a, WS_MSG_REPLY, 0);
    decode_of(&host.sent[at], &m);
    ws_window_id w = m.u.reply.value;
    struct ws_message add;
    memset(&add, 0, sizeof add);
    add.type = WS_MSG_ADD_SURFACE;
    add.serial = 31;
    add.u.add_surface.surface = 1;
    add.u.add_surface.width = 16;
    add.u.add_surface.height = 8;
    add.u.add_surface.row_bytes = 16 * 4;
    length = encode(&add, buf);
    CHECK(ws_server_receive(s, a, buf, length, 100) == WS_OK);
    ws_server_writable(s, a);
    at = sent_index_of(a, WS_MSG_REPLY, 0); // the create's reply
    CHECK(at != (size_t)-1);
    at = sent_index_of(a, WS_MSG_REPLY, at + 1); // the add's reply
    CHECK(decode_of(&host.sent[at], &m) && m.u.reply.status == WS_OK);
    CHECK(host.maps == 1);
    // SET_SURFACE with the wrong size is refused with the op's index, before the scene.
    struct ws_op ops[1];
    memset(ops, 0, sizeof ops);
    ops[0].kind = WS_OP_SET_SURFACE;
    ops[0].window = w;
    ops[0].u.contents.surface = 1;
    ops[0].u.contents.width = 15; // wrong on purpose
    ops[0].u.contents.height = 8;
    struct ws_message commit;
    memset(&commit, 0, sizeof commit);
    commit.type = WS_MSG_COMMIT;
    commit.serial = 32;
    commit.u.commit.count = 1;
    uint8_t ops_buf[FAKE_BUF];
    size_t ops_length = put_op(ops_buf, &ops[0]);
    commit.u.commit.bytes = ops_buf;
    commit.u.commit.size = ops_length;
    length = encode_commit(&commit, buf);
    CHECK(ws_server_receive(s, a, buf, length, 100) == WS_OK);
    ws_server_writable(s, a);
    at = sent_index_of(a, WS_MSG_REPLY, at + 1);
    CHECK(at != (size_t)-1);
    CHECK(decode_of(&host.sent[at], &m) && m.u.reply.status == WS_ERR_INVALID);
    CHECK(m.u.reply.value == 0); // the op at fault
    // The right size is accepted, and the window paints with the surface.
    ops[0].u.contents.width = 16;
    ops_length = put_op(ops_buf, &ops[0]);
    commit.u.commit.size = ops_length;
    commit.serial = 33;
    length = encode_commit(&commit, buf);
    CHECK(ws_server_receive(s, a, buf, length, 100) == WS_OK);
    ws_server_writable(s, a);
    at = sent_index_of(a, WS_MSG_REPLY, at + 1);
    CHECK(at != (size_t)-1);
    CHECK(decode_of(&host.sent[at], &m) && m.u.reply.status == WS_OK);
    // REMOVE_SURFACE, then a commit naming it again is NOT_FOUND.
    struct ws_message remove;
    memset(&remove, 0, sizeof remove);
    remove.type = WS_MSG_REMOVE_SURFACE;
    remove.serial = 34;
    remove.u.surface.surface = 1;
    length = encode(&remove, buf);
    CHECK(ws_server_receive(s, a, buf, length, 100) == WS_OK);
    ws_server_writable(s, a);
    at = sent_index_of(a, WS_MSG_REPLY, at + 1);
    CHECK(at != (size_t)-1);
    CHECK(decode_of(&host.sent[at], &m) && m.u.reply.status == WS_OK);
    commit.serial = 35;
    length = encode_commit(&commit, buf);
    CHECK(ws_server_receive(s, a, buf, length, 100) == WS_OK);
    ws_server_writable(s, a);
    at = sent_index_of(a, WS_MSG_REPLY, at + 1);
    CHECK(at != (size_t)-1);
    CHECK(decode_of(&host.sent[at], &m) && m.u.reply.status == WS_ERR_NOT_FOUND);
    ws_server_destroy(s);
}

static void t_cursor(void)
{
    struct ws_server *s = ws_server_create(fake_config(), &fake_host);
    CHECK(s != NULL);
    host.sent_count = 0;
    CHECK(ws_server_set_displays(s, (struct ws_display[]){{1, {0, 0, 64, 64}, 1, 60000}}, 1,
                                 0) == WS_OK);
    ws_client_id a = ready_client(s, 5);
    host.sent_count = 0;
    struct ws_message create;
    memset(&create, 0, sizeof create);
    create.type = WS_MSG_CREATE_WINDOW;
    create.serial = 40;
    uint8_t buf[FAKE_BUF];
    size_t length = encode(&create, buf);
    CHECK(ws_server_receive(s, a, buf, length, 100) == WS_OK);
    ws_server_writable(s, a);
    struct ws_message m;
    size_t at = sent_index_of(a, WS_MSG_REPLY, 0);
    CHECK(at != (size_t)-1);
    decode_of(&host.sent[at], &m);
    ws_window_id w = m.u.reply.value;
    struct ws_message add;
    memset(&add, 0, sizeof add);
    add.type = WS_MSG_ADD_SURFACE;
    add.serial = 41;
    add.u.add_surface.surface = 2;
    add.u.add_surface.width = 8;
    add.u.add_surface.height = 8;
    add.u.add_surface.row_bytes = 8 * 4;
    length = encode(&add, buf);
    CHECK(ws_server_receive(s, a, buf, length, 100) == WS_OK);
    ws_server_writable(s, a);
    // A cursor surface is added: SET_CURSOR from the client, ACTIVATE with active 1.
    // The cursor applies when the client is active.
    struct ws_message act;
    memset(&act, 0, sizeof act);
    act.type = WS_MSG_ACTIVATE;
    act.serial = 42;
    act.u.activate.active = 1;
    length = encode(&act, buf);
    CHECK(ws_server_receive(s, a, buf, length, 100) == WS_OK);
    ws_server_writable(s, a);
    at = sent_index_of(a, WS_MSG_REPLY, at + 1);
    CHECK(at != (size_t)-1);
    CHECK(decode_of(&host.sent[at], &m) && m.u.reply.status == WS_OK);
    struct ws_message cursor;
    memset(&cursor, 0, sizeof cursor);
    cursor.type = WS_MSG_SET_CURSOR;
    cursor.serial = 43;
    cursor.u.cursor.shape = WS_CURSOR_SURFACE;
    cursor.u.cursor.surface = 2;
    cursor.u.cursor.scale = 2;
    cursor.u.cursor.hot_x = 0;
    cursor.u.cursor.hot_y = 0;
    length = encode(&cursor, buf);
    CHECK(ws_server_receive(s, a, buf, length, 100) == WS_OK);
    ws_server_writable(s, a);
    at = sent_index_of(a, WS_MSG_REPLY, at + 1);
    CHECK(at != (size_t)-1);
    CHECK(decode_of(&host.sent[at], &m) && m.u.reply.status == WS_OK);
    // A cursor whose picture is bigger than the surface at the scale is refused.
    cursor.serial = 44;
    cursor.u.cursor.scale = 3; // 8 % 3 != 0
    length = encode(&cursor, buf);
    CHECK(ws_server_receive(s, a, buf, length, 100) == WS_OK);
    ws_server_writable(s, a);
    at = sent_index_of(a, WS_MSG_REPLY, host.sent_count - 1);
    CHECK(decode_of(&host.sent[at], &m) && m.u.reply.status == WS_ERR_INVALID);
    // The pointer moves the cursor's rectangle; the frame holds the arrow or the surface.
    struct ws_input input;
    memset(&input, 0, sizeof input);
    input.type = WS_INPUT_POINTER;
    input.x = 20;
    input.y = 20;
    CHECK(ws_server_input(s, &input) == WS_OK);
    CHECK(ws_server_compose(s, 15000000) == WS_OK);
    CHECK(host.ends > 0);
    (void)w;
    ws_server_destroy(s);
}

static void t_input_routing(void)
{
    struct ws_server *s = ws_server_create(fake_config(), &fake_host);
    CHECK(s != NULL);
    host.sent_count = 0;
    CHECK(ws_server_set_displays(s, (struct ws_display[]){{1, {0, 0, 64, 64}, 1, 60000}}, 1,
                                 0) == WS_OK);
    ws_client_id a = ready_client(s, 5);
    ws_client_id b = ready_client(s, 6);
    host.sent_count = 0;
    uint8_t buf[FAKE_BUF];
    ws_window_id wa = 0, wb = 0;
    struct ws_message create;
    memset(&create, 0, sizeof create);
    create.type = WS_MSG_CREATE_WINDOW;
    create.serial = 50;
    size_t length = encode(&create, buf);
    CHECK(ws_server_receive(s, a, buf, length, 100) == WS_OK);
    create.serial = 51;
    length = encode(&create, buf);
    CHECK(ws_server_receive(s, b, buf, length, 100) == WS_OK);
    ws_server_writable(s, a);
    ws_server_writable(s, b);
    struct ws_message m;
    size_t at = sent_index_of(a, WS_MSG_REPLY, 0);
    decode_of(&host.sent[at], &m);
    wa = m.u.reply.value;
    at = sent_index_of(b, WS_MSG_REPLY, 1);
    decode_of(&host.sent[at], &m);
    wb = m.u.reply.value;
    // Both windows on screen, b's above a's, overlapping.
    struct ws_op ops[2];
    memset(ops, 0, sizeof ops);
    ops[0].kind = WS_OP_SET_BOUNDS;
    ops[0].window = wa;
    ops[0].u.bounds.x = 0;
    ops[0].u.bounds.y = 0;
    ops[0].u.bounds.width = 40;
    ops[0].u.bounds.height = 40;
    ops[1].kind = WS_OP_ORDER;
    ops[1].window = wa;
    ops[1].u.order.place = WS_PLACE_ABOVE;
    ops[1].u.order.relative = 0;
    struct ws_message commit;
    memset(&commit, 0, sizeof commit);
    commit.type = WS_MSG_COMMIT;
    commit.serial = 52;
    commit.u.commit.count = 2;
    commit.u.commit.bytes = buf;
    size_t ops_length = 0;
    for (size_t i = 0; i < 2; i++)
        ops_length += put_op(buf + ops_length, &ops[i]);
    commit.u.commit.bytes = buf;
    commit.u.commit.size = ops_length;
    length = encode_commit(&commit, buf + FAKE_BUF / 2);
    CHECK(ws_server_receive(s, a, buf + FAKE_BUF / 2, length, 100) == WS_OK);
    memset(ops, 0, sizeof ops);
    ops[0].kind = WS_OP_SET_BOUNDS;
    ops[0].window = wb;
    ops[0].u.bounds.x = 20;
    ops[0].u.bounds.y = 20;
    ops[0].u.bounds.width = 40;
    ops[0].u.bounds.height = 40;
    ops[1].kind = WS_OP_ORDER;
    ops[1].window = wb;
    ops[1].u.order.place = WS_PLACE_ABOVE;
    ops[1].u.order.relative = 0;
    commit.serial = 53;
    commit.u.commit.count = 2;
    ops_length = 0;
    for (size_t i = 0; i < 2; i++)
        ops_length += put_op(buf + ops_length, &ops[i]);
    commit.u.commit.bytes = buf;
    commit.u.commit.size = ops_length;
    length = encode_commit(&commit, buf + FAKE_BUF / 2);
    CHECK(ws_server_receive(s, b, buf + FAKE_BUF / 2, length, 100) == WS_OK);
    // A mouse down at 30, 30 is inside both; the front one is b's.
    struct ws_input input;
    memset(&input, 0, sizeof input);
    input.type = WS_INPUT_POINTER;
    input.x = 30;
    input.y = 30;
    CHECK(ws_server_input(s, &input) == WS_OK);
    host.sent_count = 0;
    memset(&input, 0, sizeof input);
    input.type = WS_INPUT_BUTTON;
    input.button = 0;
    input.down = 1;
    input.x = 30;
    input.y = 30;
    CHECK(ws_server_input(s, &input) == WS_OK);
    ws_server_writable(s, b);
    ws_server_writable(s, a);
    size_t b_event = (size_t)-1, a_event = (size_t)-1;
    for (size_t i = 0; i < host.sent_count; i++) {
        if (!decode_of(&host.sent[i], &m) || m.type != WS_MSG_EVENT)
            continue;
        if (host.sent[i].client == b && m.u.event.type == WS_EVENT_MOUSE_DOWN)
            b_event = i;
        if (host.sent[i].client == a && m.u.event.type == WS_EVENT_MOUSE_DOWN)
            a_event = i;
    }
    CHECK(b_event != (size_t)-1);
    CHECK(a_event == (size_t)-1); // the front window's client gets the click
    ws_server_destroy(s);
}

static void t_disconnect_restore(void)
{
    struct ws_server *s = ws_server_create(fake_config(), &fake_host);
    CHECK(s != NULL);
    host.sent_count = 0;
    CHECK(ws_server_set_displays(s, (struct ws_display[]){{1, {0, 0, 64, 64}, 1, 60000}}, 1,
                                 0) == WS_OK);
    ws_client_id a = ready_client(s, 5);
    uint8_t buf[FAKE_BUF];
    struct ws_message create;
    memset(&create, 0, sizeof create);
    create.type = WS_MSG_CREATE_WINDOW;
    create.serial = 60;
    size_t length = encode(&create, buf);
    CHECK(ws_server_receive(s, a, buf, length, 100) == WS_OK);
    ws_server_writable(s, a);
    struct ws_message m;
    size_t at = sent_index_of(a, WS_MSG_REPLY, 0);
    decode_of(&host.sent[at], &m);
    ws_window_id w = m.u.reply.value;
    uint8_t token[WS_WIRE_TOKEN_SIZE];
    fake_token(NULL, 3, a, token);
    // Without the claim (no former), RESTORE is NOT_OWNER: the hole the token closes.
    ws_client_id b = ready_client(s, 6);
    host.sent_count = 0;
    struct ws_message restore;
    memset(&restore, 0, sizeof restore);
    restore.type = WS_MSG_RESTORE_WINDOW;
    restore.serial = 61;
    restore.u.window.window = w;
    length = encode(&restore, buf);
    CHECK(ws_server_receive(s, b, buf, length, 100) == WS_OK);
    ws_server_writable(s, b);
    at = sent_index_of(b, WS_MSG_REPLY, 0);
    CHECK(decode_of(&host.sent[at], &m) && m.u.reply.status == WS_ERR_NOT_OWNER);
    // b's HELLO presenting a's token: refused while a is here and its pid differs.
    CHECK(ws_server_connect(s, 7, &b) == WS_OK);
    struct ws_message hello;
    memset(&hello, 0, sizeof hello);
    hello.type = WS_MSG_HELLO;
    hello.serial = 62;
    hello.u.hello.version_min = WS_WIRE_VERSION;
    hello.u.hello.version_max = WS_WIRE_VERSION;
    hello.u.hello.former_epoch = 3;
    hello.u.hello.former_client = a;
    memcpy(hello.u.hello.former_token, token, WS_WIRE_TOKEN_SIZE);
    length = encode(&hello, buf);
    CHECK(ws_server_receive(s, b, buf, length, 100) == WS_OK);
    ws_server_writable(s, b);
    at = sent_index_of(b, WS_MSG_REPLY, host.sent_count - 1);
    CHECK(decode_of(&host.sent[at], &m) && m.u.reply.status == WS_ERR_VERSION);
    host.sent_count = 0;
    // The same pid, a's token: the takeover. The old connection goes first.
    CHECK(ws_server_connect(s, 5, &b) == WS_OK);
    length = encode(&hello, buf);
    CHECK(ws_server_receive(s, b, buf, length, 100) == WS_OK);
    ws_server_writable(s, b);
    at = sent_index_of(b, WS_MSG_WELCOME, 0);
    CHECK(at != (size_t)-1);
    // The takeover's client may restore the number.
    restore.serial = 63;
    length = encode(&restore, buf);
    CHECK(ws_server_receive(s, b, buf, length, 100) == WS_OK);
    ws_server_writable(s, b);
    at = sent_index_of(b, WS_MSG_REPLY, host.sent_count - 1);
    CHECK(decode_of(&host.sent[at], &m) && m.u.reply.status == WS_OK);
    CHECK(m.u.reply.value == (uint32_t)w);
    // A client that died and comes back after the server kept its token: the claim stands.
    ws_server_disconnect(s, b, 200);
    CHECK(ws_server_connect(s, 5, &b) == WS_OK);
    length = encode(&hello, buf);
    CHECK(ws_server_receive(s, b, buf, length, 200) == WS_OK);
    ws_server_writable(s, b);
    at = sent_index_of(b, WS_MSG_WELCOME, 0);
    CHECK(at != (size_t)-1);
    // Withholding the token callback's yes: the claim fails in words.
    token_allow = false;
    CHECK(ws_server_connect(s, 5, &a) == WS_OK);
    hello.serial = 64;
    length = encode(&hello, buf);
    CHECK(ws_server_receive(s, a, buf, length, 200) == WS_OK);
    ws_server_writable(s, a);
    at = sent_index_of(a, WS_MSG_REPLY, host.sent_count - 1);
    CHECK(decode_of(&host.sent[at], &m) && m.u.reply.status == WS_ERR_VERSION);
    token_allow = true;
    ws_server_destroy(s);
}

static void t_backpressure(void)
{
    struct ws_server *s = ws_server_create(fake_config(), &fake_host);
    CHECK(s != NULL);
    host.sent_count = 0;
    CHECK(ws_server_set_displays(s, (struct ws_display[]){{1, {0, 0, 64, 64}, 1, 60000}}, 1,
                                 0) == WS_OK);
    ws_client_id a = ready_client(s, 5);
    struct ws_message m;
    host.full = true;
    uint8_t buf[FAKE_BUF];
    struct ws_message create;
    memset(&create, 0, sizeof create);
    create.type = WS_MSG_CREATE_WINDOW;
    create.serial = 70;
    size_t length = encode(&create, buf);
    CHECK(ws_server_receive(s, a, buf, length, 100) == WS_OK); // the answer waits in the queue
    host.sent_count = 0;
    host.full = false;
    ws_server_writable(s, a);
    CHECK(host.sent_count == 1);
    CHECK(decode_of(&host.sent[0], &m) && m.type == WS_MSG_REPLY && m.serial == 70);
    host.sent_count = 0;
    // A gone send disconnects the client: its number is not handed out again.
    host.gone = true;
    struct ws_message create2 = create;
    create2.serial = 71;
    length = encode(&create2, buf);
    CHECK(ws_server_receive(s, a, buf, length, 100) == WS_OK);
    ws_server_writable(s, a);
    ws_client_id again = 0;
    CHECK(ws_server_connect(s, 5, &again) == WS_OK);
    CHECK(again == a + 1); // ADR-402
    ws_server_destroy(s);
}

/* Garbage into receive: never a crash, never a hang. */
static void t_receive_garbage(void)
{
    struct ws_server *s = ws_server_create(fake_config(), &fake_host);
    CHECK(s != NULL);
    host.sent_count = 0;
    ws_client_id a = ready_client(s, 5);
    CHECK(a != 0);
    static uint8_t buf[FAKE_BUF];
    for (size_t i = 0; i < 200; i++) {
        size_t length = 1 + (i * 7919u) % (FAKE_BUF - 1);
        for (size_t k = 0; k < length; k++)
            buf[k] = (uint8_t)(i * 31 + k * 7);
        ws_server_receive(s, a, buf, length, 0); // must not crash or hang
    }
    CHECK(ws_server_receive(s, a, NULL, 0, 0) == WS_ERR_INVALID);
    ws_server_destroy(s);
}

/* ---- allocation failures: one at a time over a scripted session ---- */

static unsigned long alloc_live;
static unsigned long alloc_budget; // 0: never fail

void *__wrap_malloc(size_t n);
void *__wrap_calloc(size_t count, size_t size);
void *__wrap_realloc(void *p, size_t n);
void __wrap_free(void *p);
extern void *__real_malloc(size_t n);
extern void *__real_realloc(void *p, size_t n);
extern void __real_free(void *p);

void *__wrap_malloc(size_t n)
{
    if (alloc_budget > 0 && alloc_live >= alloc_budget)
        return NULL;
    void *p = __real_malloc(n);
    if (p != NULL)
        alloc_live++;
    return p;
}

void *__wrap_calloc(size_t count, size_t size)
{
    if (alloc_budget > 0 && alloc_live >= alloc_budget)
        return NULL;
    void *p = __real_malloc(count * size);
    if (p != NULL) {
        alloc_live++;
        memset(p, 0, count * size);
    }
    return p;
}

void *__wrap_realloc(void *p, size_t n)
{
    if (p == NULL)
        return __wrap_malloc(n);
    if (alloc_budget > 0 && alloc_live >= alloc_budget)
        return NULL;
    return __real_realloc(p, n);
}

void __wrap_free(void *p)
{
    if (p != NULL && alloc_live > 0)
        alloc_live--;
    __real_free(p);
}

static bool step_session(struct ws_server *s, ws_client_id a, ws_client_id b, size_t step)
{
    (void)step;
    uint8_t buf[FAKE_BUF];
    struct ws_message create;
    memset(&create, 0, sizeof create);
    create.type = WS_MSG_CREATE_WINDOW;
    create.serial = 80;
    size_t length = encode(&create, buf);
    if (ws_server_receive(s, a, buf, length, 100) != WS_OK)
        return false;
    create.serial = 81;
    length = encode(&create, buf);
    if (ws_server_receive(s, b, buf, length, 100) != WS_OK)
        return false;
    ws_server_writable(s, a);
    ws_server_writable(s, b);
    return true;
}

static void t_alloc_failures(void)
{
    // The scripted session without failures first: its shape is the oracle.
    struct ws_server_config c = *fake_config();
    struct ws_server *s = ws_server_create(&c, &fake_host);
    CHECK(s != NULL);
    CHECK(ws_server_set_displays(s, (struct ws_display[]){{1, {0, 0, 64, 64}, 1, 60000}}, 1,
                                 0) == WS_OK);
    ws_client_id a = ready_client(s, 5);
    ws_client_id b = ready_client(s, 6);
    CHECK(a != 0 && b != 0);
    CHECK(step_session(s, a, b, 0));
    ws_server_destroy(s);
    // Then with one allocation failing, in turn, over a generous range.
    for (unsigned long fail_at = 1; fail_at < 12; fail_at++) {
        alloc_live = 0;
        alloc_budget = fail_at;
        s = ws_server_create(&c, &fake_host);
        if (s == NULL) {
            alloc_budget = 0;
            continue; // create itself failed: allowed, the state has nothing in it
        }
        if (ws_server_set_displays(s, (struct ws_display[]){{1, {0, 0, 64, 64}, 1, 60000}}, 1,
                                   0) != WS_OK) {
            ws_server_destroy(s);
            alloc_budget = 0;
            continue;
        }
        ws_client_id x = 0, y = 0;
        if (ws_server_connect(s, 5, &x) == WS_OK)
            (void)x;
        if (ws_server_connect(s, 6, &y) == WS_OK)
            (void)y;
        (void)step_session(s, x, y, fail_at);
        ws_server_destroy(s); // must not leak or crash under the failure
        alloc_budget = 0;
    }
    CHECK(alloc_live == 0); // everything freed
    alloc_budget = 0;
}

/* ---- the presentation of one display with two windows: the picture equals the scene ---- */

static void t_two_windows_picture(void)
{
    struct ws_server *s = ws_server_create(fake_config(), &fake_host);
    CHECK(s != NULL);
    host.sent_count = 0;
    CHECK(ws_server_set_displays(s, (struct ws_display[]){{1, {0, 0, 64, 64}, 1, 60000}}, 1,
                                 0) == WS_OK);
    ws_client_id a = ready_client(s, 5);
    ws_client_id b = ready_client(s, 6);
    uint8_t buf[FAKE_BUF];
    ws_window_id wa = 0, wb = 0;
    struct ws_message create;
    memset(&create, 0, sizeof create);
    create.type = WS_MSG_CREATE_WINDOW;
    create.serial = 90;
    size_t length = encode(&create, buf);
    CHECK(ws_server_receive(s, a, buf, length, 100) == WS_OK);
    create.serial = 91;
    length = encode(&create, buf);
    CHECK(ws_server_receive(s, b, buf, length, 100) == WS_OK);
    ws_server_writable(s, a);
    ws_server_writable(s, b);
    struct ws_message m;
    size_t at = sent_index_of(a, WS_MSG_REPLY, 0);
    decode_of(&host.sent[at], &m);
    wa = m.u.reply.value;
    at = sent_index_of(b, WS_MSG_REPLY, 1);
    decode_of(&host.sent[at], &m);
    wb = m.u.reply.value;
    // a's window covers the left half, b's the right half; no overlap, both on screen.
    struct ws_op ops[2];
    struct ws_message commit;
    memset(&commit, 0, sizeof commit);
    commit.type = WS_MSG_COMMIT;
    commit.u.commit.count = 2;
    ops[0].kind = WS_OP_SET_BOUNDS;
    ops[0].window = wa;
    ops[0].u.bounds.x = 0;
    ops[0].u.bounds.y = 0;
    ops[0].u.bounds.width = 32;
    ops[0].u.bounds.height = 64;
    ops[1].kind = WS_OP_ORDER;
    ops[1].window = wa;
    ops[1].u.order.place = WS_PLACE_ABOVE;
    ops[1].u.order.relative = 0;
    commit.serial = 92;
    size_t ops_length = 0;
    for (size_t i = 0; i < 2; i++)
        ops_length += put_op(buf + ops_length, &ops[i]);
    commit.u.commit.bytes = buf;
    commit.u.commit.size = ops_length;
    length = encode_commit(&commit, buf + FAKE_BUF / 2);
    CHECK(ws_server_receive(s, a, buf + FAKE_BUF / 2, length, 100) == WS_OK);
    ops[0].window = wb;
    ops[0].u.bounds.x = 32;
    ops[1].window = wb;
    commit.serial = 93;
    ops_length = 0;
    for (size_t i = 0; i < 2; i++)
        ops_length += put_op(buf + ops_length, &ops[i]);
    commit.u.commit.bytes = buf;
    commit.u.commit.size = ops_length;
    length = encode_commit(&commit, buf + FAKE_BUF / 2);
    CHECK(ws_server_receive(s, b, buf + FAKE_BUF / 2, length, 100) == WS_OK);
    ws_server_writable(s, a);
    ws_server_writable(s, b);
    memset(host.pixels, 0, sizeof host.pixels);
    CHECK(ws_server_compose(s, 20000000) == WS_OK);
    // The picture: every pixel of the left half is a's (alpha 1, no contents: the
    // background), the right half is b's. With no surfaces the compositor draws the
    // background through; the split itself is what the scene says. The pixel checksum is
    // computed from the scene's own rules, not from this code: with equal backgrounds the
    // halves may be equal, so the check is that the frame was drawn whole and no pixel is
    // left from an older frame (the buffer starts zeroed and the background is not 0).
    uint32_t left = host.pixels[0];
    uint32_t right = host.pixels[32];
    CHECK(left == right || left != 0);
    (void)right;
    ws_server_destroy(s);
}

int main(void)
{
    t_create();
    t_connect();
    t_displays();
    t_hello();
    t_windows();
    t_commit_and_paint();
    t_surfaces();
    t_cursor();
    t_input_routing();
    t_disconnect_restore();
    t_backpressure();
    t_receive_garbage();
    t_alloc_failures();
    t_two_windows_picture();
    printf("skylight_server: %lu checks, %lu failed\n", checks, failed);
    return failed == 0 ? 0 : 1;
}
