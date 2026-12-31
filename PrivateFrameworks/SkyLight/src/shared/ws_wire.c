// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

#include "ws_wire.h"

#include <string.h>

/*
 * Wire format table. All numbers are little-endian, written and read byte by byte.
 * Every field lies at a multiple of its size. Bytes marked reserved or unused must be
 * 0 and are checked; every message has exactly the size given here.
 *
 * Header, 16 bytes:
 *   off size field
 *     0    4 magic (WS_WIRE_MAGIC, the bytes "WSV1")
 *     4    2 version (WS_WIRE_VERSION, 3)
 *     6    2 type (enum ws_message_type)
 *     8    4 length of the whole message, header included
 *    12    4 serial
 *
 * Client messages:
 *
 * HELLO, type 1, 60 bytes:
 *    16    2 version_min
 *    18    2 version_max
 *    20    4 former_epoch
 *    24    4 former_client
 *    28   32 former_token (all zero when former_epoch is 0)
 *
 * CREATE_WINDOW, type 2, 16 bytes: header alone.
 *
 * RESTORE_WINDOW, type 3, 52 bytes:
 *    16    4 window (ws_window_id)
 *    20   32 ticket
 *
 * COMMIT, type 4, 20 + 40 * count bytes:
 *    16    4 count (0..WS_WIRE_MAX_OPS)
 *    20    40 * count op records, each 40 bytes (absolute offset of record i is
 *          20 + 40 * i; offsets below are within the record):
 *       0    2 kind (enum ws_op_kind)
 *       2    2 reserved = 0
 *       4    4 window (ws_window_id)
 *       8   32 payload, by kind:
 *              WS_OP_SET_BOUNDS (1):
 *                8    4 bounds.x (int32)
 *               12    4 bounds.y
 *               16    4 bounds.width
 *               20    4 bounds.height
 *               24   16 unused = 0
 *              WS_OP_SET_LEVEL (2):
 *                8    4 level (int32)
 *               12   28 unused = 0
 *              WS_OP_ORDER (3):
 *                8    4 order.place (enum ws_place)
 *               12    4 order.relative (ws_window_id)
 *               16   24 unused = 0
 *              WS_OP_SET_ALPHA (4):
 *                8    4 alpha (IEEE-754 binary32 bits; finite)
 *               12   28 unused = 0
 *              WS_OP_SET_FLAGS (5):
 *                8    4 flags
 *               12   28 unused = 0
 *              WS_OP_SET_SURFACE (6):
 *                8    4 contents.surface
 *               12    4 contents.width
 *               16    4 contents.height
 *               20    4 contents.damage.x (int32)
 *               24    4 contents.damage.y
 *               28    4 contents.damage.width
 *               32    4 contents.damage.height
 *               36    4 unused = 0
 *              WS_OP_DESTROY (7):
 *                8   32 unused = 0
 *
 * QUERY_WINDOW, type 5, 20 bytes:
 *    16    4 window
 *
 * LIST_WINDOWS, type 6, 20 bytes:
 *    16    4 all (0 or 1)
 *
 * LIST_DISPLAYS, type 7, 16 bytes: header alone.
 *
 * ADD_SURFACE, type 8, 32 bytes:
 *    16    4 surface (not 0)
 *    20    4 width
 *    24    4 height
 *    28    4 row_bytes
 *
 * REMOVE_SURFACE, type 9, 20 bytes:
 *    16    4 surface
 *
 * SET_KEY_WINDOW, type 10, 20 bytes:
 *    16    4 window
 *
 * ACTIVATE, type 11, 20 bytes:
 *    16    4 active (0 or 1)
 *
 * SET_CURSOR, type 12, 36 bytes:
 *    16    4 shape (enum ws_cursor_shape)
 *    20    4 surface
 *    24    4 scale
 *    28    4 hot_x (int32)
 *    32    4 hot_y (int32)
 *
 * Server messages:
 *
 * WELCOME, type 0x100, 60 bytes:
 *    16    2 version
 *    18    2 reserved = 0
 *    20    4 client (ws_client_id)
 *    24    4 epoch
 *    28   32 token
 *
 * REPLY, type 0x101, 24 bytes:
 *    16    4 status (enum ws_status)
 *    20    4 value
 *
 * WINDOW_INFO, type 0x102, 60 bytes:
 *    16    4 window
 *    20    4 client
 *    24    4 pid
 *    28    4 bounds.x (int32)
 *    32    4 bounds.y
 *    36    4 bounds.width
 *    40    4 bounds.height
 *    44    4 level (int32)
 *    48    4 alpha (binary32 bits; finite)
 *    52    4 flags
 *    56    4 on_screen (0 or 1)
 *
 * EVENT, type 0x103, 100 bytes:
 *    16    2 type (enum ws_event_type)
 *    18    2 button
 *    20    4 modifiers (bits of enum ws_modifier; others 0)
 *    24    4 window
 *    28    4 number
 *    32    8 time_ns
 *    40    8 x (binary64 bits; finite)
 *    48    8 y
 *    56    8 window_x
 *    64    8 window_y
 *    72    8 delta_x
 *    80    8 delta_y
 *    88    4 pressure (binary32 bits; finite)
 *    92    2 click_count
 *    94    2 key_code
 *    96    1 repeat (0 or 1)
 *    97    1 phase
 *    98    1 momentum_phase
 *    99    1 reserved = 0
 *
 * VISIBILITY, type 0x104, 24 bytes:
 *    16    4 window
 *    20    4 visible (0 or 1)
 *
 * SURFACE_RELEASED, type 0x105, 24 bytes:
 *    16    4 surface
 *    20    4 commit_serial
 *
 * PRESENTED, type 0x106, 32 bytes:
 *    16    4 commit_serial
 *    20    4 reserved = 0
 *    24    8 time_ns
 *
 * DISPLAY_INFO, type 0x107, 44 bytes:
 *    16    4 id
 *    20    4 bounds.x (int32)
 *    24    4 bounds.y
 *    28    4 bounds.width
 *    32    4 bounds.height
 *    36    4 scale
 *    40    4 refresh_mhz
 *
 * DISPLAYS_CHANGED, type 0x108, 16 bytes: header alone.
 * WINDOW_CREATED, type 0x109, 52 bytes: 16 window, 20 ticket[32].
 *
 * Invalid and refused here: an unknown type, a cursor shape above WS_CURSOR_SURFACE, a
 * non-surface cursor with any field below shape not 0, a flag (all, active, visible,
 * on_screen, repeat) above 1, an unknown place, OUT with a relative, an unknown op kind,
 * an unknown event type, unknown modifier bits, an unknown reply status, a WELCOME
 * version other than WS_WIRE_VERSION, a HELLO with version_min above version_max, an ADD_SURFACE
 * with surface 0, any non-finite binary32 or binary64, a nonzero reserved or unused
 * byte, and any length other than the size above. A HELLO with former_epoch 0 and a
 * former_token that is not all zero is refused, as is the reverse combination on the
 * server's side of a WELCOME (ADR-401).
 */

#define WS_OP_SIZE 40u
#define WS_COMMIT_FIXED_SIZE 20u

#define WS_MOD_ALL                                                                                 \
    ((uint32_t)(WS_MOD_CAPS_LOCK | WS_MOD_SHIFT | WS_MOD_CONTROL | WS_MOD_OPTION |                 \
                WS_MOD_COMMAND | WS_MOD_KEYPAD | WS_MOD_FUNCTION))

_Static_assert(sizeof(float) == 4 && sizeof(double) == 8, "wire floats need 4 and 8 bytes");

static uint16_t read_u16(const uint8_t *p)
{
    return (uint16_t)((uint16_t)p[0] | (uint16_t)((uint16_t)p[1] << 8));
}

static uint32_t read_u32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static uint64_t read_u64(const uint8_t *p)
{
    return (uint64_t)read_u32(p) | ((uint64_t)read_u32(p + 4) << 32);
}

static int32_t read_i32(const uint8_t *p)
{
    return (int32_t)read_u32(p);
}

static void write_u16(uint8_t *p, uint16_t v)
{
    p[0] = (uint8_t)(v & 0xFFu);
    p[1] = (uint8_t)((v >> 8) & 0xFFu);
}

static void write_u32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)(v & 0xFFu);
    p[1] = (uint8_t)((v >> 8) & 0xFFu);
    p[2] = (uint8_t)((v >> 16) & 0xFFu);
    p[3] = (uint8_t)((v >> 24) & 0xFFu);
}

static void write_u64(uint8_t *p, uint64_t v)
{
    write_u32(p, (uint32_t)(v & 0xFFFFFFFFu));
    write_u32(p + 4, (uint32_t)(v >> 32));
}

static void write_i32(uint8_t *p, int32_t v)
{
    write_u32(p, (uint32_t)v);
}

static uint32_t float_bits(float value)
{
    uint32_t bits;

    memcpy(&bits, &value, sizeof(bits));
    return bits;
}

static uint64_t double_bits(double value)
{
    uint64_t bits;

    memcpy(&bits, &value, sizeof(bits));
    return bits;
}

static float f32_from_bits(uint32_t bits)
{
    float value;

    memcpy(&value, &bits, sizeof(value));
    return value;
}

static double f64_from_bits(uint64_t bits)
{
    double value;

    memcpy(&value, &bits, sizeof(value));
    return value;
}

// An exponent of all ones is infinity or not-a-number; everything else is finite.
static bool f32_finite(uint32_t bits)
{
    return (bits & 0x7F800000u) != 0x7F800000u;
}

static bool f64_finite(uint64_t bits)
{
    return (bits & 0x7FF0000000000000ULL) != 0x7FF0000000000000ULL;
}

static bool all_zero(const uint8_t *p, size_t count)
{
    size_t i;

    for (i = 0; i < count; i++)
        if (p[i] != 0)
            return false;
    return true;
}

static bool place_valid(uint32_t place, uint32_t relative)
{
    if (place > WS_PLACE_BELOW)
        return false;
    if (place == WS_PLACE_OUT && relative != 0)
        return false;
    return true;
}

static bool cursor_valid(const struct ws_cursor *cursor)
{
    if (cursor->shape > WS_CURSOR_SURFACE)
        return false;
    if (cursor->shape != WS_CURSOR_SURFACE)
        return cursor->surface == 0 && cursor->scale == 0 && cursor->hot_x == 0 &&
               cursor->hot_y == 0;
    return true;
}

static bool event_type_valid(uint16_t type)
{
    return type >= WS_EVENT_MOUSE_DOWN && type <= WS_EVENT_APP_DEACTIVATED;
}

static bool event_valid(const struct ws_event *event)
{
    if (!event_type_valid(event->type))
        return false;
    if ((event->modifiers & ~WS_MOD_ALL) != 0)
        return false;
    if (event->repeat > 1)
        return false;
    if (!f32_finite(float_bits(event->pressure)))
        return false;
    if (!f64_finite(double_bits(event->x)) || !f64_finite(double_bits(event->y)) ||
        !f64_finite(double_bits(event->window_x)) || !f64_finite(double_bits(event->window_y)) ||
        !f64_finite(double_bits(event->delta_x)) || !f64_finite(double_bits(event->delta_y)))
        return false;
    return true;
}

static bool op_fields_valid(const struct ws_op *op)
{
    switch (op->kind) {
    case WS_OP_SET_BOUNDS:
    case WS_OP_SET_LEVEL:
    case WS_OP_SET_FLAGS:
    case WS_OP_SET_SURFACE:
    case WS_OP_DESTROY:
        return true;
    case WS_OP_ORDER:
        return place_valid(op->u.order.place, op->u.order.relative);
    case WS_OP_SET_ALPHA:
        return f32_finite(float_bits(op->u.alpha));
    default:
        return false;
    }
}

static bool op_record_valid(const uint8_t *record)
{
    uint16_t kind = read_u16(record);

    if (read_u16(record + 2) != 0)
        return false;
    switch (kind) {
    case WS_OP_SET_BOUNDS:
        return all_zero(record + 24, 16);
    case WS_OP_SET_LEVEL:
        return all_zero(record + 12, 28);
    case WS_OP_ORDER:
        if (!place_valid(read_u32(record + 8), read_u32(record + 12)))
            return false;
        return all_zero(record + 16, 24);
    case WS_OP_SET_ALPHA:
        if (!f32_finite(read_u32(record + 8)))
            return false;
        return all_zero(record + 12, 28);
    case WS_OP_SET_FLAGS:
        return all_zero(record + 12, 28);
    case WS_OP_SET_SURFACE:
        return all_zero(record + 36, 4);
    case WS_OP_DESTROY:
        return all_zero(record + 8, 32);
    default:
        return false;
    }
}

static void write_op_record(uint8_t *record, const struct ws_op *op)
{
    memset(record, 0, WS_OP_SIZE);
    write_u16(record + 0, op->kind);
    write_u32(record + 4, op->window);
    switch (op->kind) {
    case WS_OP_SET_BOUNDS:
        write_i32(record + 8, op->u.bounds.x);
        write_i32(record + 12, op->u.bounds.y);
        write_i32(record + 16, op->u.bounds.width);
        write_i32(record + 20, op->u.bounds.height);
        break;
    case WS_OP_SET_LEVEL:
        write_i32(record + 8, op->u.level);
        break;
    case WS_OP_ORDER:
        write_u32(record + 8, op->u.order.place);
        write_u32(record + 12, op->u.order.relative);
        break;
    case WS_OP_SET_ALPHA:
        write_u32(record + 8, float_bits(op->u.alpha));
        break;
    case WS_OP_SET_FLAGS:
        write_u32(record + 8, op->u.flags);
        break;
    case WS_OP_SET_SURFACE:
        write_u32(record + 8, op->u.contents.surface);
        write_u32(record + 12, op->u.contents.width);
        write_u32(record + 16, op->u.contents.height);
        write_i32(record + 20, op->u.contents.damage.x);
        write_i32(record + 24, op->u.contents.damage.y);
        write_i32(record + 28, op->u.contents.damage.width);
        write_i32(record + 32, op->u.contents.damage.height);
        break;
    case WS_OP_DESTROY:
    default:
        break;
    }
}

static bool decode_event(const uint8_t *p, struct ws_event *event)
{
    uint64_t x_bits;
    uint64_t y_bits;
    uint64_t wx_bits;
    uint64_t wy_bits;
    uint64_t dx_bits;
    uint64_t dy_bits;
    uint32_t pressure_bits;

    if (!event_type_valid(read_u16(p + 16)))
        return false;
    if ((read_u32(p + 20) & ~WS_MOD_ALL) != 0)
        return false;
    if (p[96] > 1 || p[99] != 0)
        return false;
    x_bits = read_u64(p + 40);
    y_bits = read_u64(p + 48);
    wx_bits = read_u64(p + 56);
    wy_bits = read_u64(p + 64);
    dx_bits = read_u64(p + 72);
    dy_bits = read_u64(p + 80);
    pressure_bits = read_u32(p + 88);
    if (!f64_finite(x_bits) || !f64_finite(y_bits) || !f64_finite(wx_bits) ||
        !f64_finite(wy_bits) || !f64_finite(dx_bits) || !f64_finite(dy_bits) ||
        !f32_finite(pressure_bits))
        return false;
    event->type = read_u16(p + 16);
    event->button = read_u16(p + 18);
    event->modifiers = read_u32(p + 20);
    event->window = read_u32(p + 24);
    event->number = read_u32(p + 28);
    event->time_ns = read_u64(p + 32);
    event->x = f64_from_bits(x_bits);
    event->y = f64_from_bits(y_bits);
    event->window_x = f64_from_bits(wx_bits);
    event->window_y = f64_from_bits(wy_bits);
    event->delta_x = f64_from_bits(dx_bits);
    event->delta_y = f64_from_bits(dy_bits);
    event->pressure = f32_from_bits(pressure_bits);
    event->click_count = read_u16(p + 92);
    event->key_code = read_u16(p + 94);
    event->repeat = p[96];
    event->phase = p[97];
    event->momentum_phase = p[98];
    return true;
}

static void write_event(uint8_t *p, const struct ws_event *event)
{
    write_u16(p + 16, event->type);
    write_u16(p + 18, event->button);
    write_u32(p + 20, event->modifiers);
    write_u32(p + 24, event->window);
    write_u32(p + 28, event->number);
    write_u64(p + 32, event->time_ns);
    write_u64(p + 40, double_bits(event->x));
    write_u64(p + 48, double_bits(event->y));
    write_u64(p + 56, double_bits(event->window_x));
    write_u64(p + 64, double_bits(event->window_y));
    write_u64(p + 72, double_bits(event->delta_x));
    write_u64(p + 80, double_bits(event->delta_y));
    write_u32(p + 88, float_bits(event->pressure));
    write_u16(p + 92, event->click_count);
    write_u16(p + 94, event->key_code);
    p[96] = event->repeat;
    p[97] = event->phase;
    p[98] = event->momentum_phase;
    p[99] = 0;
}

enum ws_status ws_wire_decode(const void *buffer, size_t length, struct ws_message *out)
{
    const uint8_t *p = (const uint8_t *)buffer;
    struct ws_message msg;
    uint32_t magic;
    uint32_t msg_len;
    uint16_t version;
    uint16_t type;
    uint32_t serial;

    if (length < WS_WIRE_HEADER_SIZE)
        return WS_ERR_TRUNCATED;
    if (p == NULL || out == NULL)
        return WS_ERR_INVALID;
    magic = read_u32(p + 0);
    if (magic != WS_WIRE_MAGIC)
        return WS_ERR_INVALID;
    version = read_u16(p + 4);
    if (version != WS_WIRE_VERSION)
        return WS_ERR_VERSION;
    type = read_u16(p + 6);
    msg_len = read_u32(p + 8);
    serial = read_u32(p + 12);
    if (msg_len > WS_WIRE_MAX_MESSAGE)
        return WS_ERR_LIMIT;
    if ((size_t)msg_len > length)
        return WS_ERR_TRUNCATED;
    if ((size_t)msg_len < length)
        return WS_ERR_INVALID;

    memset(&msg, 0, sizeof(msg));
    msg.type = type;
    msg.serial = serial;
    switch (type) {
    case WS_MSG_HELLO: {
        uint16_t version_min;
        uint16_t version_max;

        if (msg_len != 60u)
            return WS_ERR_INVALID;
        version_min = read_u16(p + 16);
        version_max = read_u16(p + 18);
        if (version_min > version_max)
            return WS_ERR_INVALID;
        msg.u.hello.version_min = version_min;
        msg.u.hello.version_max = version_max;
        msg.u.hello.former_epoch = read_u32(p + 20);
        msg.u.hello.former_client = read_u32(p + 24);
        memcpy(msg.u.hello.former_token, p + 28, WS_WIRE_TOKEN_SIZE);
        // The pair goes together: no claim without a token, no token without a claim.
        if ((msg.u.hello.former_epoch == 0) !=
            all_zero(msg.u.hello.former_token, WS_WIRE_TOKEN_SIZE))
            return WS_ERR_INVALID;
        break;
    }
    case WS_MSG_CREATE_WINDOW:
    case WS_MSG_LIST_DISPLAYS:
    case WS_MSG_DISPLAYS_CHANGED:
        if (msg_len != WS_WIRE_HEADER_SIZE)
            return WS_ERR_INVALID;
        break;
    case WS_MSG_QUERY_WINDOW:
    case WS_MSG_SET_KEY_WINDOW:
        if (msg_len != 20u)
            return WS_ERR_INVALID;
        msg.u.window.window = read_u32(p + 16);
        break;
    case WS_MSG_RESTORE_WINDOW:
    case WS_MSG_WINDOW_CREATED:
        if (msg_len != 52u)
            return WS_ERR_INVALID;
        msg.u.ticket.window = read_u32(p + 16);
        memcpy(msg.u.ticket.ticket, p + 20, WS_WIRE_TOKEN_SIZE);
        break;
    case WS_MSG_COMMIT: {
        uint32_t count;
        uint32_t i;
        const uint8_t *ops;

        if (msg_len < WS_COMMIT_FIXED_SIZE)
            return WS_ERR_INVALID;
        count = read_u32(p + 16);
        if (count > WS_WIRE_MAX_OPS)
            return WS_ERR_LIMIT;
        if ((size_t)msg_len != (size_t)WS_COMMIT_FIXED_SIZE + (size_t)count * (size_t)WS_OP_SIZE)
            return WS_ERR_INVALID;
        ops = p + WS_COMMIT_FIXED_SIZE;
        for (i = 0; i < count; i++)
            if (!op_record_valid(ops + (size_t)i * (size_t)WS_OP_SIZE))
                return WS_ERR_INVALID;
        msg.u.commit.count = count;
        msg.u.commit.bytes = ops;
        msg.u.commit.size = (size_t)count * (size_t)WS_OP_SIZE;
        break;
    }
    case WS_MSG_LIST_WINDOWS: {
        uint32_t all;

        if (msg_len != 20u)
            return WS_ERR_INVALID;
        all = read_u32(p + 16);
        if (all > 1u)
            return WS_ERR_INVALID;
        msg.u.list.all = all;
        break;
    }
    case WS_MSG_ADD_SURFACE: {
        uint32_t surface;

        if (msg_len != 32u)
            return WS_ERR_INVALID;
        surface = read_u32(p + 16);
        if (surface == 0)
            return WS_ERR_INVALID;
        msg.u.add_surface.surface = surface;
        msg.u.add_surface.width = read_u32(p + 20);
        msg.u.add_surface.height = read_u32(p + 24);
        msg.u.add_surface.row_bytes = read_u32(p + 28);
        break;
    }
    case WS_MSG_REMOVE_SURFACE:
        if (msg_len != 20u)
            return WS_ERR_INVALID;
        msg.u.surface.surface = read_u32(p + 16);
        break;
    case WS_MSG_ACTIVATE: {
        uint32_t active;

        if (msg_len != 20u)
            return WS_ERR_INVALID;
        active = read_u32(p + 16);
        if (active > 1u)
            return WS_ERR_INVALID;
        msg.u.activate.active = active;
        break;
    }
    case WS_MSG_SET_CURSOR:
        if (msg_len != 36u)
            return WS_ERR_INVALID;
        msg.u.cursor.shape = read_u32(p + 16);
        msg.u.cursor.surface = read_u32(p + 20);
        msg.u.cursor.scale = read_u32(p + 24);
        msg.u.cursor.hot_x = read_i32(p + 28);
        msg.u.cursor.hot_y = read_i32(p + 32);
        if (!cursor_valid(&msg.u.cursor))
            return WS_ERR_INVALID;
        break;
    case WS_MSG_WELCOME:
        if (msg_len != 60u)
            return WS_ERR_INVALID;
        if (!all_zero(p + 18, 2))
            return WS_ERR_INVALID;
        if (read_u16(p + 16) != WS_WIRE_VERSION)
            return WS_ERR_INVALID;
        msg.u.welcome.version = read_u16(p + 16);
        msg.u.welcome.client = read_u32(p + 20);
        msg.u.welcome.epoch = read_u32(p + 24);
        memcpy(msg.u.welcome.token, p + 28, WS_WIRE_TOKEN_SIZE);
        break;
    case WS_MSG_REPLY: {
        uint32_t status;

        if (msg_len != 24u)
            return WS_ERR_INVALID;
        status = read_u32(p + 16);
        if (status > WS_ERR_OFFLINE)
            return WS_ERR_INVALID;
        msg.u.reply.status = status;
        msg.u.reply.value = read_u32(p + 20);
        break;
    }
    case WS_MSG_WINDOW_INFO: {
        uint32_t alpha_bits;
        uint32_t on_screen;

        if (msg_len != 60u)
            return WS_ERR_INVALID;
        alpha_bits = read_u32(p + 48);
        if (!f32_finite(alpha_bits))
            return WS_ERR_INVALID;
        on_screen = read_u32(p + 56);
        if (on_screen > 1u)
            return WS_ERR_INVALID;
        msg.u.info.window = read_u32(p + 16);
        msg.u.info.client = read_u32(p + 20);
        msg.u.info.pid = read_u32(p + 24);
        msg.u.info.bounds.x = read_i32(p + 28);
        msg.u.info.bounds.y = read_i32(p + 32);
        msg.u.info.bounds.width = read_i32(p + 36);
        msg.u.info.bounds.height = read_i32(p + 40);
        msg.u.info.level = read_i32(p + 44);
        msg.u.info.alpha = f32_from_bits(alpha_bits);
        msg.u.info.flags = read_u32(p + 52);
        msg.u.info.on_screen = on_screen;
        break;
    }
    case WS_MSG_EVENT:
        if (msg_len != 100u)
            return WS_ERR_INVALID;
        if (!decode_event(p, &msg.u.event))
            return WS_ERR_INVALID;
        break;
    case WS_MSG_VISIBILITY: {
        uint32_t visible;

        if (msg_len != 24u)
            return WS_ERR_INVALID;
        visible = read_u32(p + 20);
        if (visible > 1u)
            return WS_ERR_INVALID;
        msg.u.visibility.window = read_u32(p + 16);
        msg.u.visibility.visible = visible;
        break;
    }
    case WS_MSG_SURFACE_RELEASED:
        if (msg_len != 24u)
            return WS_ERR_INVALID;
        msg.u.released.surface = read_u32(p + 16);
        msg.u.released.commit_serial = read_u32(p + 20);
        break;
    case WS_MSG_PRESENTED:
        if (msg_len != 32u)
            return WS_ERR_INVALID;
        if (!all_zero(p + 20, 4))
            return WS_ERR_INVALID;
        msg.u.presented.commit_serial = read_u32(p + 16);
        msg.u.presented.time_ns = read_u64(p + 24);
        break;
    case WS_MSG_DISPLAY_INFO:
        if (msg_len != 44u)
            return WS_ERR_INVALID;
        msg.u.display.id = read_u32(p + 16);
        msg.u.display.bounds.x = read_i32(p + 20);
        msg.u.display.bounds.y = read_i32(p + 24);
        msg.u.display.bounds.width = read_i32(p + 28);
        msg.u.display.bounds.height = read_i32(p + 32);
        msg.u.display.scale = read_u32(p + 36);
        msg.u.display.refresh_mhz = read_u32(p + 40);
        break;
    default:
        return WS_ERR_INVALID;
    }
    *out = msg;
    return WS_OK;
}

size_t ws_wire_encode(const struct ws_message *message, void *buffer, size_t capacity)
{
    uint8_t *p = (uint8_t *)buffer;
    size_t len;

    if (message == NULL)
        return 0;
    switch (message->type) {
    case WS_MSG_HELLO:
        if (message->u.hello.version_min > message->u.hello.version_max)
            return 0;
        // The pair goes together: no claim without a token, no token without a claim.
        if ((message->u.hello.former_epoch == 0) !=
            all_zero(message->u.hello.former_token, WS_WIRE_TOKEN_SIZE))
            return 0;
        len = 60u;
        break;
    case WS_MSG_CREATE_WINDOW:
    case WS_MSG_LIST_DISPLAYS:
    case WS_MSG_DISPLAYS_CHANGED:
        len = WS_WIRE_HEADER_SIZE;
        break;
    case WS_MSG_QUERY_WINDOW:
    case WS_MSG_SET_KEY_WINDOW:
        len = 20u;
        break;
    case WS_MSG_RESTORE_WINDOW:
    case WS_MSG_WINDOW_CREATED:
        len = 52u;
        break;
    case WS_MSG_LIST_WINDOWS:
        if (message->u.list.all > 1u)
            return 0;
        len = 20u;
        break;
    case WS_MSG_ADD_SURFACE:
        if (message->u.add_surface.surface == 0)
            return 0;
        len = 32u;
        break;
    case WS_MSG_REMOVE_SURFACE:
        len = 20u;
        break;
    case WS_MSG_ACTIVATE:
        if (message->u.activate.active > 1u)
            return 0;
        len = 20u;
        break;
    case WS_MSG_SET_CURSOR:
        if (!cursor_valid(&message->u.cursor))
            return 0;
        len = 36u;
        break;
    case WS_MSG_WELCOME:
        if (message->u.welcome.version != WS_WIRE_VERSION)
            return 0;
        len = 60u;
        break;
    case WS_MSG_REPLY:
        if (message->u.reply.status > WS_ERR_OFFLINE)
            return 0;
        len = 24u;
        break;
    case WS_MSG_WINDOW_INFO:
        if (!f32_finite(float_bits(message->u.info.alpha)))
            return 0;
        if (message->u.info.on_screen > 1u)
            return 0;
        len = 60u;
        break;
    case WS_MSG_EVENT:
        if (!event_valid(&message->u.event))
            return 0;
        len = 100u;
        break;
    case WS_MSG_VISIBILITY:
        if (message->u.visibility.visible > 1u)
            return 0;
        len = 24u;
        break;
    case WS_MSG_SURFACE_RELEASED:
        len = 24u;
        break;
    case WS_MSG_PRESENTED:
        len = 32u;
        break;
    case WS_MSG_DISPLAY_INFO:
        len = 44u;
        break;
    case WS_MSG_COMMIT:
    default:
        return 0;
    }
    if (p == NULL || capacity < len)
        return 0;
    write_u32(p + 0, WS_WIRE_MAGIC);
    write_u16(p + 4, (uint16_t)WS_WIRE_VERSION);
    write_u16(p + 6, message->type);
    write_u32(p + 8, (uint32_t)len);
    write_u32(p + 12, message->serial);
    switch (message->type) {
    case WS_MSG_HELLO:
        write_u16(p + 16, message->u.hello.version_min);
        write_u16(p + 18, message->u.hello.version_max);
        write_u32(p + 20, message->u.hello.former_epoch);
        write_u32(p + 24, message->u.hello.former_client);
        memcpy(p + 28, message->u.hello.former_token, WS_WIRE_TOKEN_SIZE);
        break;
    case WS_MSG_CREATE_WINDOW:
    case WS_MSG_LIST_DISPLAYS:
    case WS_MSG_DISPLAYS_CHANGED:
        break;
    case WS_MSG_QUERY_WINDOW:
    case WS_MSG_SET_KEY_WINDOW:
        write_u32(p + 16, message->u.window.window);
        break;
    case WS_MSG_RESTORE_WINDOW:
    case WS_MSG_WINDOW_CREATED:
        write_u32(p + 16, message->u.ticket.window);
        memcpy(p + 20, message->u.ticket.ticket, WS_WIRE_TOKEN_SIZE);
        break;
    case WS_MSG_LIST_WINDOWS:
        write_u32(p + 16, message->u.list.all);
        break;
    case WS_MSG_ADD_SURFACE:
        write_u32(p + 16, message->u.add_surface.surface);
        write_u32(p + 20, message->u.add_surface.width);
        write_u32(p + 24, message->u.add_surface.height);
        write_u32(p + 28, message->u.add_surface.row_bytes);
        break;
    case WS_MSG_REMOVE_SURFACE:
        write_u32(p + 16, message->u.surface.surface);
        break;
    case WS_MSG_ACTIVATE:
        write_u32(p + 16, message->u.activate.active);
        break;
    case WS_MSG_SET_CURSOR:
        write_u32(p + 16, message->u.cursor.shape);
        write_u32(p + 20, message->u.cursor.surface);
        write_u32(p + 24, message->u.cursor.scale);
        write_i32(p + 28, message->u.cursor.hot_x);
        write_i32(p + 32, message->u.cursor.hot_y);
        break;
    case WS_MSG_WELCOME:
        write_u16(p + 16, message->u.welcome.version);
        write_u16(p + 18, 0);
        write_u32(p + 20, message->u.welcome.client);
        write_u32(p + 24, message->u.welcome.epoch);
        memcpy(p + 28, message->u.welcome.token, WS_WIRE_TOKEN_SIZE);
        break;
    case WS_MSG_REPLY:
        write_u32(p + 16, message->u.reply.status);
        write_u32(p + 20, message->u.reply.value);
        break;
    case WS_MSG_WINDOW_INFO:
        write_u32(p + 16, message->u.info.window);
        write_u32(p + 20, message->u.info.client);
        write_u32(p + 24, message->u.info.pid);
        write_i32(p + 28, message->u.info.bounds.x);
        write_i32(p + 32, message->u.info.bounds.y);
        write_i32(p + 36, message->u.info.bounds.width);
        write_i32(p + 40, message->u.info.bounds.height);
        write_i32(p + 44, message->u.info.level);
        write_u32(p + 48, float_bits(message->u.info.alpha));
        write_u32(p + 52, message->u.info.flags);
        write_u32(p + 56, message->u.info.on_screen);
        break;
    case WS_MSG_EVENT:
        write_event(p, &message->u.event);
        break;
    case WS_MSG_VISIBILITY:
        write_u32(p + 16, message->u.visibility.window);
        write_u32(p + 20, message->u.visibility.visible);
        break;
    case WS_MSG_SURFACE_RELEASED:
        write_u32(p + 16, message->u.released.surface);
        write_u32(p + 20, message->u.released.commit_serial);
        break;
    case WS_MSG_PRESENTED:
        write_u32(p + 16, message->u.presented.commit_serial);
        write_u32(p + 20, 0);
        write_u64(p + 24, message->u.presented.time_ns);
        break;
    case WS_MSG_DISPLAY_INFO:
        write_u32(p + 16, message->u.display.id);
        write_i32(p + 20, message->u.display.bounds.x);
        write_i32(p + 24, message->u.display.bounds.y);
        write_i32(p + 28, message->u.display.bounds.width);
        write_i32(p + 32, message->u.display.bounds.height);
        write_u32(p + 36, message->u.display.scale);
        write_u32(p + 40, message->u.display.refresh_mhz);
        break;
    default:
        return 0;
    }
    return len;
}

size_t ws_wire_refuse_hello(const void *hello, size_t length, void *buffer, size_t capacity)
{
    const uint8_t *from = (const uint8_t *)hello;
    struct ws_message reply;
    size_t written;

    if (from == NULL || length < WS_WIRE_HEADER_SIZE || read_u32(from) != WS_WIRE_MAGIC ||
        read_u16(from + 4) == WS_WIRE_VERSION || read_u16(from + 6) != WS_MSG_HELLO ||
        read_u32(from + 8) != length || read_u32(from + 12) == 0)
        return 0;
    memset(&reply, 0, sizeof(reply));
    reply.type = WS_MSG_REPLY;
    reply.serial = read_u32(from + 12);
    reply.u.reply.status = WS_ERR_VERSION;
    written = ws_wire_encode(&reply, buffer, capacity);
    if (written != 0)
        write_u16((uint8_t *)buffer + 4, read_u16(from + 4));
    return written;
}

bool ws_wire_next_op(const struct ws_message *commit, size_t *offset, struct ws_op *out)
{
    const uint8_t *record;

    if (commit == NULL || offset == NULL || out == NULL || commit->type != WS_MSG_COMMIT)
        return false;
    if (commit->u.commit.bytes == NULL || *offset >= commit->u.commit.size)
        return false;
    if (commit->u.commit.size - *offset < WS_OP_SIZE)
        return false;
    record = commit->u.commit.bytes + *offset;
    memset(out, 0, sizeof(*out));
    out->kind = read_u16(record + 0);
    out->window = read_u32(record + 4);
    switch (out->kind) {
    case WS_OP_SET_BOUNDS:
        out->u.bounds.x = read_i32(record + 8);
        out->u.bounds.y = read_i32(record + 12);
        out->u.bounds.width = read_i32(record + 16);
        out->u.bounds.height = read_i32(record + 20);
        break;
    case WS_OP_SET_LEVEL:
        out->u.level = read_i32(record + 8);
        break;
    case WS_OP_ORDER:
        out->u.order.place = read_u32(record + 8);
        out->u.order.relative = read_u32(record + 12);
        break;
    case WS_OP_SET_ALPHA:
        out->u.alpha = f32_from_bits(read_u32(record + 8));
        break;
    case WS_OP_SET_FLAGS:
        out->u.flags = read_u32(record + 8);
        break;
    case WS_OP_SET_SURFACE:
        out->u.contents.surface = read_u32(record + 8);
        out->u.contents.width = read_u32(record + 12);
        out->u.contents.height = read_u32(record + 16);
        out->u.contents.damage.x = read_i32(record + 20);
        out->u.contents.damage.y = read_i32(record + 24);
        out->u.contents.damage.width = read_i32(record + 28);
        out->u.contents.damage.height = read_i32(record + 32);
        break;
    case WS_OP_DESTROY:
        break;
    default:
        return false;
    }
    *offset += WS_OP_SIZE;
    return true;
}

void ws_commit_begin(struct ws_commit_writer *writer, void *buffer, size_t capacity,
                     uint32_t serial)
{
    uint8_t *bytes = (uint8_t *)buffer;

    if (writer == NULL)
        return;
    writer->buffer = bytes;
    writer->capacity = capacity;
    writer->length = 0;
    writer->count = 0;
    writer->failed = true;
    if (bytes == NULL || capacity < WS_COMMIT_FIXED_SIZE)
        return;
    write_u32(bytes + 0, WS_WIRE_MAGIC);
    write_u16(bytes + 4, (uint16_t)WS_WIRE_VERSION);
    write_u16(bytes + 6, (uint16_t)WS_MSG_COMMIT);
    write_u32(bytes + 8, (uint32_t)WS_COMMIT_FIXED_SIZE);
    write_u32(bytes + 12, serial);
    write_u32(bytes + 16, 0);
    writer->length = WS_COMMIT_FIXED_SIZE;
    writer->failed = false;
}

bool ws_commit_add(struct ws_commit_writer *writer, const struct ws_op *op)
{
    uint8_t *record;

    if (writer == NULL)
        return false;
    if (op == NULL) {
        writer->failed = true;
        return false;
    }
    if (writer->failed)
        return false;
    if (writer->count >= WS_WIRE_MAX_OPS || !op_fields_valid(op)) {
        writer->failed = true;
        return false;
    }
    if (writer->length > writer->capacity || writer->capacity - writer->length < WS_OP_SIZE ||
        writer->length > WS_WIRE_MAX_MESSAGE - WS_OP_SIZE) {
        writer->failed = true;
        return false;
    }
    record = writer->buffer + writer->length;
    write_op_record(record, op);
    writer->length += WS_OP_SIZE;
    writer->count++;
    return true;
}

size_t ws_commit_end(struct ws_commit_writer *writer)
{
    if (writer == NULL || writer->failed)
        return 0;
    write_u32(writer->buffer + 8, (uint32_t)writer->length);
    write_u32(writer->buffer + 16, writer->count);
    return writer->length;
}
