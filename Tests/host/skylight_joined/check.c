// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// WS-11: the client half and the server half joined in one process. The bytes of the client's
// host send go straight into ws_server_receive; the bytes of the server's host send go straight
// into ws_client_receive. Between them sits a queue that can be delayed, filled and cut, with
// a fixed seed, so that the picture is checked under real transport faults.
//
// The expected picture is drawn by a reference compositor written from the formula in
// ws_composite.h alone: background, then the layers front to back, source picking and
// blending as documented, nearest-pixel stretching, opaque layers that hide the ones below.

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "ws_client.h"
#include "ws_composite.h"
#include "ws_server.h"
#include "ws_wire.h"

static unsigned long checks;
static unsigned long failed;
static int quiet; // failing restart rounds: recorded, not counted

#define CHECK(cond)                                                                                \
    do {                                                                                           \
        checks++;                                                                                  \
        if (!(cond)) {                                                                             \
            if (quiet == 0) {                                                                      \
                failed++;                                                                          \
                fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);                    \
            }                                                                                      \
        }                                                                                          \
    } while (0)

#define WIDTH 171
#define HEIGHT 111
#define SCALE 2
#define PRNG_N 624

// ---------------------------------------------------------------- fixed-seed generator

static struct {
    uint32_t state[PRNG_N];
    size_t index;
} prng;

static void prng_seed(uint32_t seed)
{
    prng.state[0] = seed;
    for (size_t i = 1; i < PRNG_N; i++)
        prng.state[i] =
            (uint32_t)(1812433253u * (prng.state[i - 1] ^ (prng.state[i - 1] >> 30)) + i);
    prng.index = PRNG_N;
}

static uint32_t prng_next(void)
{
    if (prng.index >= PRNG_N) {
        for (size_t i = 0; i < PRNG_N; i++) {
            uint32_t y =
                (prng.state[i] & 0x80000000u) | (prng.state[(i + 1) % PRNG_N] & 0x7fffffffu);
            uint32_t next = prng.state[(i + 397) % PRNG_N] ^ (y >> 1);
            if (y & 1)
                next ^= 2567483615u;
            prng.state[i] = next;
        }
        prng.index = 0;
    }
    uint32_t y = prng.state[prng.index++];
    y ^= y >> 11;
    y ^= (y << 7) & 0x9d2c5680u;
    y ^= (y << 15) & 0xefc60000u;
    y ^= y >> 18;
    return y;
}

// ---------------------------------------------------------------- the joined queues

// Two directions of bytes. delay_ns: nothing before that time is delivered. fill: bytes
// accepted but not given until cut. cut_at: everything from here on in one direction is
// dropped, as when a connection dies mid-message.
#define QBUF (1 << 16)

// The memory the client passed with each ADD_SURFACE, by the order it was sent in.
// The server numbers a client's surfaces from 1 in that order, so the host's map can
// give the server back exactly the bytes the client meant.
static void *surface_memory[512];
static size_t surfaces_added;

uint64_t transport_now;

struct dir_queue {
    uint8_t bytes[QBUF];
    size_t length;
    size_t given;      // how much has been handed to the receiver
    uint64_t ready_ns; // deliver nothing before this time
    size_t stream;     // bytes ever handed over: the fault offsets count on this
    size_t fill_from;  // QBUF_MAX: no fill; else bytes from here wait for cut_fill
    size_t cut_at;     // SIZE_MAX: no cut; else bytes from here are dropped
    bool cut_done;     // the cut struck: nothing is delivered again
};

#define NO_FILL ((size_t) - 1)
#define NO_CUT ((size_t) - 1)

static struct {
    struct dir_queue c2s; // client to server
    struct dir_queue s2c; // server to client
    uint64_t now_ns;
} transport;

static void transport_reset(void)
{
    memset(&transport, 0, sizeof transport);
    transport.c2s.fill_from = NO_FILL;
    transport.c2s.cut_at = NO_CUT;
    transport.s2c.fill_from = NO_FILL;
    transport.s2c.cut_at = NO_CUT;
    memset(surface_memory, 0, sizeof surface_memory);
    surfaces_added = 0;
}

// A new connection over the same transport: the queues start empty, the old bytes
// died with the old connection. The server numbers the new row's surfaces from 1 again.
static void transport_renewed(void)
{
    memset(&transport.c2s, 0, sizeof transport.c2s);
    memset(&transport.s2c, 0, sizeof transport.s2c);
    transport.c2s.fill_from = NO_FILL;
    transport.c2s.cut_at = NO_CUT;
    transport.s2c.fill_from = NO_FILL;
    transport.s2c.cut_at = NO_CUT;
    surfaces_added = 0;
}

// The client's send callback: into the client-to-server direction.
static bool client_send(void *context, const void *bytes, size_t length, void *memory)
{
    (void)context;
    if (memory != NULL && surfaces_added < sizeof surface_memory / sizeof surface_memory[0])
        surface_memory[surfaces_added++] = memory;
    struct dir_queue *q = &transport.c2s;
    if (q->length + length > QBUF)
        return false;
    memcpy(q->bytes + q->length, bytes, length);
    q->length += length;
    return true;
}

static void client_forget(void *context, void *memory)
{
    (void)context;
    (void)memory;
}

static const struct ws_client_host client_host = {
    .context = NULL,
    .send = client_send,
    .forget_memory = client_forget,
};

enum ws_send_result server_send(void *context, ws_client_id client, const void *bytes,
                                size_t length);

static bool server_map(void *context, ws_client_id client, const struct ws_surface_info *info,
                       struct ws_image *out);
static void server_unmap(void *context, ws_client_id client, uint32_t surface);
static bool server_begin_frame(void *context, uint32_t display, struct ws_image *out,
                               uint32_t *age);
static void server_end_frame(void *context, uint32_t display, uint64_t vsync_ns,
                             const struct ws_region *drawn);

static const struct ws_server_host server_host = {
    .context = NULL,
    .send = server_send,
    .map_surface = server_map,
    .unmap_surface = server_unmap,
    .begin_frame = server_begin_frame,
    .end_frame = server_end_frame,
};

// The server's send callback: into the server-to-client direction.
enum ws_send_result server_send(void *context, ws_client_id client, const void *bytes,
                                size_t length)
{
    (void)context;
    (void)client;
    struct dir_queue *q = &transport.s2c;
    if (q->length + length > QBUF)
        return WS_SEND_FULL;
    memcpy(q->bytes + q->length, bytes, length);
    q->length += length;
    return WS_SEND_OK;
}

// Deliver one message in one direction; false when the receiver refused. The wire has no
// outer framing: the length of the whole message stands at offset 8 of the message itself
// (ws_wire.c, the header). The receiver is called with exactly one whole message.
static bool dir_deliver(struct dir_queue *q,
                        enum ws_status (*receive)(void *, const void *, size_t), void *receiver)
{
    for (;;) {
        if (q->cut_done) {
            return true;
        }
        if (q->given >= q->length)
            return true;
        if (q->cut_at != NO_CUT && q->stream >= q->cut_at) {
            q->cut_done = true; // the rest never comes: the connection is cut
            return true;
        }
        if (q->fill_from != NO_FILL && q->stream >= q->fill_from) {
            return true; // the fill holds the rest
        }
        if (q->length - q->given < WS_WIRE_HEADER_SIZE)
            return true; // an incomplete header waits for more bytes
        uint32_t whole =
            (uint32_t)q->bytes[q->given + 8] | ((uint32_t)q->bytes[q->given + 9] << 8) |
            ((uint32_t)q->bytes[q->given + 10] << 16) | ((uint32_t)q->bytes[q->given + 11] << 24);
        if (whole < WS_WIRE_HEADER_SIZE || whole > WS_WIRE_MAX_MESSAGE)
            return true; // not a message the receiver may see yet
        if (q->length - q->given < whole)
            return true; // the body waits for more bytes
        enum ws_status status = receive(receiver, q->bytes + q->given, whole);
        q->given += whole;
        q->stream += whole;
        if (status != WS_OK)
            return false;
        // the delivered prefix is over: keep only the undelivered tail, so a long
        // session cannot fill the queue
        memmove(q->bytes, q->bytes + q->given, q->length - q->given);
        q->length -= q->given;
        q->given = 0;
    }
}

static ws_client_id joined_client_id;

// One message to the server. After a reconnect the server gives a NEW client number, so
// the shim follows the one the harness last connected.
static enum ws_status server_receive_shim(void *receiver, const void *bytes, size_t length)
{
    enum ws_status status = ws_server_receive((struct ws_server *)receiver, joined_client_id, bytes,
                                              length, transport_now);
    // The socket took a whole message, so it is writable again: the server hands over
    // everything it has staged (WELCOME, replies, notices) only through ws_server_writable.
    ws_server_writable((struct ws_server *)receiver, joined_client_id);
    return status;
}

static struct ws_server *server;
static struct ws_client *client;

static bool pump_client_to_server(void)
{
    return dir_deliver(&transport.c2s, server_receive_shim, server);
}

static enum ws_status client_receive_shim(void *receiver, const void *bytes, size_t length)
{
    return ws_client_receive((struct ws_client *)receiver, bytes, length);
}

// The client's receive wrapper: one function, one object.
static bool pump_server_to_client(void)
{
    return dir_deliver(&transport.s2c, client_receive_shim, client);
}

// Pump until neither direction moves a byte: a partial message at the tail of a
// queue reports "waiting" forever, so progress, not the return value, ends the loop.
// Progress counts on stream, not given: the compaction after every delivered
// message puts given back to zero while the bytes did move.
static void pump(void)
{
    for (;;) {
        size_t c0 = transport.c2s.stream, s0 = transport.s2c.stream;
        if (!pump_client_to_server() || !pump_server_to_client())
            return;
        if (transport.c2s.stream == c0 && transport.s2c.stream == s0)
            return;
    }
}

// ---------------------------------------------------------------- the two ends

static uint8_t token_bytes[WS_WIRE_TOKEN_SIZE];

static void host_token(void *context, uint32_t epoch, ws_client_id client_id,
                       uint8_t out[WS_WIRE_TOKEN_SIZE])
{
    (void)context;
    for (size_t i = 0; i < WS_WIRE_TOKEN_SIZE; i++)
        out[i] = (uint8_t)(epoch * 131u + client_id * 17u + i * 7u);
    for (size_t i = 0; i < WS_WIRE_TOKEN_SIZE; i++)
        token_bytes[i] = out[i];
}

static bool server_map(void *context, ws_client_id client_id, const struct ws_surface_info *info,
                       struct ws_image *out)
{
    (void)context;
    (void)client_id;
    // The harness maps every surface to the memory the client passed when it sent the
    // ADD_SURFACE: the server's numbers run from 1 in that order.
    static uint8_t pool[64 * 64 * 4];
    size_t slot = 0;
    if (info->surface >= 1 && info->surface <= sizeof surface_memory / sizeof surface_memory[0])
        slot = info->surface - 1;
    out->pixels = surface_memory[slot] != NULL ? surface_memory[slot] : pool;
    out->width = info->width;
    out->height = info->height;
    out->row_bytes = info->row_bytes;
    return true;
}

static void server_unmap(void *context, ws_client_id client_id, uint32_t surface)
{
    (void)context;
    (void)client_id;
    (void)surface;
}

#define FRAME_BYTES (WIDTH * SCALE * HEIGHT * SCALE * 4)
static uint8_t frame_a[FRAME_BYTES];
static uint8_t frame_b[FRAME_BYTES];
static uint8_t *frame_shown = frame_a; // what is on the screen now
static uint8_t *frame_free = frame_b;  // free for the frame being composed
static uint32_t frames_drawn;
static uint64_t pacer_clock;

static bool server_begin_frame(void *context, uint32_t display, struct ws_image *out, uint32_t *age)
{
    (void)context;
    if (display != 1 || frames_drawn >= 4096)
        return false;
    // the new frame starts from what is on the screen: the server owes only the damage
    memcpy(frame_free, frame_shown, FRAME_BYTES);
    out->pixels = frame_free;
    out->width = WIDTH * SCALE;
    out->height = HEIGHT * SCALE;
    out->row_bytes = (size_t)WIDTH * SCALE * 4;
    *age = 0;
    return true;
}

static void server_end_frame(void *context, uint32_t display, uint64_t vsync_ns,
                             const struct ws_region *drawn)
{
    (void)context;
    (void)display;
    (void)drawn;
    if (vsync_ns == 0)
        return; // drawing failed: the buffer is not shown, the screen keeps the old frame
    // the new frame is on the screen; the old one's buffer is free again
    uint8_t *tmp = frame_free;
    frame_free = frame_shown;
    frame_shown = tmp;
    frames_drawn++;
}

static uint32_t server_epoch = 7;
static struct ws_display display_buffered;
static struct ws_server_config config_buffered;
static void config_set(uint32_t epoch)
{
    config_buffered = (struct ws_server_config){
        .epoch = epoch,
        .background = 0xFF202020u,
        .budget_ns = 4000000,
        .token = host_token,
    };
}

static void joined_create(void)
{
    transport_reset();
    frames_drawn = 0;
    pacer_clock = 0;
    frame_shown = frame_a;
    frame_free = frame_b;
    memset(frame_a, 0, sizeof frame_a);
    memset(frame_b, 0, sizeof frame_b);
    display_buffered = (struct ws_display){
        .id = 1,
        .bounds = {.x = 0, .y = 0, .width = WIDTH, .height = HEIGHT},
        .scale = SCALE,
        .refresh_mhz = 60000,
    };
    config_set(server_epoch);
    server = ws_server_create(&config_buffered, &server_host);
    CHECK(server != NULL);
    if (server == NULL)
        return;
    CHECK(ws_server_set_displays(server, &display_buffered, 1, 1000) == WS_OK);
    client = ws_client_create(&client_host);
    CHECK(client != NULL);
}

static void joined_destroy(void)
{
    ws_client_destroy(client);
    client = NULL;
    ws_server_destroy(server);
    server = NULL;
}

// The fault rounds run the script knowing the stream may die under it: a step that
// cannot finish marks the script dead instead of failing the run.
static bool script_tolerant;
static bool script_dead;

static bool script_step(bool ok)
{
    if (ok)
        return true;
    if (script_tolerant) {
        script_dead = true;
        return false;
    }
    CHECK(ok);
    return false;
}

// The server connects the client (the pid comes from the kernel), then the client greets
// and the server welcomes it: READY, with the DISPLAYS_CHANGED notice drained.
static ws_client_id joined_greet(void)
{
    uint32_t pid = 4242;
    if (!script_step(ws_server_connect(server, pid, &joined_client_id) == WS_OK))
        return 0;
    if (!script_step(joined_client_id != 0))
        return 0;
    if (!script_step(ws_client_connected(client) == WS_OK))
        return 0;
    pump();
    struct ws_message n;
    while (ws_client_next_notice(client, &n))
        ;
    if (!script_step(ws_client_state(client) == WS_CLIENT_READY))
        return joined_client_id;
    return joined_client_id;
}

// ---------------------------------------------------------------- reference compositor

struct ref_layer {
    struct ws_rect bounds; // global points
    const uint32_t *pixels;
    uint32_t img_w, img_h;
    float alpha;
    bool opaque;
};

// The composite's own arithmetic, per ws_composite.h and ws_composite.c: with a the layer
// alpha as a whole number, s' = round(s * a / 255) for every channel including the source's
// own alpha, and out = s' + round(d * (255 - s'.alpha) / 255), limited to 255, for every
// channel including the destination's alpha. Channels: B, G, R, A from the low byte up.
static uint32_t ref_scale(uint32_t c, uint32_t by)
{
    uint32_t t = c * by + 128; // the same rounding as scale_pair in ws_composite.c
    return (t + (t >> 8)) >> 8;
}

static uint32_t ref_over(uint32_t d, uint32_t s, uint32_t a)
{
    uint32_t sp_b = ref_scale(s & 0xff, a);
    uint32_t sp_g = ref_scale((s >> 8) & 0xff, a);
    uint32_t sp_r = ref_scale((s >> 16) & 0xff, a);
    uint32_t sp_a = ref_scale((s >> 24) & 0xff, a);
    uint32_t rest = 255 - sp_a;
    uint32_t b = sp_b + ref_scale(d & 0xff, rest);
    uint32_t g = sp_g + ref_scale((d >> 8) & 0xff, rest);
    uint32_t r = sp_r + ref_scale((d >> 16) & 0xff, rest);
    uint32_t da = sp_a + ref_scale((d >> 24) & 0xff, rest);
    b = b > 255 ? 255 : b;
    g = g > 255 ? 255 : g;
    r = r > 255 ? 255 : r;
    da = da > 255 ? 255 : da;
    return b | g << 8 | r << 16 | da << 24;
}

// Draws the damage back to front: the background, then each layer's part inside the
// damage with the over above. Layers arrive front to back (ws_composite.h), so the loop
// runs from the end; a pixel under an opaque layer ends at that layer's own value, which
// is what the composite's store pieces keep too.
static void ref_draw(uint32_t *target, uint32_t target_w, uint32_t target_h, struct ws_rect display,
                     uint32_t scale, const struct ref_layer *layers, size_t count,
                     struct ws_rect damage, uint32_t background)
{
    (void)target_h;
    int32_t y0 = damage.y < display.y ? display.y : damage.y;
    int32_t x0 = damage.x < display.x ? display.x : damage.x;
    int32_t y1 = damage.y + damage.height > display.y + display.height ? display.y + display.height
                                                                       : damage.y + damage.height;
    int32_t x1 = damage.x + damage.width > display.x + display.width ? display.x + display.width
                                                                     : damage.x + damage.width;
    for (int32_t py = y0; py < y1; py++) {
        for (int32_t px = x0; px < x1; px++) {
            uint32_t *out = target + (size_t)(py - display.y) * scale * target_w +
                            (size_t)((px - display.x) * (int32_t)scale);
            for (uint32_t sy = 0; sy < scale; sy++) {
                uint32_t *row = out + (size_t)sy * target_w;
                for (uint32_t sx = 0; sx < scale; sx++)
                    row[sx] = background | 0xFF000000u;
            }
        }
    }
    for (size_t i = count; i-- > 0;) {
        const struct ref_layer *l = &layers[i];
        uint32_t a = (uint32_t)((double)l->alpha * 255.0 + 0.5);
        if (l->pixels == NULL || a == 0)
            continue;
        int32_t by0 = l->bounds.y < y0 ? y0 : l->bounds.y;
        int32_t bx0 = l->bounds.x < x0 ? x0 : l->bounds.x;
        int32_t by1 = l->bounds.y + l->bounds.height > y1 ? y1 : l->bounds.y + l->bounds.height;
        int32_t bx1 = l->bounds.x + l->bounds.width > x1 ? x1 : l->bounds.x + l->bounds.width;
        for (int32_t py = by0; py < by1; py++) {
            for (int32_t px = bx0; px < bx1; px++) {
                // nearest-pixel source, per ws_composite.h
                int32_t dx = px - l->bounds.x;
                int32_t dy = py - l->bounds.y;
                uint32_t src_x =
                    (2u * (uint32_t)dx + 1u) * l->img_w / (2u * (uint32_t)l->bounds.width);
                uint32_t src_y =
                    (2u * (uint32_t)dy + 1u) * l->img_h / (2u * (uint32_t)l->bounds.height);
                uint32_t s = l->pixels[(size_t)src_y * l->img_w + src_x];
                uint32_t *out = target + (size_t)(py - display.y) * scale * target_w +
                                (size_t)((px - display.x) * (int32_t)scale);
                for (uint32_t sy = 0; sy < scale; sy++) {
                    uint32_t *row = out + (size_t)sy * target_w;
                    for (uint32_t sx = 0; sx < scale; sx++)
                        row[sx] = ref_over(row[sx], s, a);
                }
            }
        }
    }
}

// ---------------------------------------------------------------- the script

// A window with a plain surface, on screen, over the background.
struct script_window {
    ws_window_id id;
    uint32_t surface;
    uint32_t color_a, color_b;
    struct ws_rect bounds;
    float alpha;
};

static uint8_t surf_pixels[512][64 * 64 * 4];

static void surface_fill(uint32_t slot, uint32_t w, uint32_t h, uint32_t color)
{
    for (uint32_t y = 0; y < h; y++)
        for (uint32_t x = 0; x < w; x++)
            memcpy(surf_pixels[slot] + ((size_t)y * w + x) * 4, &color, 4);
}

static void script_window_make(struct script_window *win, uint32_t slot, uint32_t color_a,
                               uint32_t color_b, int32_t x, int32_t y, int32_t w, int32_t h,
                               float alpha)
{
    memset(win, 0, sizeof *win);
    surface_fill(slot, 32, 32, color_a);
    uint32_t surface_number = 0;
    if (!script_step(ws_client_add_surface(client, surf_pixels[slot], 32, 32, 32 * 4,
                                           &surface_number) == WS_OK))
        return;
    pump();
    win->surface = surface_number;

    uint32_t serial = 0;
    if (!script_step(ws_client_request(client, WS_MSG_CREATE_WINDOW, 0, &serial) == WS_OK))
        return;
    pump();
    pump(); // the CREATE answer rides the queue after the server applied it
    struct ws_op op;
    struct ws_message reply;
    if (!script_step(ws_client_take_reply(client, serial, &reply)))
        return;
    if (!script_step(reply.u.reply.status == WS_OK && reply.u.reply.value != 0))
        return;
    win->id = reply.u.reply.value;

    memset(&op, 0, sizeof op);
    op.kind = WS_OP_SET_BOUNDS;
    op.window = win->id;
    op.u.bounds.x = x;
    op.u.bounds.y = y;
    op.u.bounds.width = w;
    op.u.bounds.height = h;
    if (!script_step(ws_client_change(client, &op) == WS_OK))
        return;

    memset(&op, 0, sizeof op);
    op.kind = WS_OP_SET_SURFACE;
    op.window = win->id;
    op.u.contents.surface = win->surface;
    op.u.contents.width = 32;
    op.u.contents.height = 32;
    if (!script_step(ws_client_change(client, &op) == WS_OK))
        return;

    memset(&op, 0, sizeof op);
    op.kind = WS_OP_SET_ALPHA;
    op.window = win->id;
    op.u.alpha = alpha;
    if (!script_step(ws_client_change(client, &op) == WS_OK))
        return;

    memset(&op, 0, sizeof op);
    op.kind = WS_OP_ORDER;
    op.window = win->id;
    op.u.order.place = WS_PLACE_ABOVE;
    op.u.order.relative = 0;
    if (!script_step(ws_client_change(client, &op) == WS_OK))
        return;

    uint32_t commit_serial = 0;
    if (!script_step(ws_client_commit(client, &commit_serial) == WS_OK))
        return;
    pump();
    struct ws_message n;
    while (ws_client_next_notice(client, &n))
        ;
    win->color_a = color_a;
    win->color_b = color_b;
    win->alpha = alpha;
    win->bounds.x = x;
    win->bounds.y = y;
    win->bounds.width = w;
    win->bounds.height = h;
}

// The server's own arrow, from ws_server.c: black outline, white fill, clear elsewhere,
// 12 by 19 points, at the pointer (which never moves in this suite), in front of all.
#define ARROW_W 12
#define ARROW_H 19
static const char *const arrow_rows[ARROW_H] = {
    "K...........", "KK..........", "KWK.........", "KWWK........", "KWWWK.......",
    "KWWWWK......", "KWWWWWK.....", "KWWWWWWK....", "KWWWWWWWK...", "KWWWWWWWWK..",
    "KWWWWWWWWWK.", "KWWWWWWWWWWK", "KWWWWK......", "KWWKWWK.....", "KWZ.KWWK....",
    "KZ...KWWK...", "......KWWK..", ".......KWWK.", ".......KWWK."};

static void ref_draw_arrow(uint32_t *target, uint32_t target_w, uint32_t scale)
{
    for (int32_t py = 0; py < ARROW_H; py++) {
        for (int32_t px = 0; px < ARROW_W; px++) {
            char ch = arrow_rows[py][px];
            uint32_t color;
            if (ch == 'K')
                color = 0xFF000000u;
            else if (ch == 'W' || ch == 'Z')
                color = 0xFFFFFFFFu;
            else
                continue; // clear: what is below shows
            for (uint32_t sy = 0; sy < scale; sy++)
                for (uint32_t sx = 0; sx < scale; sx++)
                    target[(size_t)(py * (int32_t)scale + (int32_t)sy) * target_w +
                           (size_t)(px * (int32_t)scale + (int32_t)sx)] = color;
        }
    }
}

// The expected picture of the script: background, then the windows back to front, then
// the server's arrow in front of everything.
static void expected_picture(uint32_t *target, const struct script_window *wins, size_t count)
{
    struct ref_layer layers[9];
    size_t n = 0;
    // back to front: the later script windows are on top (each ORDER ABOVE 0)
    for (size_t i = count; i-- > 0;) {
        layers[n].bounds = wins[i].bounds;
        layers[n].pixels = (const uint32_t *)surf_pixels[i];
        layers[n].img_w = 32;
        layers[n].img_h = 32;
        layers[n].alpha = wins[i].alpha;
        layers[n].opaque = false;
        n++;
    }
    struct ws_rect display = {.x = 0, .y = 0, .width = WIDTH, .height = HEIGHT};
    struct ws_rect damage = display;
    uint32_t background = 0xFF202020u;
    ref_draw(target, WIDTH * SCALE, HEIGHT * SCALE, display, SCALE, layers, n, damage, background);
    ref_draw_arrow(target, WIDTH * SCALE, SCALE);
}

static void frame_compose(uint64_t now)
{
    // The pacer's first target is one refresh after its init and one refresh between
    // frames: step the clock to the next target, compose there, then the vsync that
    // shows the frame (which also emits PRESENTED, drained by the writable call).
    if (pacer_clock < now)
        pacer_clock = now;
    pacer_clock += 16666667;
    CHECK(ws_server_compose(server, pacer_clock) == WS_OK);
    ws_server_vsync(server, 1, pacer_clock + 5000000, pacer_clock);
    ws_server_writable(server, joined_client_id);
    pacer_clock += 16666667;
}

static bool picture_matches(const struct script_window *wins, size_t count)
{
    static uint32_t expected[WIDTH * SCALE * HEIGHT * SCALE];
    expected_picture(expected, wins, count);
    const uint32_t *got = (const uint32_t *)frame_shown;
    for (uint32_t y = 0; y < HEIGHT * SCALE; y++)
        for (uint32_t x = 0; x < WIDTH * SCALE; x++) {
            uint32_t e = expected[(size_t)y * (WIDTH * SCALE) + x];
            uint32_t g = got[(size_t)y * (WIDTH * SCALE) + x];
            if (e != g) {
                fprintf(stderr, "DIFF (%u,%u) exp %08x got %08x n=%zu row:", x, y, e, g, count);
                for (uint32_t i = x > 8 ? x - 8 : 0; i < x + 8; i++)
                    fprintf(stderr, " %08x/%08x", expected[(size_t)y * (WIDTH * SCALE) + i],
                            got[(size_t)y * (WIDTH * SCALE) + i]);
                fprintf(stderr, "\n");
                return false;
            }
        }
    return true;
}

// ---------------------------------------------------------------- the restart sweep

// The script up to a moment, then the connection lost, the client reconnects, and the
// picture must come back to what the reference draws. `stop` is how many client messages
// the first life may have before the loss.
static void round_restart(size_t stop)
{
    joined_create();
    if (server == NULL || client == NULL)
        return;
    joined_greet();
    struct script_window wins[3];
    memset(wins, 0, sizeof wins);
    size_t made = 0;
    // Up to `stop` messages: each window costs about four sends plus its add.
    for (size_t i = 0; i < 3 && made < stop; i++) {
        uint32_t k = (uint32_t)i;
        uint32_t color =
            0xFF000000u | ((k * 40u + 30u) << 16) | ((k * 60u + 50u) << 8) | (k * 80u + 70u);
        script_window_make(&wins[i], k, color, color, 10 + (int32_t)i * 20, 8 + (int32_t)i * 17,
                           60 - (int32_t)i * 8, 50 - (int32_t)i * 7, 0.5f + 0.1f * (float)i);
        made += 6;
    }
    frame_compose(2000);
    CHECK(picture_matches(wins, made / 6));

    // The server is killed and started again with the next epoch. Every window whose
    // create reply never arrived is lost to the client: it cannot restore what it
    // never knew, so the script keeps only the windows the client had numbers for.
    size_t known = 0;
    for (size_t i = 0; i < made / 6; i++)
        if (wins[i].id != 0)
            known = i + 1;
    ws_server_destroy(server);
    server = NULL;
    transport_renewed();
    server_epoch++;
    config_set(server_epoch);
    server = ws_server_create(&config_buffered, &server_host);
    CHECK(server != NULL);
    if (server == NULL)
        return;
    CHECK(ws_server_set_displays(server, &display_buffered, 1, 1000) == WS_OK);
    // the new server hands out its own client number for the same program
    CHECK(ws_server_connect(server, 4242, &joined_client_id) == WS_OK);
    ws_client_lost(client);
    pump();
    CHECK(ws_client_connected(client) == WS_OK);
    pump();
    unsigned guard = 0;
    while (ws_client_state(client) != WS_CLIENT_READY && guard++ < 500) {
        pump();
        ws_server_compose(server, 3000 + guard * 1000);
    }
    CHECK(ws_client_state(client) == WS_CLIENT_READY);
    frame_compose(4000);
    CHECK(picture_matches(wins, known));
    joined_destroy();
}

// ---------------------------------------------------------------- the transport faults

static void round_faults(void)
{
    static const struct {
        uint32_t seed;
        size_t fill_at; // message offset of the client->server direction to hold
        size_t cut_at;  // byte offset to cut from
    } faults[] = {
        {1, NO_FILL, 300},                      // cut mid-script
        {2, NO_FILL, NO_CUT}, {3, 200, NO_CUT}, // the fill holds one message
        {4, 120, 700},                          // fill, then a cut
        {5, NO_FILL, 40},                       // cut inside the greeting
    };
    prng_seed(42);
    (void)prng_next;
    for (size_t f = 0; f < sizeof faults / sizeof faults[0]; f++) {
        joined_create();
        if (server == NULL || client == NULL)
            return;
        transport.c2s.fill_from = faults[f].fill_at;
        transport.c2s.cut_at = faults[f].cut_at;
        script_tolerant = true;
        script_dead = false;
        joined_greet();
        struct script_window wins[2];
        memset(wins, 0, sizeof wins);
        if (!script_dead)
            script_window_make(&wins[0], 0, 0xFF302010u, 0xFF302010u, 12, 10, 50, 40, 0.75f);
        if (!script_dead)
            script_window_make(&wins[1], 1, 0xFF1050A0u, 0xFF1050A0u, 40, 30, 55, 45, 0.9f);
        script_tolerant = false;
        if (!script_dead) {
            // the stream never broke: the whole script's picture must come out
            frame_compose(5000);
            CHECK(picture_matches(wins, 2));
            joined_destroy();
            continue;
        }
        // The stream broke: the connection is dead. A new one over clean queues; the
        // claim in the HELLO (the WELCOME's epoch, number and token) hands the old
        // numbers back, and the restore replays every surface and window the client
        // had. A window whose CREATE answer was lost belongs to nobody: the takeover
        // removed the old connection's windows, and the client cannot restore a
        // number it never learned.
        ws_client_lost(client);
        transport_renewed();
        script_tolerant = true;
        CHECK(ws_server_connect(server, 4242, &joined_client_id) == WS_OK);
        CHECK(ws_client_connected(client) == WS_OK);
        unsigned guard = 0;
        while (ws_client_state(client) != WS_CLIENT_READY && guard++ < 500) {
            pump();
            ws_server_compose(server, 3000 + guard * 1000);
        }
        script_tolerant = false;
        CHECK(ws_client_state(client) == WS_CLIENT_READY);
        size_t known = 0;
        for (size_t i = 0; i < 2; i++)
            if (wins[i].id != 0)
                known = i + 1;
        frame_compose(6000);
        CHECK(picture_matches(wins, known));
        joined_destroy();
    }
}

// ---------------------------------------------------------------- the benchmark

static void bench(void)
{
    joined_create();
    if (server == NULL || client == NULL)
        return;
    joined_greet();
    // 500 windows over the display, then one commit with 100 changes.
    struct script_window wins[500];
    memset(wins, 0, sizeof wins);
    for (size_t i = 0; i < 500; i++) {
        int32_t x = (int32_t)(i % 25) * 6;
        int32_t y = (int32_t)(i / 25) * 8;
        script_window_make(&wins[i], (uint32_t)i, 0xFF402030u, 0xFF402030u, x, y, 30, 24, 0.5f);
    }
    struct timespec t0, t1;
    clock_gettime(CLOCK_MONOTONIC, &t0);
    for (size_t round = 0; round < 10; round++) {
        struct ws_op op;
        memset(&op, 0, sizeof op);
        for (size_t i = 0; i < 100; i++) {
            size_t w = (round * 100 + i) % 500;
            memset(&op, 0, sizeof op);
            op.kind = WS_OP_SET_BOUNDS;
            op.window = wins[w].id;
            op.u.bounds.x = (int32_t)((round * 100 + i) % 25) * 6;
            op.u.bounds.y = (int32_t)(((round * 100 + i) / 25) % 14) * 8;
            op.u.bounds.width = 30;
            op.u.bounds.height = 24;
            CHECK(ws_client_change(client, &op) == WS_OK);
        }
        uint32_t serial = 0;
        CHECK(ws_client_commit(client, &serial) == WS_OK);
        pump();
        frame_compose(10000 + round * 16666667);
    }
    clock_gettime(CLOCK_MONOTONIC, &t1);
    double ns = (double)(t1.tv_sec - t0.tv_sec) * 1e9 + (double)(t1.tv_nsec - t0.tv_nsec);
    fprintf(stderr, "bench: 10 rounds of 100 changes over 500 windows: %.1f ms per round\n",
            ns / 10.0 / 1e6);
    joined_destroy();
}

// ---------------------------------------------------------------- main

int main(void)
{
    // One window: the picture is the window over the background, half see-through.
    {
        joined_create();
        joined_greet();
        struct script_window w;
        memset(&w, 0, sizeof w);
        script_window_make(&w, 0, 0xFF804020u, 0xFF804020u, 20, 15, 80, 60, 0.5f);
        {
            uint32_t qs = 0, cs = 0;
            struct ws_message qr;
            if (ws_client_request(client, WS_MSG_QUERY_WINDOW, w.id, &qs) == WS_OK &&
                ws_client_commit(client, &cs) == WS_OK) {
                pump();
                if (ws_client_take_reply(client, qs, &qr))
                    fprintf(stderr,
                            "QUERY: status=%u win=%u bounds=%d,%d,%d,%d "
                            "alpha=%.3f on=%u\n",
                            (unsigned)qr.u.reply.status, (unsigned)qr.u.info.window,
                            qr.u.info.bounds.x, qr.u.info.bounds.y, qr.u.info.bounds.width,
                            qr.u.info.bounds.height, (double)qr.u.info.alpha,
                            (unsigned)qr.u.info.on_screen);
                else
                    fprintf(stderr, "QUERY: no reply\n");
            }
            else {
                fprintf(stderr, "QUERY: not sent\n");
            }
        }
        frame_compose(2000);
        {
            const uint32_t *px = (const uint32_t *)(const void *)frame_shown;
            uint32_t minx = ~0u, miny = ~0u, maxx = 0, maxy = 0;
            for (uint32_t yy = 0; yy < HEIGHT * SCALE; yy++)
                for (uint32_t xx = 0; xx < WIDTH * SCALE; xx++)
                    if (px[(size_t)yy * (WIDTH * SCALE) + xx] == 0xFF503020u) {
                        if (xx < minx)
                            minx = xx;
                        if (xx > maxx)
                            maxx = xx;
                        if (yy < miny)
                            miny = yy;
                        if (yy > maxy)
                            maxy = yy;
                    }
            fprintf(stderr, "PAINT window-color rect: x %u..%u y %u..%u\n", minx, maxx, miny, maxy);
        }
        frame_compose(60000);
        {
            const uint32_t *px = (const uint32_t *)(const void *)frame_shown;
            uint32_t minx = ~0u, miny = ~0u, maxx = 0, maxy = 0;
            for (uint32_t yy = 0; yy < HEIGHT * SCALE; yy++)
                for (uint32_t xx = 0; xx < WIDTH * SCALE; xx++)
                    if (px[(size_t)yy * (WIDTH * SCALE) + xx] == 0xFF503020u) {
                        if (xx < minx)
                            minx = xx;
                        if (xx > maxx)
                            maxx = xx;
                        if (yy < miny)
                            miny = yy;
                        if (yy > maxy)
                            maxy = yy;
                    }
            fprintf(stderr, "PAINT2 second compose: x %u..%u y %u..%u\n", minx, maxx, miny, maxy);
            const uint32_t *pp = (const uint32_t *)(const void *)frame_shown;
            fprintf(stderr,
                    "PX (100,40)=%08x (100,80)=%08x (100,120)=%08x (100,148)=%08x "
                    "(60,20)=%08x (5,5)=%08x\n",
                    pp[40 * 342 + 100], pp[80 * 342 + 100], pp[120 * 342 + 100],
                    pp[148 * 342 + 100], pp[20 * 342 + 60], pp[5 * 342 + 5]);
        }
        CHECK(picture_matches(&w, 1));
        joined_destroy();
    }
    // Two overlapping windows: the front one covers the back one where it is.
    {
        joined_create();
        joined_greet();
        struct script_window wins[2];
        memset(wins, 0, sizeof wins);
        script_window_make(&wins[0], 0, 0xFF004080u, 0xFF004080u, 10, 10, 80, 70, 1.0f);
        script_window_make(&wins[1], 1, 0xFF804000u, 0xFF804000u, 45, 35, 80, 70, 0.6f);
        frame_compose(2000);
        CHECK(picture_matches(wins, 2));
        joined_destroy();
    }
    // Restart at every message count of the script.
    for (size_t stop = 1; stop <= 18; stop++)
        round_restart(stop);
    round_faults();
    bench();

    printf("skylight_joined: %lu checks, %lu failed\n", checks, failed);
    return failed != 0;
}
