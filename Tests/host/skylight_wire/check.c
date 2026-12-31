/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * Host suite for the window server wire format (ws_wire.c). Expected bytes come from
 * the table in ws_wire.c and the contract in ws_wire.h, never from the code under test.
 */

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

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

static void t_put_u16(uint8_t *p, uint16_t v)
{
    p[0] = (uint8_t)(v & 0xFFu);
    p[1] = (uint8_t)((v >> 8) & 0xFFu);
}

static void t_put_u32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)(v & 0xFFu);
    p[1] = (uint8_t)((v >> 8) & 0xFFu);
    p[2] = (uint8_t)((v >> 16) & 0xFFu);
    p[3] = (uint8_t)((v >> 24) & 0xFFu);
}

static void t_put_u64(uint8_t *p, uint64_t v)
{
    t_put_u32(p, (uint32_t)(v & 0xFFFFFFFFu));
    t_put_u32(p + 4, (uint32_t)(v >> 32));
}

static void put_header(uint8_t *p, uint16_t type, uint32_t length, uint32_t serial)
{
    t_put_u32(p + 0, WS_WIRE_MAGIC);
    t_put_u16(p + 4, (uint16_t)WS_WIRE_VERSION);
    t_put_u16(p + 6, type);
    t_put_u32(p + 8, length);
    t_put_u32(p + 12, serial);
}

static float f32_of_bits(uint32_t bits)
{
    float value;

    memcpy(&value, &bits, sizeof(value));
    return value;
}

static double f64_of_bits(uint64_t bits)
{
    double value;

    memcpy(&value, &bits, sizeof(value));
    return value;
}

static bool all_bytes_are(const uint8_t *p, size_t n, uint8_t value)
{
    size_t i;

    for (i = 0; i < n; i++)
        if (p[i] != value)
            return false;
    return true;
}

static void expect_status(const void *buf, size_t len, enum ws_status want)
{
    struct ws_message out;
    struct ws_message before;
    enum ws_status got;

    memset(&out, 0xA5, sizeof(out));
    memset(&before, 0xA5, sizeof(before));
    got = ws_wire_decode(buf, len, &out);
    CHECK(got == want);
    if (want != WS_OK)
        CHECK(memcmp(&out, &before, sizeof(out)) == 0);
}

static void expect_invalid(const void *buf, size_t len)
{
    expect_status(buf, len, WS_ERR_INVALID);
}

static bool bounds_equal(struct ws_rect a, struct ws_rect b)
{
    return a.x == b.x && a.y == b.y && a.width == b.width && a.height == b.height;
}

static bool messages_equal(const struct ws_message *a, const struct ws_message *b)
{
    if (a->type != b->type || a->serial != b->serial)
        return false;
    switch (a->type) {
    case WS_MSG_HELLO:
        return a->u.hello.version_min == b->u.hello.version_min &&
               a->u.hello.version_max == b->u.hello.version_max &&
               a->u.hello.former_epoch == b->u.hello.former_epoch &&
               a->u.hello.former_client == b->u.hello.former_client &&
               memcmp(a->u.hello.former_token, b->u.hello.former_token, WS_WIRE_TOKEN_SIZE) == 0;
    case WS_MSG_WELCOME:
        return a->u.welcome.version == b->u.welcome.version &&
               a->u.welcome.client == b->u.welcome.client &&
               a->u.welcome.epoch == b->u.welcome.epoch &&
               memcmp(a->u.welcome.token, b->u.welcome.token, WS_WIRE_TOKEN_SIZE) == 0;
    case WS_MSG_RESTORE_WINDOW:
    case WS_MSG_WINDOW_CREATED:
        return a->u.ticket.window == b->u.ticket.window &&
               memcmp(a->u.ticket.ticket, b->u.ticket.ticket, WS_WIRE_TOKEN_SIZE) == 0;
    case WS_MSG_QUERY_WINDOW:
    case WS_MSG_SET_KEY_WINDOW:
        return a->u.window.window == b->u.window.window;
    case WS_MSG_REPLY:
        return a->u.reply.status == b->u.reply.status && a->u.reply.value == b->u.reply.value;
    case WS_MSG_WINDOW_INFO:
        return a->u.info.window == b->u.info.window && a->u.info.client == b->u.info.client &&
               a->u.info.pid == b->u.info.pid && bounds_equal(a->u.info.bounds, b->u.info.bounds) &&
               a->u.info.level == b->u.info.level && a->u.info.alpha == b->u.info.alpha &&
               a->u.info.flags == b->u.info.flags && a->u.info.on_screen == b->u.info.on_screen;
    case WS_MSG_EVENT:
        return a->u.event.type == b->u.event.type && a->u.event.button == b->u.event.button &&
               a->u.event.modifiers == b->u.event.modifiers &&
               a->u.event.window == b->u.event.window && a->u.event.number == b->u.event.number &&
               a->u.event.time_ns == b->u.event.time_ns && a->u.event.x == b->u.event.x &&
               a->u.event.y == b->u.event.y && a->u.event.window_x == b->u.event.window_x &&
               a->u.event.window_y == b->u.event.window_y &&
               a->u.event.delta_x == b->u.event.delta_x &&
               a->u.event.delta_y == b->u.event.delta_y &&
               a->u.event.pressure == b->u.event.pressure &&
               a->u.event.click_count == b->u.event.click_count &&
               a->u.event.key_code == b->u.event.key_code &&
               a->u.event.repeat == b->u.event.repeat && a->u.event.phase == b->u.event.phase &&
               a->u.event.momentum_phase == b->u.event.momentum_phase;
    case WS_MSG_VISIBILITY:
        return a->u.visibility.window == b->u.visibility.window &&
               a->u.visibility.visible == b->u.visibility.visible;
    case WS_MSG_SURFACE_RELEASED:
        return a->u.released.surface == b->u.released.surface &&
               a->u.released.commit_serial == b->u.released.commit_serial;
    case WS_MSG_ADD_SURFACE:
        return a->u.add_surface.surface == b->u.add_surface.surface &&
               a->u.add_surface.width == b->u.add_surface.width &&
               a->u.add_surface.height == b->u.add_surface.height &&
               a->u.add_surface.row_bytes == b->u.add_surface.row_bytes;
    case WS_MSG_SET_CURSOR:
        return a->u.cursor.shape == b->u.cursor.shape &&
               a->u.cursor.surface == b->u.cursor.surface &&
               a->u.cursor.scale == b->u.cursor.scale && a->u.cursor.hot_x == b->u.cursor.hot_x &&
               a->u.cursor.hot_y == b->u.cursor.hot_y;
    case WS_MSG_LIST_WINDOWS:
        return a->u.list.all == b->u.list.all;
    case WS_MSG_ACTIVATE:
        return a->u.activate.active == b->u.activate.active;
    case WS_MSG_DISPLAY_INFO:
        return a->u.display.id == b->u.display.id &&
               bounds_equal(a->u.display.bounds, b->u.display.bounds) &&
               a->u.display.scale == b->u.display.scale &&
               a->u.display.refresh_mhz == b->u.display.refresh_mhz;
    case WS_MSG_PRESENTED:
        return a->u.presented.commit_serial == b->u.presented.commit_serial &&
               a->u.presented.time_ns == b->u.presented.time_ns;
    case WS_MSG_REMOVE_SURFACE:
        return a->u.surface.surface == b->u.surface.surface;
    case WS_MSG_CREATE_WINDOW:
    case WS_MSG_LIST_DISPLAYS:
    case WS_MSG_DISPLAYS_CHANGED:
        return true;
    default:
        return false;
    }
}

static void roundtrip_message(const struct ws_message *m)
{
    uint8_t buf[128];
    uint8_t buf2[128];
    uint8_t dirty[128];
    size_t len;
    size_t len2;
    struct ws_message d;

    len = ws_wire_encode(m, buf, sizeof(buf));
    CHECK(len > 0);
    if (len == 0)
        return;
    CHECK(len <= sizeof(buf));
    memset(dirty, 0xCC, sizeof(dirty));
    CHECK(ws_wire_encode(m, dirty, len - 1) == 0);
    CHECK(all_bytes_are(dirty, sizeof(dirty), 0xCC));
    CHECK(ws_wire_encode(m, NULL, len) == 0);
    memset(dirty, 0xCC, sizeof(dirty));
    CHECK(ws_wire_encode(m, dirty, len) == len);
    CHECK(memcmp(dirty, buf, len) == 0);
    memset(&d, 0xA5, sizeof(d));
    CHECK(ws_wire_decode(buf, len, &d) == WS_OK);
    CHECK(messages_equal(m, &d));
    len2 = ws_wire_encode(&d, buf2, sizeof(buf2));
    CHECK(len2 == len);
    CHECK(memcmp(buf, buf2, len) == 0);
}

static void make_header_only(struct ws_message *m, uint16_t type, uint32_t serial)
{
    memset(m, 0, sizeof(*m));
    m->type = type;
    m->serial = serial;
}

static void make_messages(struct ws_message *m)
{
    unsigned i;

    memset(m, 0, sizeof(*m) * 22u);
    m[0].type = WS_MSG_HELLO;
    m[0].serial = 0x10203040;
    m[0].u.hello.version_min = 3;
    m[0].u.hello.version_max = 9;
    m[0].u.hello.former_epoch = 0x11223344;
    m[0].u.hello.former_client = 0x55667788;
    for (i = 0; i < WS_WIRE_TOKEN_SIZE; i++)
        m[0].u.hello.former_token[i] = (uint8_t)(0x10 + i);

    make_header_only(&m[1], WS_MSG_CREATE_WINDOW, 0x10203041);

    m[2].type = WS_MSG_RESTORE_WINDOW;
    m[2].serial = 0x10203042;
    m[2].u.ticket.window = 0x12345678;
    for (i = 0; i < WS_WIRE_TOKEN_SIZE; i++)
        m[2].u.ticket.ticket[i] = (uint8_t)(0x41 + i);

    m[3].type = WS_MSG_QUERY_WINDOW;
    m[3].serial = 0x10203043;
    m[3].u.window.window = 0x23456789;

    m[4].type = WS_MSG_LIST_WINDOWS;
    m[4].serial = 0x10203044;
    m[4].u.list.all = 1;

    make_header_only(&m[5], WS_MSG_LIST_DISPLAYS, 0x10203045);

    m[6].type = WS_MSG_ADD_SURFACE;
    m[6].serial = 0x10203046;
    m[6].u.add_surface.surface = 0x100;
    m[6].u.add_surface.width = 0x201;
    m[6].u.add_surface.height = 0x302;
    m[6].u.add_surface.row_bytes = 0x403;

    m[7].type = WS_MSG_REMOVE_SURFACE;
    m[7].serial = 0x10203047;
    m[7].u.surface.surface = 0x504;

    m[8].type = WS_MSG_SET_KEY_WINDOW;
    m[8].serial = 0x10203048;
    m[8].u.window.window = 0x605;

    m[9].type = WS_MSG_ACTIVATE;
    m[9].serial = 0x10203049;
    m[9].u.activate.active = 1;

    m[10].type = WS_MSG_SET_CURSOR;
    m[10].serial = 0x1020304A;
    m[10].u.cursor.shape = WS_CURSOR_SURFACE;
    m[10].u.cursor.surface = 0x706;
    m[10].u.cursor.scale = 3;
    m[10].u.cursor.hot_x = -7;
    m[10].u.cursor.hot_y = 8;

    m[11].type = WS_MSG_WELCOME;
    m[11].serial = 0x1020304B;
    m[11].u.welcome.version = WS_WIRE_VERSION;
    m[11].u.welcome.client = 0x809;
    m[11].u.welcome.epoch = 0x90A;
    for (i = 0; i < WS_WIRE_TOKEN_SIZE; i++)
        m[11].u.welcome.token[i] = (uint8_t)(0xE0 + i);

    m[12].type = WS_MSG_REPLY;
    m[12].serial = 0x1020304C;
    m[12].u.reply.status = WS_ERR_LIMIT;
    m[12].u.reply.value = 0x99887766;

    m[13].type = WS_MSG_WINDOW_INFO;
    m[13].serial = 0x1020304D;
    m[13].u.info.window = 0x11111111;
    m[13].u.info.client = 0x22222222;
    m[13].u.info.pid = 0x33333333;
    m[13].u.info.bounds.x = -100;
    m[13].u.info.bounds.y = 200;
    m[13].u.info.bounds.width = 300;
    m[13].u.info.bounds.height = 400;
    m[13].u.info.level = -5;
    m[13].u.info.alpha = 0.375f;
    m[13].u.info.flags = 0xABCDEF01;
    m[13].u.info.on_screen = 1;

    m[14].type = WS_MSG_EVENT;
    m[14].serial = 0x1020304E;
    m[14].u.event.type = WS_EVENT_SCROLL;
    m[14].u.event.button = 2;
    m[14].u.event.modifiers = WS_MOD_SHIFT | WS_MOD_FUNCTION;
    m[14].u.event.window = 0x44444444;
    m[14].u.event.number = 0x55555555;
    m[14].u.event.time_ns = 0x0102030405060708ULL;
    m[14].u.event.x = 1.5;
    m[14].u.event.y = -2.25;
    m[14].u.event.window_x = 3.125;
    m[14].u.event.window_y = -4.5;
    m[14].u.event.delta_x = 5.0;
    m[14].u.event.delta_y = -6.75;
    m[14].u.event.pressure = 0.5f;
    m[14].u.event.click_count = 7;
    m[14].u.event.key_code = 0xAB;
    m[14].u.event.repeat = 1;
    m[14].u.event.phase = 0x5A;
    m[14].u.event.momentum_phase = 0xA5;

    m[15].type = WS_MSG_VISIBILITY;
    m[15].serial = 0x1020304F;
    m[15].u.visibility.window = 0x66666666;
    m[15].u.visibility.visible = 1;

    m[16].type = WS_MSG_SURFACE_RELEASED;
    m[16].serial = 0x10203050;
    m[16].u.released.surface = 0x77777777;
    m[16].u.released.commit_serial = 0x88888888;

    m[17].type = WS_MSG_PRESENTED;
    m[17].serial = 0x10203051;
    m[17].u.presented.commit_serial = 0x99999999;
    m[17].u.presented.time_ns = 0xA1A2A3A4A5A6A7A8ULL;

    m[18].type = WS_MSG_DISPLAY_INFO;
    m[18].serial = 0x10203052;
    m[18].u.display.id = 0x1234;
    m[18].u.display.bounds.x = -11;
    m[18].u.display.bounds.y = 22;
    m[18].u.display.bounds.width = 33;
    m[18].u.display.bounds.height = 44;
    m[18].u.display.scale = 2;
    m[18].u.display.refresh_mhz = 60000;

    make_header_only(&m[19], WS_MSG_DISPLAYS_CHANGED, 0x10203053);

    m[20].type = WS_MSG_HELLO;
    m[20].serial = 0;
    m[20].u.hello.version_min = 5;
    m[20].u.hello.version_max = 5;
    m[20].u.hello.former_epoch = 0;
    m[20].u.hello.former_client = 0;

    m[21].type = WS_MSG_WINDOW_CREATED;
    m[21].serial = 0x10203055;
    m[21].u.ticket.window = 0x07000001;
    for (i = 0; i < WS_WIRE_TOKEN_SIZE; i++)
        m[21].u.ticket.ticket[i] = (uint8_t)(0x71 + i);
}

static void test_hand_bytes(void)
{
    // HELLO, 60 bytes, written by hand from the table in ws_wire.c.
    static const uint8_t hello_bytes[60] = {
        0x57, 0x53, 0x56, 0x31, //  0 magic "WSV1"
        0x03, 0x00,             //  4 version 3
        0x01, 0x00,             //  6 type HELLO
        0x3c, 0x00, 0x00, 0x00, //  8 length 60
        0x44, 0x33, 0x22, 0x11, // 12 serial 0x11223344
        0x01, 0x00,             // 16 version_min 1
        0x03, 0x00,             // 18 version_max 3
        0xd4, 0xc3, 0xb2, 0xa1, // 20 former_epoch 0xA1B2C3D4
        0x88, 0x77, 0x66, 0x55, // 24 former_client 0x55667788
        0xe1, 0xe2, 0xe3, 0xe4, // 28 former_token, 32 bytes
        0xe5, 0xe6, 0xe7, 0xe8, 0xe9, 0xea, 0xeb, 0xec, 0xed, 0xee, 0xef, 0xf0, 0xf1, 0xf2,
        0xf3, 0xf4, 0xf5, 0xf6, 0xf7, 0xf8, 0xf9, 0xfa, 0xfb, 0xfc, 0xfd, 0xfe, 0xff, 0x00};
    // COMMIT of two changes: SET_BOUNDS and SET_SURFACE, 100 bytes.
    static const uint8_t commit_bytes[100] = {
        0x57, 0x53, 0x56, 0x31, //   0 magic
        0x03, 0x00,             //   4 version 3
        0x04, 0x00,             //   6 type COMMIT
        0x64, 0x00, 0x00, 0x00, //   8 length 100
        0xef, 0xbe, 0xad, 0xde, //  12 serial 0xDEADBEEF
        0x02, 0x00, 0x00, 0x00, //  16 count 2
        // op 0 at 20: SET_BOUNDS(1), window 0x01020304, bounds -2, 300, 400, 200
        0x01, 0x00,             //  20 kind 1
        0x00, 0x00,             //  22 reserved
        0x04, 0x03, 0x02, 0x01, //  24 window
        0xfe, 0xff, 0xff, 0xff, //  28 x -2
        0x2c, 0x01, 0x00, 0x00, //  32 y 300
        0x90, 0x01, 0x00, 0x00, //  36 width 400
        0xc8, 0x00, 0x00, 0x00, //  40 height 200
        0, 0, 0, 0, 0, 0, 0, 0, //  44..51 unused
        0, 0, 0, 0, 0, 0, 0, 0, //  52..59 unused
        // op 1 at 60: SET_SURFACE(6), window 0x0A0B0C0D, surface 7, 640x480,
        // damage -1, 2, 3, 4
        0x06, 0x00,             //  60 kind 6
        0x00, 0x00,             //  62 reserved
        0x0d, 0x0c, 0x0b, 0x0a, //  64 window
        0x07, 0x00, 0x00, 0x00, //  68 surface 7
        0x80, 0x02, 0x00, 0x00, //  72 width 640
        0xe0, 0x01, 0x00, 0x00, //  76 height 480
        0xff, 0xff, 0xff, 0xff, //  80 damage.x -1
        0x02, 0x00, 0x00, 0x00, //  84 damage.y 2
        0x03, 0x00, 0x00, 0x00, //  88 damage.width 3
        0x04, 0x00, 0x00, 0x00, //  92 damage.height 4
        0, 0, 0, 0              //  96..99 unused
    };
    struct ws_message m;
    struct ws_message out;
    struct ws_op op;
    uint8_t buf[128];
    size_t len;
    size_t off;
    size_t i;

    memset(&m, 0, sizeof(m));
    m.type = WS_MSG_HELLO;
    m.serial = 0x11223344;
    m.u.hello.version_min = 1;
    m.u.hello.version_max = 3;
    m.u.hello.former_epoch = 0xA1B2C3D4;
    m.u.hello.former_client = 0x55667788;
    for (i = 0; i < WS_WIRE_TOKEN_SIZE; i++)
        m.u.hello.former_token[i] = 0xE1 + (uint8_t)i;
    len = ws_wire_encode(&m, buf, sizeof(buf));
    CHECK(len == sizeof(hello_bytes));
    CHECK(memcmp(buf, hello_bytes, sizeof(hello_bytes)) == 0);
    CHECK(ws_wire_decode(hello_bytes, sizeof(hello_bytes), &out) == WS_OK);
    CHECK(messages_equal(&m, &out));

    memset(&out, 0, sizeof(out));
    CHECK(ws_wire_decode(commit_bytes, sizeof(commit_bytes), &out) == WS_OK);
    CHECK(out.type == WS_MSG_COMMIT);
    CHECK(out.serial == 0xDEADBEEF);
    CHECK(out.u.commit.count == 2);
    CHECK(out.u.commit.size == 80);
    CHECK(out.u.commit.bytes == commit_bytes + 20);
    off = 0;
    CHECK(ws_wire_next_op(&out, &off, &op));
    CHECK(off == 40);
    CHECK(op.kind == WS_OP_SET_BOUNDS);
    CHECK(op.window == 0x01020304);
    CHECK(op.u.bounds.x == -2);
    CHECK(op.u.bounds.y == 300);
    CHECK(op.u.bounds.width == 400);
    CHECK(op.u.bounds.height == 200);
    CHECK(ws_wire_next_op(&out, &off, &op));
    CHECK(off == 80);
    CHECK(op.kind == WS_OP_SET_SURFACE);
    CHECK(op.window == 0x0A0B0C0D);
    CHECK(op.u.contents.surface == 7);
    CHECK(op.u.contents.width == 640);
    CHECK(op.u.contents.height == 480);
    CHECK(op.u.contents.damage.x == -1);
    CHECK(op.u.contents.damage.y == 2);
    CHECK(op.u.contents.damage.width == 3);
    CHECK(op.u.contents.damage.height == 4);
    CHECK(!ws_wire_next_op(&out, &off, &op));

    // Writing a COMMIT is the writer's work; encode refuses it.
    CHECK(ws_wire_encode(&out, buf, sizeof(buf)) == 0);
    {
        struct ws_commit_writer w;
        struct ws_op ops[2];

        memset(ops, 0, sizeof(ops));
        ops[0].kind = WS_OP_SET_BOUNDS;
        ops[0].window = 0x01020304;
        ops[0].u.bounds.x = -2;
        ops[0].u.bounds.y = 300;
        ops[0].u.bounds.width = 400;
        ops[0].u.bounds.height = 200;
        ops[1].kind = WS_OP_SET_SURFACE;
        ops[1].window = 0x0A0B0C0D;
        ops[1].u.contents.surface = 7;
        ops[1].u.contents.width = 640;
        ops[1].u.contents.height = 480;
        ops[1].u.contents.damage.x = -1;
        ops[1].u.contents.damage.y = 2;
        ops[1].u.contents.damage.width = 3;
        ops[1].u.contents.damage.height = 4;
        memset(buf, 0xCC, sizeof(buf));
        ws_commit_begin(&w, buf, sizeof(buf), 0xDEADBEEF);
        CHECK(ws_commit_add(&w, &ops[0]));
        CHECK(ws_commit_add(&w, &ops[1]));
        CHECK(ws_commit_end(&w) == sizeof(commit_bytes));
        CHECK(memcmp(buf, commit_bytes, sizeof(commit_bytes)) == 0);
    }
}

static void test_roundtrip_all_types(void)
{
    struct ws_message m[22];
    uint8_t buf[128];
    struct ws_message out;
    unsigned i;

    make_messages(m);
    for (i = 0; i < 22; i++)
        roundtrip_message(&m[i]);

    // Every event type, reply status, cursor shape and list flag there and back.
    for (i = 0; i < 12; i++) {
        struct ws_message e;

        memset(&e, 0, sizeof(e));
        e.type = WS_MSG_EVENT;
        e.serial = 0x30 + i;
        e.u.event.type = (uint16_t)(i + 1);
        roundtrip_message(&e);
    }
    for (i = 0; i <= 8; i++) {
        struct ws_message r;

        memset(&r, 0, sizeof(r));
        r.type = WS_MSG_REPLY;
        r.serial = 0x50 + i;
        r.u.reply.status = i;
        r.u.reply.value = 0x1000 + i;
        roundtrip_message(&r);
    }
    for (i = 0; i <= 2; i++) {
        struct ws_message c;

        memset(&c, 0, sizeof(c));
        c.type = WS_MSG_SET_CURSOR;
        c.serial = 0x70 + i;
        c.u.cursor.shape = i;
        if (i == WS_CURSOR_SURFACE) {
            c.u.cursor.surface = 0x11;
            c.u.cursor.scale = 4;
            c.u.cursor.hot_x = -1;
            c.u.cursor.hot_y = 2;
        }
        roundtrip_message(&c);
    }
    memset(&m[4], 0, sizeof(m[4]));
    m[4].type = WS_MSG_LIST_WINDOWS;
    m[4].serial = 0x80;
    m[4].u.list.all = 0;
    roundtrip_message(&m[4]);
    memset(&m[9], 0, sizeof(m[9]));
    m[9].type = WS_MSG_ACTIVATE;
    m[9].serial = 0x81;
    m[9].u.activate.active = 0;
    roundtrip_message(&m[9]);
    memset(&m[15], 0, sizeof(m[15]));
    m[15].type = WS_MSG_VISIBILITY;
    m[15].serial = 0x82;
    m[15].u.visibility.visible = 0;
    roundtrip_message(&m[15]);

    // Header version is 3 for every message.
    make_messages(m);
    CHECK(ws_wire_encode(&m[0], buf, sizeof(buf)) == 60);
    CHECK(buf[4] == 3 && buf[5] == 0);
    CHECK(ws_wire_encode(&m[11], buf, sizeof(buf)) == 60);
    CHECK(buf[4] == 3 && buf[5] == 0);
    CHECK(ws_wire_encode(&m[12], buf, sizeof(buf)) == 24);
    CHECK(buf[4] == 3 && buf[5] == 0);
    // Serial order and serial 0 are not checked by the wire.
    memset(&out, 0, sizeof(out));
    CHECK(ws_wire_decode(buf, 24, &out) == WS_OK);
}

static void fill_seven_ops(struct ws_op *ops)
{
    memset(ops, 0, sizeof(*ops) * 7u);
    ops[0].kind = WS_OP_SET_BOUNDS;
    ops[0].window = 0x101;
    ops[0].u.bounds.x = -1;
    ops[0].u.bounds.y = 2;
    ops[0].u.bounds.width = -3;
    ops[0].u.bounds.height = 4;
    ops[1].kind = WS_OP_SET_LEVEL;
    ops[1].window = 0x102;
    ops[1].u.level = -0x12345678;
    ops[2].kind = WS_OP_ORDER;
    ops[2].window = 0x103;
    ops[2].u.order.place = WS_PLACE_BELOW;
    ops[2].u.order.relative = 0x104;
    ops[3].kind = WS_OP_SET_ALPHA;
    ops[3].window = 0x105;
    ops[3].u.alpha = 0.25f;
    ops[4].kind = WS_OP_SET_FLAGS;
    ops[4].window = 0x106;
    ops[4].u.flags = 0xF0F0F0F0u;
    ops[5].kind = WS_OP_SET_SURFACE;
    ops[5].window = 0x107;
    ops[5].u.contents.surface = 0x108;
    ops[5].u.contents.width = 100;
    ops[5].u.contents.height = 200;
    ops[5].u.contents.damage.x = -5;
    ops[5].u.contents.damage.y = -6;
    ops[5].u.contents.damage.width = 7;
    ops[5].u.contents.damage.height = 8;
    ops[6].kind = WS_OP_DESTROY;
    ops[6].window = 0x109;
}

static bool ops_equal(const struct ws_op *a, const struct ws_op *b)
{
    if (a->kind != b->kind || a->window != b->window)
        return false;
    switch (a->kind) {
    case WS_OP_SET_BOUNDS:
        return bounds_equal(a->u.bounds, b->u.bounds);
    case WS_OP_SET_LEVEL:
        return a->u.level == b->u.level;
    case WS_OP_ORDER:
        return a->u.order.place == b->u.order.place && a->u.order.relative == b->u.order.relative;
    case WS_OP_SET_ALPHA:
        return a->u.alpha == b->u.alpha;
    case WS_OP_SET_FLAGS:
        return a->u.flags == b->u.flags;
    case WS_OP_SET_SURFACE:
        return a->u.contents.surface == b->u.contents.surface &&
               a->u.contents.width == b->u.contents.width &&
               a->u.contents.height == b->u.contents.height &&
               bounds_equal(a->u.contents.damage, b->u.contents.damage);
    case WS_OP_DESTROY:
        return true;
    default:
        return false;
    }
}

static void test_commit_ops(void)
{
    struct ws_op ops[7];
    uint8_t buf[512];
    uint8_t buf2[512];
    struct ws_commit_writer w;
    struct ws_message out;
    struct ws_op got;
    size_t off;
    unsigned i;

    fill_seven_ops(ops);
    ws_commit_begin(&w, buf, sizeof(buf), 0x55AA55AA);
    for (i = 0; i < 7; i++)
        CHECK(ws_commit_add(&w, &ops[i]));
    CHECK(ws_commit_end(&w) == 20 + 40 * 7);
    CHECK(ws_wire_decode(buf, 300, &out) == WS_OK);
    CHECK(out.type == WS_MSG_COMMIT);
    CHECK(out.serial == 0x55AA55AA);
    CHECK(out.u.commit.count == 7);
    CHECK(out.u.commit.size == 280);
    off = 0;
    for (i = 0; i < 7; i++) {
        memset(&got, 0xEE, sizeof(got));
        CHECK(ws_wire_next_op(&out, &off, &got));
        CHECK(off == (size_t)(i + 1) * 40);
        CHECK(ops_equal(&ops[i], &got));
    }
    CHECK(off == 280);
    CHECK(!ws_wire_next_op(&out, &off, &got));

    // Decoded commit written again gives the same bytes.
    ws_commit_begin(&w, buf2, sizeof(buf2), out.serial);
    off = 0;
    while (ws_wire_next_op(&out, &off, &got))
        CHECK(ws_commit_add(&w, &got));
    CHECK(ws_commit_end(&w) == 300);
    CHECK(memcmp(buf, buf2, 300) == 0);

    // Place values and finite alpha extremes.
    {
        struct ws_op alt[5];

        memset(alt, 0, sizeof(alt));
        alt[0].kind = WS_OP_ORDER;
        alt[0].u.order.place = WS_PLACE_OUT;
        alt[1].kind = WS_OP_ORDER;
        alt[1].u.order.place = WS_PLACE_ABOVE;
        alt[1].u.order.relative = 0xFFFFFFFFu;
        alt[2].kind = WS_OP_ORDER;
        alt[2].u.order.place = WS_PLACE_BELOW;
        alt[2].u.order.relative = 1;
        alt[3].kind = WS_OP_SET_ALPHA;
        alt[3].u.alpha = 0.0f;
        alt[4].kind = WS_OP_SET_ALPHA;
        alt[4].u.alpha = -0.0f;
        ws_commit_begin(&w, buf, sizeof(buf), 1);
        for (i = 0; i < 5; i++)
            CHECK(ws_commit_add(&w, &alt[i]));
        CHECK(ws_commit_end(&w) == 20 + 40 * 5);
        CHECK(ws_wire_decode(buf, 220, &out) == WS_OK);
        off = 0;
        for (i = 0; i < 5; i++) {
            CHECK(ws_wire_next_op(&out, &off, &got));
            CHECK(ops_equal(&alt[i], &got));
        }
    }
    {
        // Subnormal and largest finite alpha are accepted.
        uint8_t one[60];

        fill_seven_ops(ops);
        ws_commit_begin(&w, buf, sizeof(buf), 7);
        CHECK(ws_commit_add(&w, &ops[3]));
        CHECK(ws_commit_end(&w) == 60);
        t_put_u32(one + 20 + 8, 0x00000001u);
        memcpy(one, buf, 60);
        t_put_u32(one + 20 + 8, 0x00000001u);
        CHECK(ws_wire_decode(one, 60, &out) == WS_OK);
        off = 0;
        CHECK(ws_wire_next_op(&out, &off, &got));
        CHECK(got.u.alpha == f32_of_bits(0x00000001u));
        t_put_u32(one + 20 + 8, 0x7F7FFFFFu);
        CHECK(ws_wire_decode(one, 60, &out) == WS_OK);
        off = 0;
        CHECK(ws_wire_next_op(&out, &off, &got));
        CHECK(got.u.alpha == f32_of_bits(0x7F7FFFFFu));
    }
}

struct sample {
    uint8_t bytes[128];
    size_t length;
};

static size_t build_samples(struct sample *samples)
{
    struct ws_message m[22];
    struct ws_op ops[7];
    struct ws_commit_writer w;
    unsigned i;
    size_t n = 0;

    make_messages(m);
    for (i = 0; i < 22; i++) {
        size_t len = ws_wire_encode(&m[i], samples[n].bytes, sizeof(samples[n].bytes));

        CHECK(len > 0);
        samples[n].length = len;
        n++;
    }
    fill_seven_ops(ops);
    ws_commit_begin(&w, samples[n].bytes, sizeof(samples[n].bytes), 0x1234);
    CHECK(ws_commit_add(&w, &ops[0]));
    CHECK(ws_commit_add(&w, &ops[1]));
    samples[n].length = ws_commit_end(&w);
    CHECK(samples[n].length == 100);
    n++;
    return n;
}

static void test_cuts(void)
{
    struct sample samples[23];
    size_t n = build_samples(samples);
    size_t s;

    for (s = 0; s < n; s++) {
        size_t full = samples[s].length;
        size_t cut;

        for (cut = 0; cut < full; cut++) {
            uint8_t *heap = malloc(cut == 0 ? 1 : cut);

            CHECK(heap != NULL);
            if (heap == NULL)
                continue;
            memcpy(heap, samples[s].bytes, cut);
            expect_status(heap, cut, WS_ERR_TRUNCATED);
            if (cut >= WS_WIRE_HEADER_SIZE) {
                t_put_u32(heap + 8, (uint32_t)cut);
                expect_invalid(heap, cut);
            }
            free(heap);
        }
    }
}

static bool op_unused(unsigned kind, unsigned off)
{
    if (off == 2 || off == 3)
        return true;
    switch (kind) {
    case WS_OP_SET_BOUNDS:
        return off >= 24;
    case WS_OP_SET_LEVEL:
        return off >= 12;
    case WS_OP_ORDER:
        return off >= 16;
    case WS_OP_SET_ALPHA:
        return off >= 12;
    case WS_OP_SET_FLAGS:
        return off >= 12;
    case WS_OP_SET_SURFACE:
        return off >= 36;
    case WS_OP_DESTROY:
        return off >= 8;
    default:
        return false;
    }
}

static void test_unused_bytes(void)
{
    struct ws_message m;
    uint8_t buf[128];
    uint8_t copy[320];
    size_t len;
    uint8_t commit[320];
    struct ws_op ops[7];
    struct ws_commit_writer w;
    unsigned i;
    unsigned off;

    memset(&m, 0, sizeof(m));
    m.type = WS_MSG_WELCOME;
    m.serial = 1;
    m.u.welcome.version = WS_WIRE_VERSION;
    m.u.welcome.client = 2;
    m.u.welcome.epoch = 3;
    for (i = 0; i < WS_WIRE_TOKEN_SIZE; i++)
        m.u.welcome.token[i] = (uint8_t)(0xA0 + i);
    len = ws_wire_encode(&m, buf, sizeof(buf));
    CHECK(len == 60);
    CHECK(buf[18] == 0 && buf[19] == 0);
    for (i = 0; i < WS_WIRE_TOKEN_SIZE; i++)
        CHECK(buf[28 + i] == 0xA0 + i);
    for (off = 18; off < 20; off++) {
        memcpy(copy, buf, len);
        copy[off] = 1;
        expect_invalid(copy, len);
    }
    // A WELCOME's token is opaque bytes: every value decodes, nothing is canonical.
    for (off = 28; off < 60; off++) {
        memcpy(copy, buf, len);
        copy[off] ^= 0x01;
        CHECK(ws_wire_decode(copy, len, &m) == WS_OK);
    }

    memset(&m, 0, sizeof(m));
    m.type = WS_MSG_PRESENTED;
    m.serial = 2;
    m.u.presented.commit_serial = 3;
    m.u.presented.time_ns = 4;
    len = ws_wire_encode(&m, buf, sizeof(buf));
    CHECK(len == 32);
    CHECK(all_bytes_are(buf + 20, 4, 0));
    for (off = 20; off < 24; off++) {
        memcpy(copy, buf, len);
        copy[off] = 1;
        expect_invalid(copy, len);
    }

    memset(&m, 0, sizeof(m));
    m.type = WS_MSG_EVENT;
    m.serial = 3;
    m.u.event.type = WS_EVENT_MOUSE_DOWN;
    m.u.event.number = 1;
    len = ws_wire_encode(&m, buf, sizeof(buf));
    CHECK(len == 100);
    CHECK(buf[99] == 0);
    memcpy(copy, buf, len);
    copy[99] = 1;
    expect_invalid(copy, len);

    fill_seven_ops(ops);
    ws_commit_begin(&w, commit, sizeof(commit), 9);
    for (i = 0; i < 7; i++)
        CHECK(ws_commit_add(&w, &ops[i]));
    CHECK(ws_commit_end(&w) == 300);
    for (i = 0; i < 7; i++) {
        bool clean = true;
        size_t base = 20 + (size_t)i * 40;

        for (off = 0; off < 40; off++) {
            if (!op_unused(ops[i].kind, off))
                continue;
            if (commit[base + off] != 0)
                clean = false;
            memcpy(copy, commit, 300);
            copy[base + off] = 1;
            expect_invalid(copy, 300);
        }
        CHECK(clean);
    }
}

static void test_limits(void)
{
    static uint8_t opsbuf[40980];
    static uint8_t overbuf[41020];
    static uint8_t huge[65537];
    struct ws_commit_writer w;
    struct ws_message out;
    struct ws_op op;
    struct ws_op single;
    size_t off;
    unsigned i;
    uint8_t small[64];
    uint8_t header[32];

    // Empty commit is valid.
    ws_commit_begin(&w, small, sizeof(small), 0x12345678);
    CHECK(ws_commit_end(&w) == 20);
    CHECK(ws_wire_decode(small, 20, &out) == WS_OK);
    CHECK(out.u.commit.count == 0);
    CHECK(out.u.commit.size == 0);
    off = 0;
    CHECK(!ws_wire_next_op(&out, &off, &op));
    CHECK(ws_wire_encode(&out, header, sizeof(header)) == 0);

    // Writer needs 20 bytes; 19 and no buffer fail.
    ws_commit_begin(&w, small, 19, 1);
    CHECK(ws_commit_end(&w) == 0);
    ws_commit_begin(&w, NULL, 100, 1);
    CHECK(ws_commit_end(&w) == 0);

    // 1024 ops accepted, 1025th refused by the writer.
    memset(&single, 0, sizeof(single));
    single.kind = WS_OP_SET_LEVEL;
    ws_commit_begin(&w, opsbuf, sizeof(opsbuf), 5);
    for (i = 0; i < WS_WIRE_MAX_OPS; i++) {
        single.window = i;
        single.u.level = (int32_t)i;
        if (!ws_commit_add(&w, &single))
            CHECK(false);
    }
    CHECK(ws_commit_end(&w) == 40980);
    CHECK(ws_wire_decode(opsbuf, 40980, &out) == WS_OK);
    CHECK(out.u.commit.count == WS_WIRE_MAX_OPS);
    off = 0;
    for (i = 0; i < WS_WIRE_MAX_OPS; i++) {
        if (!ws_wire_next_op(&out, &off, &op))
            CHECK(false);
        if (op.window != i || op.u.level != (int32_t)i)
            CHECK(false);
    }
    CHECK(off == 40960);
    CHECK(!ws_wire_next_op(&out, &off, &op));
    CHECK(!ws_commit_add(&w, &single));
    CHECK(ws_commit_end(&w) == 0);

    // One past the op limit in a hand-built message is WS_ERR_LIMIT.
    put_header(overbuf, WS_MSG_COMMIT, 41020, 1);
    t_put_u32(overbuf + 16, 1025);
    memset(overbuf + 20, 0, 41000);
    expect_status(overbuf, 41020, WS_ERR_LIMIT);
    // The count is checked before the ops fit: length 20 with count 1025 is LIMIT.
    put_header(header, WS_MSG_COMMIT, 20, 1);
    t_put_u32(header + 16, 1025);
    expect_status(header, 20, WS_ERR_LIMIT);
    // count 1024 with no room for ops is INVALID, not LIMIT.
    t_put_u32(header + 16, 1024);
    expect_invalid(header, 20);

    // Capacity one short fails the last op and end returns 0.
    ws_commit_begin(&w, opsbuf, sizeof(opsbuf) - 1, 5);
    for (i = 0; i < WS_WIRE_MAX_OPS; i++) {
        single.window = i;
        if (i < WS_WIRE_MAX_OPS - 1) {
            if (!ws_commit_add(&w, &single))
                CHECK(false);
        }
        else {
            CHECK(!ws_commit_add(&w, &single));
        }
    }
    CHECK(ws_commit_end(&w) == 0);

    // Writer refuses the 1025th op even when the buffer has room.
    ws_commit_begin(&w, overbuf, sizeof(overbuf), 5);
    for (i = 0; i < WS_WIRE_MAX_OPS; i++) {
        single.window = i;
        if (!ws_commit_add(&w, &single))
            CHECK(false);
    }
    CHECK(!ws_commit_add(&w, &single));
    CHECK(ws_commit_end(&w) == 0);

    // Message length limit: 65536 passes the header limit, 65537 is LIMIT.
    put_header(huge, WS_MSG_CREATE_WINDOW, 65536, 1);
    expect_invalid(huge, 65536);
    put_header(huge, WS_MSG_CREATE_WINDOW, 65537, 1);
    expect_status(huge, 65537, WS_ERR_LIMIT);
    expect_status(huge, 16, WS_ERR_LIMIT);
    put_header(huge, WS_MSG_CREATE_WINDOW, 65536, 1);
    expect_status(huge, 16, WS_ERR_TRUNCATED);
    put_header(huge, WS_MSG_CREATE_WINDOW, 70000, 1);
    expect_status(huge, 16, WS_ERR_LIMIT);
}

static void test_header_checks(void)
{
    static const uint8_t hello_bytes[60] = {
        0x57, 0x53, 0x56, 0x31, 0x03, 0x00, 0x01, 0x00, 0x3c, 0x00, 0x00, 0x00, 0x44, 0x33, 0x22,
        0x11, 0x01, 0x00, 0x03, 0x00, 0xd4, 0xc3, 0xb2, 0xa1, 0x88, 0x77, 0x66, 0x55, 1,    2,
        3,    4,    5,    6,    7,    8,    9,    10,   11,   12,   13,   14,   15,   16,   17,
        18,   19,   20,   21,   22,   23,   24,   25,   26,   27,   28,   29,   30,   31,   32};
    uint8_t buf[80];
    size_t i;

    for (i = 0; i < 16; i++) {
        memset(buf, 0, sizeof(buf));
        expect_status(buf, i, WS_ERR_TRUNCATED);
    }
    expect_status(hello_bytes, 15, WS_ERR_TRUNCATED);

    memcpy(buf, hello_bytes, 60);
    buf[0] ^= 1;
    expect_invalid(buf, 60);

    memcpy(buf, hello_bytes, 60);
    t_put_u16(buf + 4, 4);
    expect_status(buf, 60, WS_ERR_VERSION);
    t_put_u16(buf + 4, 1);
    expect_status(buf, 60, WS_ERR_VERSION);
    t_put_u16(buf + 4, 0);
    expect_status(buf, 60, WS_ERR_VERSION);

    // Magic before version, version before limit, limit before truncated.
    memcpy(buf, hello_bytes, 60);
    buf[0] ^= 1;
    t_put_u16(buf + 4, 4);
    expect_invalid(buf, 60);
    memcpy(buf, hello_bytes, 60);
    t_put_u16(buf + 4, 4);
    t_put_u32(buf + 8, 70000);
    expect_status(buf, 60, WS_ERR_VERSION);

    // The token and former_epoch go together, and the check sees the whole 60 bytes.
    memcpy(buf, hello_bytes, 60);
    memset(buf + 20, 0, 4); // former_epoch 0, token still set
    expect_invalid(buf, 60);
    memcpy(buf, hello_bytes, 60);
    memset(buf + 28, 0, 32); // former_epoch set, token all zero
    expect_invalid(buf, 60);
    CHECK(ws_wire_decode(hello_bytes, 60, &(struct ws_message){0}) == WS_OK);

    put_header(buf, WS_MSG_CREATE_WINDOW, 70000, 1);
    expect_status(buf, 16, WS_ERR_LIMIT);

    put_header(buf, WS_MSG_CREATE_WINDOW, 20, 1);
    expect_status(buf, 16, WS_ERR_TRUNCATED);

    put_header(buf, WS_MSG_CREATE_WINDOW, 12, 1);
    expect_status(buf, 16, WS_ERR_INVALID);

    put_header(buf, 0x200, 16, 1);
    expect_invalid(buf, 16);
    put_header(buf, 0, 16, 1);
    expect_invalid(buf, 16);
    put_header(buf, 13, 16, 1);
    expect_invalid(buf, 16);
    put_header(buf, 0xFF, 16, 1);
    expect_invalid(buf, 16);
    put_header(buf, 0x10A, 16, 1);
    expect_invalid(buf, 16);
}

static void test_rejections(void)
{
    struct ws_message m;
    uint8_t buf[256];
    uint8_t copy[256];
    size_t len;
    unsigned i;
    size_t off;

    // Payload size one short and one long for every fixed-size type.
    {
        static const uint16_t types[] = {
            WS_MSG_HELLO,          WS_MSG_RESTORE_WINDOW, WS_MSG_QUERY_WINDOW,
            WS_MSG_LIST_WINDOWS,   WS_MSG_ADD_SURFACE,    WS_MSG_REMOVE_SURFACE,
            WS_MSG_SET_KEY_WINDOW, WS_MSG_ACTIVATE,       WS_MSG_SET_CURSOR,
            WS_MSG_WELCOME,        WS_MSG_REPLY,          WS_MSG_WINDOW_INFO,
            WS_MSG_EVENT,          WS_MSG_VISIBILITY,     WS_MSG_SURFACE_RELEASED,
            WS_MSG_PRESENTED,      WS_MSG_DISPLAY_INFO,   WS_MSG_WINDOW_CREATED};
        static const uint32_t sizes[] = {60, 52, 20, 20,  32, 20, 20, 20, 36,
                                         60, 24, 60, 100, 24, 24, 32, 44, 52};
        static const uint16_t header_only[] = {WS_MSG_CREATE_WINDOW, WS_MSG_LIST_DISPLAYS,
                                               WS_MSG_DISPLAYS_CHANGED};

        for (i = 0; i < sizeof(types) / sizeof(types[0]); i++) {
            put_header(buf, types[i], sizes[i] - 1, 1);
            expect_invalid(buf, sizes[i] - 1);
            put_header(buf, types[i], sizes[i] + 1, 1);
            memset(buf + 16, 0, 110);
            expect_invalid(buf, sizes[i] + 1);
        }
        for (i = 0; i < sizeof(header_only) / sizeof(header_only[0]); i++) {
            put_header(buf, header_only[i], 16, 1);
            expect_status(buf, 16, WS_OK);
            put_header(buf, header_only[i], 20, 1);
            memset(buf + 16, 0, 4);
            expect_invalid(buf, 20);
        }
        put_header(buf, WS_MSG_COMMIT, 16, 1);
        expect_invalid(buf, 16);
        put_header(buf, WS_MSG_COMMIT, 19, 1);
        expect_invalid(buf, 19);
        put_header(buf, WS_MSG_COMMIT, 21, 1);
        memset(buf + 16, 0, 5);
        expect_invalid(buf, 21);
        put_header(buf, WS_MSG_COMMIT, 60, 1);
        t_put_u32(buf + 16, 1);
        memset(buf + 20, 0, 40);
        // A zero op record has kind 0, unknown.
        expect_invalid(buf, 60);
        put_header(buf, WS_MSG_COMMIT, 100, 1);
        t_put_u32(buf + 16, 1);
        memset(buf + 20, 0, 80);
        expect_invalid(buf, 100);
    }

    // HELLO version_min above version_max.
    memset(&m, 0, sizeof(m));
    m.type = WS_MSG_HELLO;
    m.serial = 1;
    m.u.hello.version_min = 4;
    m.u.hello.version_max = 3;
    len = ws_wire_encode(&m, buf, sizeof(buf));
    CHECK(len == 0);
    put_header(buf, WS_MSG_HELLO, 60, 1);
    memset(buf + 16, 0, 44);
    t_put_u16(buf + 16, 4);
    t_put_u16(buf + 18, 3);
    expect_invalid(buf, 60);
    // min == max and min == max == 0 are valid on the wire.
    t_put_u16(buf + 16, 0);
    t_put_u16(buf + 18, 0);
    expect_status(buf, 60, WS_OK);

    // WELCOME version other than 3.
    memset(&m, 0, sizeof(m));
    m.type = WS_MSG_WELCOME;
    m.u.welcome.version = 1;
    m.u.welcome.client = 1;
    m.u.welcome.epoch = 1;
    CHECK(ws_wire_encode(&m, buf, sizeof(buf)) == 0);
    put_header(buf, WS_MSG_WELCOME, 60, 1);
    memset(buf + 16, 0, 44);
    t_put_u16(buf + 16, 1);
    expect_invalid(buf, 60);
    t_put_u16(buf + 16, 0);
    expect_invalid(buf, 60);
    t_put_u16(buf + 16, 2);
    expect_invalid(buf, 60);
    t_put_u16(buf + 16, 3);
    expect_status(buf, 60, WS_OK);

    // REPLY status enumeration.
    memset(&m, 0, sizeof(m));
    m.type = WS_MSG_REPLY;
    m.u.reply.status = WS_ERR_OFFLINE + 1;
    CHECK(ws_wire_encode(&m, buf, sizeof(buf)) == 0);
    put_header(buf, WS_MSG_REPLY, 24, 1);
    t_put_u32(buf + 16, WS_ERR_OFFLINE + 1);
    t_put_u32(buf + 20, 0);
    expect_invalid(buf, 24);
    t_put_u32(buf + 16, 0xFFFFFFFFu);
    expect_invalid(buf, 24);
    for (i = 0; i <= 8; i++) {
        t_put_u32(buf + 16, i);
        expect_status(buf, 24, WS_OK);
    }

    // WINDOW_INFO flags and bounds are not checked; alpha finite and on_screen flag are.
    memset(&m, 0, sizeof(m));
    m.type = WS_MSG_WINDOW_INFO;
    m.u.info.window = 1;
    m.u.info.on_screen = 1;
    m.u.info.flags = 0xFFFFFFFFu;
    m.u.info.bounds.x = INT32_MIN;
    m.u.info.bounds.y = INT32_MAX;
    m.u.info.bounds.width = -123456789;
    m.u.info.bounds.height = 999999999;
    len = ws_wire_encode(&m, buf, sizeof(buf));
    CHECK(len == 60);
    CHECK(ws_wire_decode(buf, 60, &m) == WS_OK);
    memcpy(copy, buf, 60);
    t_put_u32(copy + 56, 2);
    expect_invalid(copy, 60);
    t_put_u32(copy + 48, 0x7FC00000u);
    expect_invalid(copy, 60);
    t_put_u32(copy + 48, 0x7F800000u);
    expect_invalid(copy, 60);
    t_put_u32(copy + 48, 0xFF800000u);
    expect_invalid(copy, 60);
    t_put_u32(copy + 56, 1);
    t_put_u32(copy + 48, 0x00000001u);
    expect_status(copy, 60, WS_OK);
    t_put_u32(copy + 48, 0x7F7FFFFFu);
    expect_status(copy, 60, WS_OK);
    {
        struct ws_message bad;

        memset(&bad, 0, sizeof(bad));
        bad.type = WS_MSG_WINDOW_INFO;
        bad.u.info.alpha = f32_of_bits(0x7FC00000u);
        CHECK(ws_wire_encode(&bad, copy, sizeof(copy)) == 0);
        bad.u.info.alpha = 0.5f;
        bad.u.info.on_screen = 2;
        CHECK(ws_wire_encode(&bad, copy, sizeof(copy)) == 0);
    }

    // EVENT: type, modifier bits, repeat, finite doubles and pressure.
    memset(&m, 0, sizeof(m));
    m.type = WS_MSG_EVENT;
    m.serial = 1;
    m.u.event.type = WS_EVENT_MOUSE_DOWN;
    m.u.event.number = 1;
    m.u.event.modifiers = WS_MOD_CAPS_LOCK | WS_MOD_FUNCTION;
    len = ws_wire_encode(&m, buf, sizeof(buf));
    CHECK(len == 100);
    memcpy(copy, buf, len);
    t_put_u16(copy + 16, 0);
    expect_invalid(copy, 100);
    memcpy(copy, buf, len);
    t_put_u16(copy + 16, 13);
    expect_invalid(copy, 100);
    memcpy(copy, buf, len);
    t_put_u16(copy + 16, 0xFFFF);
    expect_invalid(copy, 100);
    memcpy(copy, buf, len);
    t_put_u32(copy + 20, 0x00400000u);
    expect_invalid(copy, 100);
    memcpy(copy, buf, len);
    t_put_u32(copy + 20, 0x00000001u);
    expect_invalid(copy, 100);
    memcpy(copy, buf, len);
    t_put_u32(copy + 20, 0x009F0000u);
    expect_status(copy, 100, WS_OK);
    memcpy(copy, buf, len);
    copy[96] = 2;
    expect_invalid(copy, 100);
    for (i = 0; i < 6; i++) {
        memcpy(copy, buf, len);
        t_put_u64(copy + 40 + 8 * i, 0x7FF0000000000000ULL);
        expect_invalid(copy, 100);
    }
    memcpy(copy, buf, len);
    t_put_u64(copy + 40, 0x7FF8000000000000ULL);
    expect_invalid(copy, 100);
    memcpy(copy, buf, len);
    t_put_u64(copy + 40, 0x7FEFFFFFFFFFFFFFULL);
    expect_status(copy, 100, WS_OK);
    memcpy(copy, buf, len);
    t_put_u64(copy + 48, 1);
    expect_status(copy, 100, WS_OK);
    memcpy(copy, buf, len);
    t_put_u64(copy + 40, 0xFFF0000000000000ULL);
    expect_invalid(copy, 100);
    memcpy(copy, buf, len);
    t_put_u32(copy + 88, 0x7F800000u);
    expect_invalid(copy, 100);
    memcpy(copy, buf, len);
    t_put_u32(copy + 88, 0x7FC00000u);
    expect_invalid(copy, 100);
    memcpy(copy, buf, len);
    t_put_u32(copy + 88, 0xFF800000u);
    expect_invalid(copy, 100);
    memcpy(copy, buf, len);
    t_put_u32(copy + 88, 0x7F7FFFFFu);
    expect_status(copy, 100, WS_OK);
    memcpy(copy, buf, len);
    t_put_u32(copy + 88, 0x00000001u);
    expect_status(copy, 100, WS_OK);
    memcpy(copy, buf, len);
    copy[97] = 0xFF;
    copy[98] = 0xFF;
    expect_status(copy, 100, WS_OK);
    {
        struct ws_message bad;

        memset(&bad, 0, sizeof(bad));
        bad.type = WS_MSG_EVENT;
        bad.u.event.type = WS_EVENT_MOUSE_DOWN;
        bad.u.event.modifiers = 0x00000001u;
        CHECK(ws_wire_encode(&bad, copy, sizeof(copy)) == 0);
        bad.u.event.modifiers = 0;
        bad.u.event.type = 0;
        CHECK(ws_wire_encode(&bad, copy, sizeof(copy)) == 0);
        bad.u.event.type = WS_EVENT_MOUSE_DOWN;
        bad.u.event.repeat = 2;
        CHECK(ws_wire_encode(&bad, copy, sizeof(copy)) == 0);
        bad.u.event.repeat = 0;
        bad.u.event.x = f64_of_bits(0x7FF0000000000000ULL);
        CHECK(ws_wire_encode(&bad, copy, sizeof(copy)) == 0);
        bad.u.event.x = 0;
        bad.u.event.pressure = f32_of_bits(0x7F800000u);
        CHECK(ws_wire_encode(&bad, copy, sizeof(copy)) == 0);
    }

    // Flags 0 or 1.
    {
        struct ws_message bad;

        memset(&bad, 0, sizeof(bad));
        bad.type = WS_MSG_VISIBILITY;
        bad.u.visibility.visible = 2;
        CHECK(ws_wire_encode(&bad, copy, sizeof(copy)) == 0);
        bad.type = WS_MSG_LIST_WINDOWS;
        bad.u.list.all = 2;
        CHECK(ws_wire_encode(&bad, copy, sizeof(copy)) == 0);
        bad.type = WS_MSG_ACTIVATE;
        bad.u.activate.active = 2;
        CHECK(ws_wire_encode(&bad, copy, sizeof(copy)) == 0);
    }
    put_header(buf, WS_MSG_VISIBILITY, 24, 1);
    t_put_u32(buf + 16, 1);
    t_put_u32(buf + 20, 2);
    expect_invalid(buf, 24);
    t_put_u32(buf + 20, 0);
    expect_status(buf, 24, WS_OK);
    put_header(buf, WS_MSG_LIST_WINDOWS, 20, 1);
    t_put_u32(buf + 16, 2);
    expect_invalid(buf, 20);
    t_put_u32(buf + 16, 0);
    expect_status(buf, 20, WS_OK);
    put_header(buf, WS_MSG_ACTIVATE, 20, 1);
    t_put_u32(buf + 16, 2);
    expect_invalid(buf, 20);
    t_put_u32(buf + 16, 0);
    expect_status(buf, 20, WS_OK);

    // Cursor shape and its fields below shape.
    {
        struct ws_message bad;

        memset(&bad, 0, sizeof(bad));
        bad.type = WS_MSG_SET_CURSOR;
        bad.u.cursor.shape = WS_CURSOR_SURFACE + 1;
        CHECK(ws_wire_encode(&bad, copy, sizeof(copy)) == 0);
        bad.u.cursor.shape = WS_CURSOR_ARROW;
        bad.u.cursor.surface = 1;
        CHECK(ws_wire_encode(&bad, copy, sizeof(copy)) == 0);
        bad.u.cursor.surface = 0;
        bad.u.cursor.scale = 1;
        CHECK(ws_wire_encode(&bad, copy, sizeof(copy)) == 0);
        bad.u.cursor.scale = 0;
        bad.u.cursor.hot_x = 1;
        CHECK(ws_wire_encode(&bad, copy, sizeof(copy)) == 0);
        bad.u.cursor.hot_x = 0;
        bad.u.cursor.hot_y = 1;
        CHECK(ws_wire_encode(&bad, copy, sizeof(copy)) == 0);
        bad.u.cursor.shape = WS_CURSOR_HIDDEN;
        CHECK(ws_wire_encode(&bad, copy, sizeof(copy)) == 0);
    }
    memset(&m, 0, sizeof(m));
    m.type = WS_MSG_SET_CURSOR;
    m.u.cursor.shape = WS_CURSOR_ARROW;
    len = ws_wire_encode(&m, buf, sizeof(buf));
    CHECK(len == 36);
    for (i = 0; i < 4; i++) {
        memcpy(copy, buf, len);
        t_put_u32(copy + 20 + 4 * i, 1);
        expect_invalid(copy, 36);
    }
    memset(&m, 0, sizeof(m));
    m.type = WS_MSG_SET_CURSOR;
    m.u.cursor.shape = WS_CURSOR_HIDDEN;
    len = ws_wire_encode(&m, buf, sizeof(buf));
    CHECK(len == 36);
    for (i = 0; i < 4; i++) {
        memcpy(copy, buf, len);
        t_put_u32(copy + 20 + 4 * i, 0xFFFFFFFFu);
        expect_invalid(copy, 36);
    }
    put_header(buf, WS_MSG_SET_CURSOR, 36, 1);
    memset(buf + 16, 0, 20);
    t_put_u32(buf + 16, 3);
    expect_invalid(buf, 36);
    t_put_u32(buf + 16, WS_CURSOR_SURFACE);
    // Scale and hot spot are not checked, and surface 0 is not checked here.
    t_put_u32(buf + 20, 0);
    t_put_u32(buf + 24, 99);
    t_put_u32(buf + 28, 0x80000000u);
    t_put_u32(buf + 32, 0x7FFFFFFFu);
    expect_status(buf, 36, WS_OK);

    // ADD_SURFACE surface 0 refused; sizes not checked.
    {
        struct ws_message bad;

        memset(&bad, 0, sizeof(bad));
        bad.type = WS_MSG_ADD_SURFACE;
        bad.u.add_surface.width = 1;
        CHECK(ws_wire_encode(&bad, copy, sizeof(copy)) == 0);
    }
    put_header(buf, WS_MSG_ADD_SURFACE, 32, 1);
    memset(buf + 16, 0, 16);
    expect_invalid(buf, 32);
    t_put_u32(buf + 16, 9);
    t_put_u32(buf + 20, 0);
    t_put_u32(buf + 24, 0xFFFFFFFFu);
    t_put_u32(buf + 28, 1);
    expect_status(buf, 32, WS_OK);

    // Numbers and serial are not checked here.
    put_header(buf, WS_MSG_REMOVE_SURFACE, 20, 0);
    t_put_u32(buf + 16, 0);
    expect_status(buf, 20, WS_OK);
    put_header(buf, WS_MSG_QUERY_WINDOW, 20, 0);
    t_put_u32(buf + 16, 0);
    expect_status(buf, 20, WS_OK);

    // Op kinds, places and alpha.
    {
        static const uint16_t bad_kinds[] = {0, 8, 0xFFFF};
        struct ws_op op;
        struct ws_commit_writer w;

        for (i = 0; i < 3; i++) {
            memset(&op, 0, sizeof(op));
            op.kind = bad_kinds[i];
            ws_commit_begin(&w, buf, sizeof(buf), 1);
            CHECK(!ws_commit_add(&w, &op));
            CHECK(ws_commit_end(&w) == 0);
            put_header(buf, WS_MSG_COMMIT, 60, 1);
            t_put_u32(buf + 16, 1);
            memset(buf + 20, 0, 40);
            t_put_u16(buf + 20, bad_kinds[i]);
            expect_invalid(buf, 60);
        }
        memset(&op, 0, sizeof(op));
        op.kind = WS_OP_ORDER;
        op.u.order.place = 3;
        ws_commit_begin(&w, buf, sizeof(buf), 1);
        CHECK(!ws_commit_add(&w, &op));
        CHECK(ws_commit_end(&w) == 0);
        op.u.order.place = WS_PLACE_OUT;
        op.u.order.relative = 1;
        ws_commit_begin(&w, buf, sizeof(buf), 1);
        CHECK(!ws_commit_add(&w, &op));
        CHECK(ws_commit_end(&w) == 0);
        put_header(buf, WS_MSG_COMMIT, 60, 1);
        t_put_u32(buf + 16, 1);
        memset(buf + 20, 0, 40);
        t_put_u16(buf + 20, WS_OP_ORDER);
        t_put_u32(buf + 20 + 8, 3);
        expect_invalid(buf, 60);
        t_put_u32(buf + 20 + 8, WS_PLACE_OUT);
        t_put_u32(buf + 20 + 12, 1);
        expect_invalid(buf, 60);
        t_put_u32(buf + 20 + 12, 0);
        expect_status(buf, 60, WS_OK);
        t_put_u32(buf + 20 + 8, WS_PLACE_ABOVE);
        t_put_u32(buf + 20 + 12, 0xFFFFFFFFu);
        expect_status(buf, 60, WS_OK);
        op.u.order.place = WS_PLACE_OUT;
        op.u.order.relative = 0;
        ws_commit_begin(&w, buf, sizeof(buf), 1);
        CHECK(ws_commit_add(&w, &op));
        CHECK(ws_commit_end(&w) == 60);
    }
    {
        struct ws_op op;
        struct ws_commit_writer w;
        static const uint32_t bad_alpha[] = {0x7F800000u, 0xFF800000u, 0x7FC00000u, 0xFFC00001u};

        for (i = 0; i < 4; i++) {
            memset(&op, 0, sizeof(op));
            op.kind = WS_OP_SET_ALPHA;
            op.u.alpha = f32_of_bits(bad_alpha[i]);
            ws_commit_begin(&w, buf, sizeof(buf), 1);
            CHECK(!ws_commit_add(&w, &op));
            CHECK(ws_commit_end(&w) == 0);
            put_header(buf, WS_MSG_COMMIT, 60, 1);
            t_put_u32(buf + 16, 1);
            memset(buf + 20, 0, 40);
            t_put_u16(buf + 20, WS_OP_SET_ALPHA);
            t_put_u32(buf + 20 + 8, bad_alpha[i]);
            expect_invalid(buf, 60);
        }
        // SET_FLAGS and SET_SURFACE values are not checked here.
        put_header(buf, WS_MSG_COMMIT, 140, 1);
        t_put_u32(buf + 16, 3);
        memset(buf + 20, 0, 120);
        t_put_u16(buf + 20, WS_OP_SET_FLAGS);
        t_put_u32(buf + 20 + 8, 0xFFFFFFFFu);
        t_put_u16(buf + 60, WS_OP_SET_SURFACE);
        t_put_u32(buf + 60 + 8, 0);
        t_put_u32(buf + 60 + 12, 0);
        t_put_u32(buf + 60 + 16, 0);
        t_put_u32(buf + 60 + 20, 0xFFFFFFFFu);
        t_put_u32(buf + 60 + 32, 0xFFFFFFFFu);
        t_put_u16(buf + 100, WS_OP_SET_BOUNDS);
        t_put_u32(buf + 100 + 16, 0xFFFFFFFFu);
        expect_status(buf, 140, WS_OK);
    }

    // encode refuses what decode refuses and leaves the buffer untouched.
    {
        struct ws_message bad;
        uint8_t dirty[128];

        memset(&bad, 0, sizeof(bad));
        bad.type = 0x999;
        memset(dirty, 0xCC, sizeof(dirty));
        CHECK(ws_wire_encode(&bad, dirty, sizeof(dirty)) == 0);
        CHECK(all_bytes_are(dirty, sizeof(dirty), 0xCC));
        bad.type = WS_MSG_COMMIT;
        CHECK(ws_wire_encode(&bad, dirty, sizeof(dirty)) == 0);
        bad.type = WS_MSG_HELLO;
        bad.u.hello.version_min = 2;
        bad.u.hello.version_max = 1;
        CHECK(ws_wire_encode(&bad, dirty, sizeof(dirty)) == 0);
    }

    // next_op on a message that is not a commit does nothing.
    memset(&m, 0, sizeof(m));
    m.type = WS_MSG_EVENT;
    m.u.event.type = WS_EVENT_MOUSE_DOWN;
    len = ws_wire_encode(&m, buf, sizeof(buf));
    CHECK(len == 100);
    off = 0;
    {
        struct ws_op op;

        CHECK(!ws_wire_next_op(&m, &off, &op));
        off = 100;
        CHECK(!ws_wire_next_op(&m, &off, &op));
    }
}

static void test_writer_failures(void)
{
    struct ws_op op;
    uint8_t buf[64];
    struct ws_commit_writer w;
    unsigned i;

    memset(&op, 0, sizeof(op));
    op.kind = WS_OP_SET_LEVEL;
    ws_commit_begin(&w, buf, sizeof(buf), 1);
    CHECK(ws_commit_add(&w, NULL) == false);
    CHECK(ws_commit_end(&w) == 0);
    ws_commit_begin(&w, buf, sizeof(buf), 1);
    CHECK(ws_commit_add(&w, &op));
    CHECK(ws_commit_end(&w) == 60);
    // A new begin clears the failure.
    ws_commit_begin(&w, buf, sizeof(buf), 1);
    CHECK(ws_commit_add(&w, &op));
    CHECK(ws_commit_end(&w) == 60);

    // Count field and header written by end/begin.
    CHECK(buf[0] == 0x57 && buf[1] == 0x53 && buf[2] == 0x56 && buf[3] == 0x31);
    CHECK(buf[4] == 3 && buf[5] == 0);
    CHECK(buf[6] == 4 && buf[7] == 0);
    CHECK(buf[8] == 60 && buf[9] == 0 && buf[10] == 0 && buf[11] == 0);
    CHECK(buf[12] == 1 && buf[13] == 0 && buf[14] == 0 && buf[15] == 0);
    CHECK(buf[16] == 1 && buf[17] == 0 && buf[18] == 0 && buf[19] == 0);
    CHECK(buf[20] == (uint8_t)WS_OP_SET_LEVEL && buf[21] == 0);
    CHECK(buf[22] == 0 && buf[23] == 0);
    for (i = 20 + 12; i < 60; i++)
        CHECK(buf[i] == 0);
}

// ADR-401/403: the token rides in HELLO and WELCOME. Former_epoch 0 forces an all-zero
// token both ways; any token bytes decode on their own; encode writes what it is given.
static void test_connection_token(void)
{
    struct ws_message m;
    struct ws_message out;
    uint8_t buf[128];
    size_t len;
    size_t i;

    memset(&m, 0, sizeof(m));
    m.type = WS_MSG_HELLO;
    m.serial = 9;
    m.u.hello.version_min = 2;
    m.u.hello.version_max = 2;
    // First contact: former_epoch 0, token all zero, and it round trips.
    len = ws_wire_encode(&m, buf, sizeof(buf));
    CHECK(len == 60);
    CHECK(ws_wire_decode(buf, len, &out) == WS_OK);
    CHECK(messages_equal(&m, &out));
    // former_epoch 0 with any token byte set is invalid, in encode and in decode.
    m.u.hello.former_token[0] = 1;
    CHECK(ws_wire_encode(&m, buf, sizeof(buf)) == 0);
    m.u.hello.former_epoch = 77;
    len = ws_wire_encode(&m, buf, sizeof(buf));
    CHECK(len == 60);
    CHECK(ws_wire_decode(buf, len, &out) == WS_OK);
    CHECK(out.u.hello.former_epoch == 77);
    CHECK(out.u.hello.former_token[0] == 1);
    // Every single flipped token byte still decodes; the value is opaque.
    for (i = 0; i < WS_WIRE_TOKEN_SIZE; i++) {
        uint8_t save = buf[28 + i];

        buf[28 + i] = (uint8_t)(save ^ 0x80);
        CHECK(ws_wire_decode(buf, len, &out) == WS_OK);
        CHECK(out.u.hello.former_token[i] == (uint8_t)(save ^ 0x80));
        buf[28 + i] = save;
    }
    // A WELCOME with a token round trips the same way, and version must be 3.
    memset(&m, 0, sizeof(m));
    m.type = WS_MSG_WELCOME;
    m.serial = 10;
    m.u.welcome.version = WS_WIRE_VERSION;
    m.u.welcome.client = 3;
    m.u.welcome.epoch = 4;
    for (i = 0; i < WS_WIRE_TOKEN_SIZE; i++)
        m.u.welcome.token[i] = (uint8_t)i;
    len = ws_wire_encode(&m, buf, sizeof(buf));
    CHECK(len == 60);
    CHECK(ws_wire_decode(buf, len, &out) == WS_OK);
    CHECK(messages_equal(&m, &out));
    m.u.welcome.version = 1;
    CHECK(ws_wire_encode(&m, buf, sizeof(buf)) == 0);
}

// A HELLO of another version is refused in words its sender can read: the bytes come from
// the table (REPLY, type 0x101, 24 bytes), with the version of the HELLO in the header.
static void test_refused_versions(void)
{
    static const uint16_t versions[] = {1, 2, 4, 0xffff};
    uint8_t hello[64];
    uint8_t want[24];
    uint8_t got[64];
    struct ws_message out;

    for (size_t i = 0; i < sizeof(versions) / sizeof(versions[0]); i++) {
        memset(hello, 0xEE, sizeof(hello)); // the rest of another version is not known
        put_header(hello, WS_MSG_HELLO, 28, 0x01020304);
        t_put_u16(hello + 4, versions[i]);
        CHECK(ws_wire_decode(hello, 28, &out) == WS_ERR_VERSION);
        memset(want, 0, sizeof(want));
        put_header(want, WS_MSG_REPLY, 24, 0x01020304);
        t_put_u16(want + 4, versions[i]);
        t_put_u32(want + 16, WS_ERR_VERSION);
        CHECK(ws_wire_refuse_hello(hello, 28, got, sizeof(got)) == 24);
        CHECK(memcmp(got, want, 24) == 0);
        CHECK(ws_wire_refuse_hello(hello, 28, got, 23) == 0);
        CHECK(ws_wire_refuse_hello(hello, 27, got, sizeof(got)) == 0); // a cut message
        CHECK(ws_wire_refuse_hello(hello, 15, got, sizeof(got)) == 0);
        t_put_u32(hello + 12, 0); // serial 0 has no answer
        CHECK(ws_wire_refuse_hello(hello, 28, got, sizeof(got)) == 0);
        put_header(hello, WS_MSG_COMMIT, 28, 5);
        t_put_u16(hello + 4, versions[i]);
        CHECK(ws_wire_refuse_hello(hello, 28, got, sizeof(got)) == 0);
    }
    put_header(hello, WS_MSG_HELLO, 28, 5); // our own version is decoded, not refused here
    CHECK(ws_wire_refuse_hello(hello, 28, got, sizeof(got)) == 0);
    CHECK(ws_wire_refuse_hello(NULL, 28, got, sizeof(got)) == 0);
}

int main(void)
{
    test_refused_versions();
    test_hand_bytes();
    test_roundtrip_all_types();
    test_commit_ops();
    test_cuts();
    test_unused_bytes();
    test_limits();
    test_header_checks();
    test_connection_token();
    test_rejections();
    test_writer_failures();
    printf("skylight_wire: %lu checks, %lu failed\n", checks, failed);
    return failed == 0 ? 0 : 1;
}
