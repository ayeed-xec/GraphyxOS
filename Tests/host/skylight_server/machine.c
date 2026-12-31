// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

#include "machine.h"

#include <math.h>

#include "ws_scene.h"

struct machine M;

// Not a secret one, but every input bit changes the output.
void seal_bytes(void *context, const uint8_t *bytes, size_t length, uint8_t out[WS_WIRE_TOKEN_SIZE])
{
    CHECK(context == &M);
    uint64_t state = UINT64_C(0x9e3779b97f4a7c15) + length;
    for (size_t i = 0; i < length; i++) {
        state = (state ^ bytes[i]) * UINT64_C(0x100000001b3);
        state ^= state >> 29;
    }
    for (size_t i = 0; i < WS_WIRE_TOKEN_SIZE; i++) {
        state = state * UINT64_C(6364136223846793005) + 1442695040888963407u;
        out[i] = (uint8_t)(state >> 56);
    }
}

// ---- what the accepted changes did ----

static uint32_t contents_of(ws_window_id window)
{
    for (size_t i = 0; i < M.contents_count; i++) {
        if (M.contents[i].window == window)
            return M.contents[i].surface;
    }
    return 0;
}

static void contents_set(ws_client_id client, ws_window_id window, uint32_t surface)
{
    size_t i = 0;
    while (i < M.contents_count && M.contents[i].window != window)
        i++;
    if (surface == 0) {
        if (i < M.contents_count)
            M.contents[i] = M.contents[--M.contents_count];
        return;
    }
    if (i == M.contents_count) {
        if (M.contents_count == M.contents_capacity) {
            M.contents_capacity = M.contents_capacity == 0 ? 64 : M.contents_capacity * 2;
            M.contents = __real_realloc(M.contents, M.contents_capacity * sizeof *M.contents);
            if (M.contents == NULL)
                abort();
        }
        M.contents_count++;
    }
    M.contents[i] = (struct contents){window, client, surface};
}

static struct pending *pending_add(const struct peer *peer)
{
    CHECK(M.pending_count < sizeof M.pending / sizeof M.pending[0]);
    if (M.pending_count == sizeof M.pending / sizeof M.pending[0])
        abort();
    struct pending *pending = &M.pending[M.pending_count++];
    *pending = (struct pending){.client = peer->id, .serial = peer->serial};
    return pending;
}

static void pending_drop(size_t at)
{
    free(M.pending[at].ops);
    M.pending_count--;
    memmove(&M.pending[at], &M.pending[at + 1], (M.pending_count - at) * sizeof M.pending[0]);
}

static void pending_answered(struct peer *peer, const struct ws_message *answer)
{
    size_t at = 0;
    while (at < M.pending_count &&
           (M.pending[at].client != peer->id || M.pending[at].serial != answer->serial))
        at++;
    if (at == M.pending_count)
        return;
    const struct pending *pending = &M.pending[at];
    CHECK(answer->type == WS_MSG_REPLY);
    if (answer->u.reply.status == WS_OK && pending->is_cursor) {
        peer->cursor = pending->cursor;
    }
    else if (answer->u.reply.status == WS_OK) {
        peer->commits_done++;
        for (size_t i = 0; i < pending->count; i++) {
            const struct ws_op *op = &pending->ops[i];
            if (op->kind == WS_OP_SET_SURFACE)
                contents_set(peer->id, op->window, op->u.contents.surface);
            else if (op->kind == WS_OP_DESTROY)
                contents_set(peer->id, op->window, 0);
        }
    }
    pending_drop(at);
}

// Every request has one answer, in their order; the entries of a list come right after its REPLY.
static void answer_note(struct peer *peer, const struct ws_message *message)
{
    if (message->type == WS_MSG_PRESENTED)
        peer->commits_presented++;
    if (message->serial == 0) {
        CHECK(message->type == WS_MSG_EVENT || message->type == WS_MSG_VISIBILITY ||
              message->type == WS_MSG_SURFACE_RELEASED || message->type == WS_MSG_PRESENTED ||
              message->type == WS_MSG_DISPLAYS_CHANGED);
        return;
    }
    if (message->serial == peer->last_answer) {
        CHECK(message->type == WS_MSG_WINDOW_INFO || message->type == WS_MSG_DISPLAY_INFO);
        return;
    }
    CHECK(message->serial > peer->last_answer);
    peer->last_answer = message->serial;
    peer->answers++;
    pending_answered(peer, message);
}

// ---- mail ----

static struct peer *peer_find(ws_client_id id)
{
    for (size_t i = 0; i < M.peer_count; i++) {
        if (M.peers[i].id == id)
            return &M.peers[i];
    }
    return NULL;
}

static enum ws_send_result machine_send(void *context, ws_client_id client, const void *bytes,
                                        size_t length)
{
    CHECK(context == &M);
    struct peer *peer = peer_find(client);
    CHECK(peer != NULL || M.unchecked);
    if (peer == NULL)
        return WS_SEND_OK;
    CHECK(!peer->told);
    CHECK(!peer->full);
    if (peer->dead) {
        peer->told = true;
        return WS_SEND_GONE;
    }
    if (peer->room == 0) {
        peer->full = true;
        return WS_SEND_FULL;
    }
    if (peer->room > 0)
        peer->room--;
    struct mail letter = {.client = client};
    if (peer->wire == NULL && M.mail_count == M.mail_capacity) {
        M.mail_capacity = M.mail_capacity == 0 ? 256 : M.mail_capacity * 2;
        M.mail = __real_realloc(M.mail, M.mail_capacity * sizeof *M.mail);
        if (M.mail == NULL)
            abort();
    }
    struct mail *mail = &letter;
    enum ws_status status = ws_wire_decode(bytes, length, &mail->message);
    if (status == WS_ERR_VERSION && length == 24) { // the REPLY to a HELLO of another version
        uint8_t copy[24];
        memcpy(copy, bytes, length);
        copy[4] = WS_WIRE_VERSION;
        copy[5] = 0;
        status = ws_wire_decode(copy, length, &mail->message);
        CHECK(mail->message.type == WS_MSG_REPLY && mail->message.u.reply.status == WS_ERR_VERSION);
    }
    CHECK(status == WS_OK);
    CHECK(mail->message.type >= WS_MSG_WELCOME);
    answer_note(peer, &mail->message);
    // One that was stopped may be told late of what others have followed since.
    const struct ws_event *event = &mail->message.u.event;
    if (mail->message.type == WS_MSG_EVENT && event->number > M.active_number &&
        (event->type == WS_EVENT_APP_ACTIVATED || event->type == WS_EVENT_APP_DEACTIVATED)) {
        if (event->type == WS_EVENT_APP_ACTIVATED)
            M.active = client;
        else if (M.active == client)
            M.active = 0;
        M.active_number = event->number;
    }
    if (peer->wire != NULL)
        peer->wire(peer->wire_context, bytes, length);
    else
        M.mail[M.mail_count++] = letter;
    return WS_SEND_OK;
}

bool mail_take(const struct peer *peer, uint16_t type, struct ws_message *out)
{
    for (size_t i = 0; i < M.mail_count; i++) {
        struct mail *mail = &M.mail[i];
        if (mail->taken || mail->client != peer->id || (type != 0 && mail->message.type != type))
            continue;
        mail->taken = true;
        if (out != NULL)
            *out = mail->message;
        return true;
    }
    return false;
}

size_t mail_count(const struct peer *peer, uint16_t type)
{
    size_t count = 0;
    for (size_t i = 0; i < M.mail_count; i++) {
        const struct mail *mail = &M.mail[i];
        if (!mail->taken && mail->client == peer->id && (type == 0 || mail->message.type == type))
            count++;
    }
    return count;
}

void mail_drop(void)
{
    M.mail_count = 0;
}

// ---- surfaces ----

// Where it was put last, for the benchmark; what another one took the place of is searched.
static uint32_t *held_place(ws_client_id client, uint32_t surface)
{
    static uint32_t places[1 << 16];
    return &places[(client * 12289 + surface) % (1 << 16)];
}

static struct held_surface *held_find(ws_client_id client, uint32_t surface)
{
    size_t place = *held_place(client, surface);
    if (place < M.surface_count && M.surfaces[place].client == client &&
        M.surfaces[place].info.surface == surface)
        return &M.surfaces[place];
    for (size_t i = 0; i < M.surface_count; i++) {
        if (M.surfaces[i].client == client && M.surfaces[i].info.surface == surface)
            return &M.surfaces[i];
    }
    return NULL;
}

static bool machine_map(void *context, ws_client_id client, const struct ws_surface_info *info,
                        struct ws_image *out)
{
    CHECK(context == &M);
    // The server has refused everything ws_wire.h does not allow.
    CHECK(info->surface != 0);
    CHECK(info->width >= 1 && info->width <= WS_SURFACE_SIDE_MAX);
    CHECK(info->height >= 1 && info->height <= WS_SURFACE_SIDE_MAX);
    CHECK(info->row_bytes % 4 == 0 && info->row_bytes / 4 >= info->width);
    CHECK(info->row_bytes <= WS_ROW_BYTES_MAX);
    CHECK(held_find(client, info->surface) == NULL);
    if (M.map_refuse || M.surface_count == SURFACES_MAX)
        return false;
    size_t size = (size_t)info->row_bytes * info->height;
    if (size > M.map_limit)
        return false;
    struct held_surface *held = &M.surfaces[M.surface_count];
    held->shared = M.offered != NULL;
    held->memory = M.offered;
    if (!held->shared) {
        held->memory = __real_malloc(size + 4); // exactly what it holds, with the offset
        if (held->memory == NULL)
            return false;
        memset(held->memory, 0x5a, size + 4);
    }
    held->client = client;
    held->info = *info;
    *held_place(client, info->surface) = (uint32_t)M.surface_count;
    M.surface_count++;
    out->pixels = M.map_null ? NULL : held->memory + M.map_offset;
    out->width = info->width;
    out->height = info->height;
    out->row_bytes = info->row_bytes;
    return true;
}

static void machine_unmap(void *context, ws_client_id client, uint32_t surface)
{
    CHECK(context == &M);
    struct held_surface *held = held_find(client, surface);
    CHECK(held != NULL);
    if (held == NULL)
        return;
    if (!held->shared)
        free(held->memory);
    *held = M.surfaces[--M.surface_count];
    *held_place(held->client, held->info.surface) = (uint32_t)(held - M.surfaces);
}

const struct ws_surface_info *surface_info(const struct peer *peer, uint32_t surface)
{
    const struct held_surface *held = held_find(peer->id, surface);
    return held == NULL ? NULL : &held->info;
}

bool surface_held(const struct peer *peer, uint32_t surface)
{
    return held_find(peer->id, surface) != NULL;
}

void surface_fill(struct peer *peer, uint32_t surface, uint32_t pixel)
{
    struct held_surface *held = held_find(peer->id, surface);
    CHECK(held != NULL);
    if (held == NULL)
        return;
    // The end of a longer row gets another colour: nobody may ever see it.
    uint32_t *pixels = (uint32_t *)(void *)held->memory;
    size_t across = held->info.row_bytes / 4;
    for (size_t y = 0; y < held->info.height; y++) {
        for (size_t x = 0; x < across; x++)
            pixels[y * across + x] = x < held->info.width ? pixel : 0xFFFF00FFu;
    }
}

// ---- displays ----

static struct machine_display *display_find(uint32_t id)
{
    for (size_t i = 0; i < M.display_count; i++) {
        if (M.displays[i].display.id == id)
            return &M.displays[i];
    }
    return NULL;
}

static size_t display_pixels(const struct machine_display *d)
{
    return (size_t)d->display.bounds.width * d->display.scale *
           ((size_t)d->display.bounds.height * d->display.scale);
}

static bool machine_begin(void *context, uint32_t id, struct ws_image *out, uint32_t *age)
{
    CHECK(context == &M);
    struct machine_display *d = display_find(id);
    CHECK(d != NULL);
    if (d == NULL)
        return false;
    CHECK(d->drawing == 0);
    if (M.buffers_busy > 0) {
        M.buffers_busy--;
        return false;
    }
    // Not always the oldest one, so that ages differ; never the one on the glass.
    uint32_t skip = d->begun % 5 == 3 && !M.buffers_in_turn ? 1 : 0;
    uint32_t at = d->last == 0 ? 0 : (d->last + skip) % BUFFERS;
    struct buffer *buffer = &d->buffers[at];
    d->begun++;
    if (M.forget_buffers)
        buffer->frame = 0;
    *age = buffer->frame == 0 ? 0 : (uint32_t)(d->frame_count - buffer->frame + 1);
    if (buffer->frame == 0)
        memset(buffer->pixels, 0xee, display_pixels(d) * 4);
    d->drawing = at + 1;
    out->pixels = buffer->pixels;
    out->width = (uint32_t)d->display.bounds.width * d->display.scale;
    out->height = (uint32_t)d->display.bounds.height * d->display.scale;
    out->row_bytes = (size_t)out->width * 4;
    return true;
}

static void machine_end(void *context, uint32_t id, uint64_t vsync_ns,
                        const struct ws_region *drawn)
{
    CHECK(context == &M);
    struct machine_display *d = display_find(id);
    CHECK(d != NULL && d->drawing != 0);
    if (d == NULL || d->drawing == 0)
        return;
    struct buffer *buffer = &d->buffers[d->drawing - 1];
    if (vsync_ns == 0) {
        CHECK(drawn->count == 0);
        buffer->frame = 0;
        d->failed++;
        d->drawing = 0;
        return;
    }
    CHECK(vsync_ns > d->last_vsync);
    d->last_area = 0;
    for (size_t i = 0; i < drawn->count; i++) {
        struct ws_rect rect = drawn->rects[i];
        struct ws_rect inside = ws_rect_intersect(rect, d->display.bounds);
        CHECK(!ws_rect_empty(rect) && inside.width == rect.width && inside.height == rect.height);
        d->last_area += (uint64_t)rect.width * (uint64_t)rect.height;
    }
    d->last_vsync = vsync_ns;
    d->frame_count++;
    buffer->frame = d->frame_count;
    d->last = d->drawing;
    d->drawing = 0;
}

static void display_free(struct machine_display *d)
{
    for (size_t b = 0; b < BUFFERS; b++)
        free(d->buffers[b].pixels);
}

static bool same_display(const struct ws_display *a, const struct ws_display *b)
{
    return a->id == b->id && a->scale == b->scale && a->refresh_mhz == b->refresh_mhz &&
           memcmp(&a->bounds, &b->bounds, sizeof a->bounds) == 0;
}

void machine_displays(const struct ws_display *displays, size_t count, enum ws_status expected)
{
    CHECK(machine_displays_try(displays, count) == expected);
}

enum ws_status machine_displays_try(const struct ws_display *displays, size_t count)
{
    enum ws_status status = ws_server_set_displays(M.server, displays, count, M.now);
    if (status != WS_OK)
        return status;
    // A display that stays as it was keeps its buffers.
    struct machine_display old[WS_DISPLAYS_MAX];
    size_t old_count = M.display_count;
    memcpy(old, M.displays, sizeof old);
    struct {
        uint32_t id;
        uint64_t last_vsync;
    } before[WS_DISPLAYS_MAX];
    for (size_t k = 0; k < old_count; k++) {
        before[k].id = old[k].display.id;
        before[k].last_vsync = old[k].last_vsync;
    }
    memset(M.displays, 0, sizeof M.displays);
    for (size_t i = 0; i < count; i++) {
        struct machine_display *d = &M.displays[i];
        size_t k = 0;
        while (k < old_count && !same_display(&old[k].display, &displays[i]))
            k++;
        if (k < old_count) {
            *d = old[k];
            old[k] = old[--old_count];
            continue;
        }
        d->display = displays[i];
        d->period = UINT64_C(1000000000000) / d->display.refresh_mhz;
        d->next = M.now + d->period;
        for (size_t o = 0; o < M.display_count; o++) {
            // Its number stays, and so do the names of its frames.
            if (before[o].id == d->display.id)
                d->last_vsync = d->last_shown = before[o].last_vsync;
        }
        for (size_t b = 0; b < BUFFERS; b++) {
            d->buffers[b].pixels = __real_malloc(display_pixels(d) * 4);
            if (d->buffers[b].pixels == NULL)
                abort();
        }
    }
    M.display_count = count;
    for (size_t k = 0; k < old_count; k++)
        display_free(&old[k]);
    return WS_OK;
}

uint32_t pixel_at(uint32_t display, int32_t x, int32_t y)
{
    const struct machine_display *d = display_find(display);
    CHECK(d != NULL && d->last != 0);
    if (d == NULL || d->last == 0)
        return 0;
    size_t across = (size_t)d->display.bounds.width * d->display.scale;
    size_t column = (size_t)(x - d->display.bounds.x) * d->display.scale;
    size_t row = (size_t)(y - d->display.bounds.y) * d->display.scale;
    return d->buffers[d->last - 1].pixels[row * across + column];
}

// ---- the reference picture ----

static struct ws_image image_of(ws_client_id client, uint32_t surface)
{
    const struct held_surface *held = held_find(client, surface);
    CHECK(held != NULL);
    if (held == NULL)
        return (struct ws_image){0};
    return (struct ws_image){held->memory, held->info.width, held->info.height,
                             held->info.row_bytes};
}

static size_t cursor_layer(struct ws_layer *out)
{
    const struct peer *peer = M.active == 0 ? NULL : peer_find(M.active);
    if (peer == NULL || peer->cursor.shape != WS_CURSOR_SURFACE)
        return 0;
    struct ws_image image = image_of(peer->id, peer->cursor.surface);
    uint32_t scale = peer->cursor.scale;
    int32_t x = M.pointer_x - peer->cursor.hot_x;
    int32_t y = M.pointer_y - peer->cursor.hot_y;
    *out =
        (struct ws_layer){{x, y, (int32_t)(image.width / scale), (int32_t)(image.height / scale)},
                          image,
                          1.0f,
                          false};
    return 1;
}

static bool arrow_shown(void)
{
    const struct peer *peer = M.active == 0 ? NULL : peer_find(M.active);
    return peer == NULL || peer->cursor.shape == WS_CURSOR_ARROW;
}

void peer_reads(struct peer *peer, long room)
{
    peer->room = room;
    if (peer->id == 0 || peer->told)
        return;
    peer->full = false;
    ws_server_writable(M.server, peer->id);
}

static void display_check(const struct machine_display *d, const struct ws_layer *layers,
                          size_t count)
{
    size_t across = (size_t)d->display.bounds.width * d->display.scale;
    size_t down = (size_t)d->display.bounds.height * d->display.scale;
    uint32_t *expected = __real_malloc(across * down * 4);
    struct ws_region whole = {0};
    if (expected == NULL || ws_region_add(&whole, d->display.bounds) != WS_OK)
        abort();
    struct ws_image target = {expected, (uint32_t)across, (uint32_t)down, across * 4};
    CHECK(ws_composite(&target, d->display.bounds, d->display.scale, layers, count, &whole,
                       BACKGROUND, NULL, NULL) == WS_OK);
    CHECK(d->last != 0);
    const uint32_t *shown = d->last == 0 ? expected : d->buffers[d->last - 1].pixels;
    size_t different = 0;
    for (size_t i = 0; i < across * down; i++) {
        int32_t x = d->display.bounds.x + (int32_t)(i % across / d->display.scale);
        int32_t y = d->display.bounds.y + (int32_t)(i / across / d->display.scale);
        int32_t arrow_x = x - M.pointer_x;
        int32_t arrow_y = y - M.pointer_y;
        // Where the arrow may be, 12 by 19 points, it may be the arrow's black or white.
        if (arrow_shown() && arrow_x >= 0 && arrow_x < 12 && arrow_y >= 0 && arrow_y < 19 &&
            (shown[i] == 0xFF000000u || shown[i] == 0xFFFFFFFFu))
            continue;
        if (shown[i] != expected[i])
            different++;
    }
    CHECK(different == 0);
    ws_region_free(&whole);
    free(expected);
}

// Some point of the window is on a display and under no opaque window.
static bool window_seen(const struct ws_window_info *infos, size_t at)
{
    for (size_t d = 0; d < M.display_count; d++) {
        struct ws_rect part = ws_rect_intersect(infos[at].bounds, M.displays[d].display.bounds);
        for (int32_t y = part.y; y < part.y + part.height; y++) {
            for (int32_t x = part.x; x < part.x + part.width; x++) {
                size_t k = 0;
                while (k < at && !(infos[k].alpha >= 1 && (infos[k].flags & WS_WINDOW_OPAQUE) &&
                                   contents_of(infos[k].window) != 0 &&
                                   !ws_rect_empty(ws_rect_intersect(infos[k].bounds,
                                                                    (struct ws_rect){x, y, 1, 1}))))
                    k++;
                if (k == at)
                    return true;
            }
        }
    }
    return false;
}

// What ws_layer_cost says, for bounds that are drawn from an image of `across` by `down`.
static double cost_of(const struct ws_display *display, struct ws_rect bounds, double across,
                      double down)
{
    struct ws_rect part = ws_rect_intersect(bounds, display->bounds);
    if (ws_rect_empty(part))
        return 0;
    double scale = display->scale;
    double width = part.width * scale;
    double height = part.height * scale;
    double each = across == bounds.width * scale ? 1 : 2;
    double rows = fmin(height, ceil(part.height * down / bounds.height));
    double lines = fmin(width, 1 + floor(ceil(part.width * across / bounds.width) / 16));
    return height * (32 + each * width) + rows * (224 + 16 * lines);
}

// What the see-through parts of a window take, its contents and its shadow.
struct glass {
    double contents;
    double shadow;
};

static struct glass window_glass(const struct ws_display *display,
                                 const struct ws_window_info *infos, size_t at,
                                 const struct ws_shadow *shadow, bool exact)
{
    const struct ws_window_info *info = &infos[at];
    struct glass glass = {0, 0};
    // What rounds to an alpha of 0 of 255 is not drawn.
    if (contents_of(info->window) == 0 || ws_rect_empty(info->bounds) || info->alpha * 255 < 0.5)
        return glass;
    if ((info->alpha < 1 || !(info->flags & WS_WINDOW_OPAQUE)) &&
        (!exact || window_seen(infos, at)))
        glass.contents =
            cost_of(display, info->bounds, image_of(info->client, contents_of(info->window)).width,
                    image_of(info->client, contents_of(info->window)).height);
    if ((info->flags & WS_WINDOW_SHADOW) != 0) {
        struct ws_layer layers[WS_SHADOW_LAYERS];
        size_t count = ws_shadow_layers(shadow, info->bounds, info->alpha, layers);
        for (size_t i = 0; i < count; i++)
            glass.shadow +=
                cost_of(display, layers[i].bounds, layers[i].image.width, layers[i].image.height);
    }
    return glass;
}

struct left_out {
    bool contents;
    bool shadow;
};

// What ws_server_compose says of WS_SERVER_GLASS_MAX, for the window `at` of the list.
static struct left_out left_out(const struct ws_display *display,
                                const struct ws_window_info *infos, size_t at,
                                const struct ws_shadow *shadow)
{
    const double most =
        WS_SERVER_GLASS_MAX * cost_of(display, display->bounds,
                                      (double)display->bounds.width * display->scale,
                                      (double)display->bounds.height * display->scale);
    struct left_out out = {false, false};
    double sum = 0;
    for (size_t k = 0; k <= at; k++) {
        if (infos[k].pid != infos[at].pid)
            continue;
        struct glass glass = window_glass(display, infos, k, shadow, false);
        sum += glass.contents + glass.shadow;
    }
    if (sum <= most)
        return out;
    // Slow, and only for those that come near it.
    sum = 0;
    for (size_t k = 0; k <= at; k++) {
        if (infos[k].pid != infos[at].pid)
            continue;
        struct glass glass = window_glass(display, infos, k, shadow, true);
        out.contents = glass.contents > 0 && sum + glass.contents > most;
        sum += out.contents ? 0 : glass.contents;
        out.shadow = out.contents || (glass.shadow > 0 && sum + glass.shadow > most);
        sum += out.shadow ? 0 : glass.shadow;
    }
    return out;
}

void picture_check(void)
{
    alloc_countdown = -1;
    if (M.witness == NULL)
        M.witness = peer_ready(1);
    for (size_t i = 0; i < M.peer_count; i++) {
        peer_reads(&M.peers[i], -1);
        if ((M.peers[i].told || M.peers[i].dead) && M.peers[i].id != 0)
            peer_disconnect(&M.peers[i]);
    }
    for (int i = 0; i < 20 && ws_server_wake_time(M.server) != 0; i++)
        refresh();
    CHECK(ws_server_wake_time(M.server) == 0);
    // The last frame reaches the glass, and every display has a refresh more. Then nothing waits.
    for (int i = 0; i < 4; i++)
        refresh();
    for (size_t i = 0; i < M.display_count; i++)
        CHECK(!ws_server_wants_vsync(M.server, M.displays[i].display.id));

    struct ws_message answer = ask(M.witness, request(WS_MSG_LIST_WINDOWS));
    CHECK(answer.type == WS_MSG_REPLY && answer.u.reply.status == WS_OK);
    size_t count = answer.u.reply.value;
    struct ws_window_info *infos = __real_malloc((count + 1) * sizeof *infos);
    struct ws_layer *layers = __real_malloc((1 + count * (1 + WS_SHADOW_LAYERS)) * sizeof *layers);
    if (infos == NULL || layers == NULL)
        abort();
    for (size_t i = 0; i < count; i++) {
        struct ws_message info = {0};
        CHECK(mail_take(M.witness, WS_MSG_WINDOW_INFO, &info));
        infos[i] = info.u.info;
        CHECK(infos[i].on_screen == 1);
    }
    for (size_t i = 0; i < M.display_count; i++) {
        struct ws_shadow shadow;
        if (ws_shadow_init(&shadow, M.displays[i].display.scale) != WS_OK)
            abort();
        size_t n = cursor_layer(layers);
        for (size_t k = 0; k < count; k++) {
            uint32_t surface = contents_of(infos[k].window);
            if (surface == 0 || ws_rect_empty(infos[k].bounds))
                continue;
            struct left_out out = left_out(&M.displays[i].display, infos, k, &shadow);
            if (!out.contents)
                layers[n++] =
                    (struct ws_layer){infos[k].bounds, image_of(infos[k].client, surface),
                                      infos[k].alpha, (infos[k].flags & WS_WINDOW_OPAQUE) != 0};
            if ((infos[k].flags & WS_WINDOW_SHADOW) != 0 && !out.shadow)
                n += ws_shadow_layers(&shadow, infos[k].bounds, infos[k].alpha, &layers[n]);
        }
        display_check(&M.displays[i], layers, n);
        ws_shadow_free(&shadow);
    }
    free(infos);
    free(layers);
}

static void display_refresh(struct machine_display *d)
{
    uint64_t shown = 0;
    if (d->last_vsync <= d->next && d->last_vsync != d->last_shown) {
        shown = d->last_vsync;
        d->last_shown = shown;
    }
    if (shown != 0 || ws_server_wants_vsync(M.server, d->display.id))
        ws_server_vsync(M.server, d->display.id, d->next, shown);
    d->next += d->period;
}

void refresh(void)
{
    uint64_t end = M.now - (M.now - NOW_START) % REFRESH_NS + REFRESH_NS;
    for (;;) {
        // The refresh or the frame that comes first; a refresh before a frame of the same time.
        uint64_t wake = ws_server_wake_time(M.server);
        struct machine_display *first = NULL;
        for (size_t i = 0; i < M.display_count; i++) {
            if (first == NULL || M.displays[i].next < first->next)
                first = &M.displays[i];
        }
        if (first != NULL && first->next <= end && (wake == 0 || first->next <= wake)) {
            if (first->next > M.now)
                M.now = first->next;
            display_refresh(first);
            continue;
        }
        if (wake == 0 || wake > end)
            break;
        if (wake > M.now)
            M.now = wake;
        enum ws_status status = ws_server_compose(M.server, M.now);
        CHECK(status == WS_OK || (status == WS_ERR_NO_MEMORY && alloc_failed));
        // The server never asks to be called for nothing over and over. An input that came during
        // the frame can make another display due at once.
        uint64_t after = ws_server_wake_time(M.server);
        CHECK(after == 0 || after > wake || (M.during != NULL && after == wake));
    }
    if (end > M.now)
        M.now = end;
}

// ---- the server and its clients ----

static void machine_during(void *context)
{
    CHECK(context == &M);
    if (M.during != NULL)
        M.during();
}

void machine_config(struct ws_server_config *config, struct ws_server_host *host)
{
    memset(config, 0, sizeof *config);
    config->epoch = M.epoch;
    config->background = BACKGROUND;
    config->budget_ns = 4000000;
    config->seal = seal_bytes;
    *host = (struct ws_server_host){
        &M, machine_send, machine_map, machine_unmap, machine_begin, machine_end, machine_during};
}

void machine_start(uint32_t epoch)
{
    memset(&M, 0, sizeof M);
    M.epoch = epoch;
    M.now = NOW_START;
    M.map_limit = (size_t)64 << 20;
    M.surfaces = __real_malloc(SURFACES_MAX * sizeof *M.surfaces);
    if (M.surfaces == NULL)
        abort();
    struct ws_server_config config;
    struct ws_server_host host;
    machine_config(&config, &host);
    M.server = ws_server_create(&config, &host);
    CHECK(M.server != NULL);
    if (M.server == NULL)
        abort();
    static const struct ws_display display = {1, {0, 0, 64, 48}, 1, 60000};
    machine_displays(&display, 1, WS_OK);
}

void machine_stop(void)
{
    ws_server_destroy(M.server);
    CHECK(M.surface_count == 0);
    for (size_t i = 0; i < M.display_count; i++)
        display_free(&M.displays[i]);
    while (M.pending_count > 0)
        pending_drop(M.pending_count - 1);
    free(M.contents);
    free(M.mail);
    free(M.surfaces);
    memset(&M, 0, sizeof M);
}

void machine_restart(void)
{
    struct ws_display displays[WS_DISPLAYS_MAX];
    size_t count = M.display_count;
    uint32_t epoch = M.epoch + 1;
    uint64_t now = M.now;
    for (size_t i = 0; i < count; i++)
        displays[i] = M.displays[i].display;
    machine_stop();
    machine_start(epoch);
    M.now = now;
    machine_displays(displays, count, WS_OK);
    for (size_t i = 0; i < count; i++)
        M.displays[i].next = now + M.displays[i].period;
}

struct ws_program_id process(uint32_t pid)
{
    return (struct ws_program_id){.pid = pid, .version = pid + 70000, .user = 501};
}

struct peer *peer_connect(uint32_t pid)
{
    return peer_connect_as(process(pid));
}

struct peer *peer_connect_as(struct ws_program_id program)
{
    ws_client_id id = 0;
    enum ws_status status = ws_server_connect(M.server, program, &id);
    CHECK(status == WS_OK && id != 0 && peer_find(id) == NULL);
    if (status != WS_OK || M.peer_count == PEERS_MAX)
        abort();
    struct peer *peer = &M.peers[M.peer_count++];
    *peer = (struct peer){.id = id, .pid = program.pid, .room = -1};
    return peer;
}

struct ws_message request(uint16_t type)
{
    return (struct ws_message){.type = type};
}

struct peer *peer_ready(uint32_t pid)
{
    struct peer *peer = peer_connect(pid);
    struct ws_message hello = request(WS_MSG_HELLO);
    hello.u.hello.version_min = WS_WIRE_VERSION;
    hello.u.hello.version_max = WS_WIRE_VERSION;
    struct ws_message welcome = ask(peer, hello);
    CHECK(welcome.type == WS_MSG_WELCOME && welcome.u.welcome.client == peer->id);
    memcpy(peer->token, welcome.u.welcome.token, sizeof peer->token);
    return peer;
}

void peer_disconnect(struct peer *peer)
{
    peer->told = true; // the server never sends to one that is gone
    if (M.active == peer->id)
        M.active = 0;
    ws_server_disconnect(M.server, peer->id, M.now);
    for (size_t i = 0; i < M.surface_count; i++)
        CHECK(M.surfaces[i].client != peer->id);
    for (size_t i = M.contents_count; i > 0; i--) {
        if (M.contents[i - 1].client == peer->id)
            M.contents[i - 1] = M.contents[--M.contents_count];
    }
    for (size_t i = M.pending_count; i > 0; i--) {
        if (M.pending[i - 1].client == peer->id)
            pending_drop(i - 1);
    }
    peer->id = 0;
}

enum ws_status ask_raw(struct peer *peer, const struct ws_message *message)
{
    uint8_t *bytes = __real_malloc(256); // so that a read past its end is seen
    if (bytes == NULL)
        abort();
    size_t length = ws_wire_encode(message, bytes, 256);
    CHECK(length != 0);
    bytes = __real_realloc(bytes, length);
    enum ws_status status = ws_server_receive(M.server, peer->id, bytes, length, M.now);
    free(bytes);
    if (status == WS_OK)
        peer->requests++;
    return status;
}

static void pending_commit(const struct peer *peer, const struct ws_message *message)
{
    struct pending *pending = pending_add(peer);
    pending->ops = __real_malloc((message->u.commit.count + 1) * sizeof *pending->ops);
    if (pending->ops == NULL)
        abort();
    size_t offset = 0;
    while (ws_wire_next_op(message, &offset, &pending->ops[pending->count]))
        pending->count++;
}

enum ws_status peer_submit(struct peer *peer, const void *bytes, size_t length, void *memory)
{
    struct ws_message message;
    CHECK(ws_wire_decode(bytes, length, &message) == WS_OK);
    peer->serial = message.serial;
    if (message.type == WS_MSG_COMMIT) {
        pending_commit(peer, &message);
    }
    else if (message.type == WS_MSG_SET_CURSOR) {
        struct pending *pending = pending_add(peer);
        pending->is_cursor = true;
        pending->cursor = message.u.cursor;
    }
    M.offered = memory;
    enum ws_status status = ws_server_receive(M.server, peer->id, bytes, length, M.now);
    M.offered = NULL;
    peer->requests += status == WS_OK;
    return status;
}

struct ws_message answer_take(const struct peer *peer, uint32_t serial)
{
    for (size_t i = 0; i < M.mail_count; i++) {
        struct mail *mail = &M.mail[i];
        if (!mail->taken && mail->client == peer->id && mail->message.serial == serial) {
            mail->taken = true;
            return mail->message;
        }
    }
    return (struct ws_message){0};
}

struct ws_message ask(struct peer *peer, struct ws_message message)
{
    message.serial = ++peer->serial;
    CHECK(ask_raw(peer, &message) == WS_OK);
    return answer_take(peer, message.serial);
}

enum ws_status ask_status(struct peer *peer, struct ws_message message)
{
    struct ws_message answer = ask(peer, message);
    CHECK(answer.type == WS_MSG_REPLY);
    return (enum ws_status)answer.u.reply.status;
}

ws_window_id window_new(struct peer *peer, uint8_t ticket[WS_WIRE_TOKEN_SIZE])
{
    struct ws_message created = ask(peer, request(WS_MSG_CREATE_WINDOW));
    CHECK(created.type == WS_MSG_WINDOW_CREATED && created.u.ticket.window != 0);
    if (ticket != NULL)
        memcpy(ticket, created.u.ticket.ticket, WS_WIRE_TOKEN_SIZE);
    return created.u.ticket.window;
}

struct ws_message commit(struct peer *peer, const struct ws_op *ops, size_t count)
{
    uint8_t *bytes = __real_malloc(WS_WIRE_MAX_MESSAGE);
    if (bytes == NULL)
        abort();
    struct ws_commit_writer writer;
    uint32_t serial = ++peer->serial;
    ws_commit_begin(&writer, bytes, WS_WIRE_MAX_MESSAGE, serial);
    for (size_t i = 0; i < count; i++)
        CHECK(ws_commit_add(&writer, &ops[i]));
    size_t length = ws_commit_end(&writer);
    CHECK(length != 0);
    struct pending *pending = pending_add(peer);
    pending->ops = __real_malloc((count + 1) * sizeof *ops);
    if (pending->ops == NULL)
        abort();
    if (count > 0)
        memcpy(pending->ops, ops, count * sizeof *ops);
    pending->count = count;
    enum ws_status status = ws_server_receive(M.server, peer->id, bytes, length, M.now);
    free(bytes);
    if (status != WS_OK) {
        // As the host does when the server could not even answer, or knows that it is dead.
        CHECK(alloc_failed || peer->told);
        peer_disconnect(peer);
        return (struct ws_message){0};
    }
    peer->requests++;
    return answer_take(peer, serial);
}

void cursor_try(struct peer *peer, struct ws_cursor cursor)
{
    struct ws_message set = request(WS_MSG_SET_CURSOR);
    set.u.cursor = cursor;
    set.serial = ++peer->serial;
    struct pending *pending = pending_add(peer);
    pending->is_cursor = true;
    pending->cursor = cursor;
    if (ask_raw(peer, &set) != WS_OK) {
        CHECK(alloc_failed || peer->told);
        peer_disconnect(peer);
    }
}

enum ws_status cursor_set(struct peer *peer, struct ws_cursor cursor)
{
    cursor_try(peer, cursor);
    struct ws_message answer = answer_take(peer, peer->serial);
    CHECK(answer.type == WS_MSG_REPLY);
    return (enum ws_status)answer.u.reply.status;
}

enum ws_status commit_ok(struct peer *peer, const struct ws_op *ops, size_t count)
{
    struct ws_message answer = commit(peer, ops, count);
    CHECK(answer.type == WS_MSG_REPLY);
    return (enum ws_status)answer.u.reply.status;
}

struct ws_op op_bounds(ws_window_id window, int32_t x, int32_t y, int32_t width, int32_t height)
{
    struct ws_op op = {.kind = WS_OP_SET_BOUNDS, .window = window};
    op.u.bounds = (struct ws_rect){x, y, width, height};
    return op;
}

struct ws_op op_order(ws_window_id window, uint32_t place, ws_window_id relative)
{
    struct ws_op op = {.kind = WS_OP_ORDER, .window = window};
    op.u.order.place = place;
    op.u.order.relative = relative;
    return op;
}

struct ws_op op_level(ws_window_id window, int32_t level)
{
    struct ws_op op = {.kind = WS_OP_SET_LEVEL, .window = window};
    op.u.level = level;
    return op;
}

struct ws_op op_alpha(ws_window_id window, float alpha)
{
    struct ws_op op = {.kind = WS_OP_SET_ALPHA, .window = window};
    op.u.alpha = alpha;
    return op;
}

struct ws_op op_flags(ws_window_id window, uint32_t flags)
{
    struct ws_op op = {.kind = WS_OP_SET_FLAGS, .window = window};
    op.u.flags = flags;
    return op;
}

struct ws_op op_surface(ws_window_id window, uint32_t surface, uint32_t width, uint32_t height)
{
    struct ws_op op = {.kind = WS_OP_SET_SURFACE, .window = window};
    op.u.contents.surface = surface;
    op.u.contents.width = width;
    op.u.contents.height = height;
    op.u.contents.damage = (struct ws_rect){0, 0, (int32_t)width, (int32_t)height};
    return op;
}

struct ws_op op_destroy(ws_window_id window)
{
    return (struct ws_op){.kind = WS_OP_DESTROY, .window = window};
}

enum ws_status surface_new(struct peer *peer, uint32_t surface, uint32_t width, uint32_t height,
                           uint32_t row_bytes)
{
    struct ws_message add = request(WS_MSG_ADD_SURFACE);
    add.u.add_surface = (struct ws_surface_info){surface, width, height, row_bytes};
    return ask_status(peer, add);
}

ws_window_id window_shown(struct peer *peer, uint32_t surface, struct ws_rect bounds,
                          uint32_t pixel)
{
    ws_window_id window = window_new(peer, NULL);
    uint32_t width = (uint32_t)bounds.width;
    uint32_t height = (uint32_t)bounds.height;
    CHECK(surface_new(peer, surface, width, height, width * 4) == WS_OK);
    surface_fill(peer, surface, pixel);
    const struct ws_op ops[] = {
        op_bounds(window, bounds.x, bounds.y, bounds.width, bounds.height),
        op_surface(window, surface, width, height),
        op_order(window, WS_PLACE_ABOVE, 0),
    };
    CHECK(commit_ok(peer, ops, 3) == WS_OK);
    return window;
}

void pointer_note(double x, double y)
{
    // Anything this far out is on no display of a test.
    M.pointer_x = (int32_t)floor(fmax(-1e6, fmin(1e6, x)));
    M.pointer_y = (int32_t)floor(fmax(-1e6, fmin(1e6, y)));
}

void pointer(double x, double y)
{
    struct ws_input input = {.type = WS_INPUT_POINTER, .time_ns = M.now, .x = x, .y = y};
    CHECK(ws_server_input(M.server, &input) == WS_OK);
    pointer_note(x, y);
}

void button(uint16_t number, bool down)
{
    struct ws_input input = {.type = WS_INPUT_BUTTON, .time_ns = M.now, .button = number};
    input.down = down;
    CHECK(ws_server_input(M.server, &input) == WS_OK);
}
