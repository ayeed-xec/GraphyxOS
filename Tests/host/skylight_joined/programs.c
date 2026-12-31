// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

#include "programs.h"

struct program P[PROGRAMS];
struct trouble trouble;
size_t carried;

static void *checked(void *memory)
{
    if (memory == NULL)
        abort();
    return memory;
}

// ---- wires ----

static void wire_put(struct wire *wire, const void *bytes, size_t length, void *memory)
{
    if (wire->first + wire->count == wire->capacity) {
        wire->capacity = wire->capacity == 0 ? 64 : wire->capacity * 2;
        wire->messages = checked(realloc(wire->messages, wire->capacity * sizeof *wire->messages));
    }
    struct wire_message *message = &wire->messages[wire->first + wire->count++];
    message->bytes = checked(malloc(length));
    memcpy(message->bytes, bytes, length);
    message->length = length;
    message->memory = memory;
}

static struct wire_message wire_take(struct wire *wire)
{
    struct wire_message message = wire->messages[wire->first++];
    if (--wire->count == 0)
        wire->first = 0;
    return message;
}

static void wire_cut(struct wire *wire)
{
    while (wire->count > 0)
        free(wire_take(wire).bytes);
}

static bool client_send(void *context, const void *bytes, size_t length, void *memory)
{
    struct program *p = context;
    wire_put(&p->out, bytes, length, memory);
    return true;
}

static void client_forget(void *context, void *memory)
{
    struct program *p = context;
    (void)memory;
    p->forgotten++;
}

static void server_wire(void *context, const void *bytes, size_t length)
{
    struct program *p = context;
    wire_put(&p->in, bytes, length, NULL);
}

static void nobody(void *context, const void *bytes, size_t length)
{
    (void)context;
    (void)bytes;
    (void)length;
}

// ---- connections ----

static void program_connect(struct program *p)
{
    p->peer = peer_connect(p->pid);
    p->peer->wire = server_wire;
    p->peer->wire_context = p;
    CHECK(ws_client_connected(p->client) == WS_OK);
}

static void program_break(struct program *p)
{
    wire_cut(&p->out);
    wire_cut(&p->in);
    ws_client_lost(p->client);
    CHECK(ws_client_state(p->client) == WS_CLIENT_OFFLINE);
}

static void server_dies(void)
{
    for (size_t i = 0; i < PROGRAMS; i++)
        program_break(&P[i]);
    machine_restart();
    for (size_t i = 0; i < PROGRAMS; i++)
        program_connect(&P[i]);
}

static struct peer *stale; // the peer that the next HELLO of its program ends

static void trouble_come(void)
{
    struct program *p = &P[carried % PROGRAMS];
    bool now = carried == trouble.at || (trouble.fault == FAULT_TWICE && carried == trouble.also);
    if (!now)
        return;
    switch (trouble.fault) {
    case FAULT_SERVER_DIES:
    case FAULT_TWICE:
        server_dies();
        break;
    case FAULT_CONNECTION_BREAKS:
        program_break(p);
        peer_disconnect(p->peer);
        program_connect(p);
        break;
    case FAULT_CONNECTION_STALE:
        program_break(p);
        stale = p->peer;
        stale->wire = nobody;
        program_connect(p);
        break;
    default:
        break;
    }
}

// ---- what a program reads ----

static void commit_end(struct program *p, uint32_t serial)
{
    for (size_t i = 0; i < p->commit_count; i++) {
        if (p->commits[i] != serial)
            continue;
        p->commits[i] = p->commits[--p->commit_count];
        return;
    }
    check_failed(__FILE__, __LINE__, "a PRESENTED for no commit, or a second one");
}

static void event_note(struct program *p, const struct ws_event *event)
{
    p->events++;
    switch (event->type) {
    case WS_EVENT_MOUSE_DOWN:
        CHECK((p->downs & 1u << event->button) == 0);
        p->downs |= 1u << event->button;
        break;
    case WS_EVENT_MOUSE_UP:
        CHECK((p->downs & 1u << event->button) != 0);
        p->downs &= ~(1u << event->button);
        p->clicks++;
        break;
    case WS_EVENT_MOUSE_ENTERED:
        CHECK(p->entered == 0);
        p->entered = event->window;
        break;
    case WS_EVENT_MOUSE_EXITED:
        CHECK(p->entered == event->window);
        p->entered = 0;
        break;
    case WS_EVENT_APP_ACTIVATED:
        CHECK(!p->active);
        p->active = true;
        break;
    case WS_EVENT_APP_DEACTIVATED:
        CHECK(p->active);
        p->active = false;
        break;
    default:
        break;
    }
}

static void program_read(struct program *p)
{
    struct ws_message message;
    while (ws_client_next_notice(p->client, &message)) {
        CHECK(message.type != WS_MSG_REPLY); // nothing is refused here
        if (message.type == WS_MSG_WINDOW_INFO)
            CHECK(message.u.info.client != 0); // and every window comes back
        else if (message.type == WS_MSG_PRESENTED)
            commit_end(p, message.u.presented.commit_serial);
        else if (message.type == WS_MSG_EVENT)
            event_note(p, &message.u.event);
        else if (message.type == WS_MSG_SURFACE_RELEASED)
            CHECK(ws_client_surface_free(p->client, message.u.released.surface));
    }
}

void carry(void)
{
    bool moved = true;
    while (moved) {
        moved = false;
        for (size_t i = 0; i < 2 * PROGRAMS; i++) {
            struct program *p = &P[i / 2];
            struct wire *wire = i % 2 == 0 ? &p->out : &p->in;
            if (wire->count == 0)
                continue;
            moved = true;
            carried++;
            trouble_come();
            if (wire->count == 0) // it was lost
                continue;
            struct wire_message message = wire_take(wire);
            if (i % 2 == 0) {
                CHECK(peer_submit(p->peer, message.bytes, message.length, message.memory) == WS_OK);
                if (stale != NULL && stale != p->peer && stale->pid == p->pid) {
                    peer_disconnect(stale); // the server did it already, for the HELLO said so
                    stale = NULL;
                }
            }
            else {
                enum ws_client_state before = ws_client_state(p->client);
                CHECK(ws_client_receive(p->client, message.bytes, message.length) == WS_OK);
                if (before != WS_CLIENT_READY && ws_client_state(p->client) == WS_CLIENT_READY)
                    p->restores++;
                program_read(p);
            }
            free(message.bytes);
        }
    }
    for (size_t i = 0; i < PROGRAMS; i++)
        program_read(&P[i]);
}

bool all_ready(void)
{
    for (size_t i = 0; i < PROGRAMS; i++) {
        if (ws_client_state(P[i].client) != WS_CLIENT_READY)
            return false;
    }
    return true;
}

bool all_ended(void)
{
    for (size_t i = 0; i < PROGRAMS; i++) {
        if (P[i].commit_count != 0)
            return false;
    }
    return true;
}

void programs_start(void)
{
    machine_start(EPOCH);
    carried = 0;
    stale = NULL;
    memset(P, 0, sizeof P);
    for (size_t i = 0; i < PROGRAMS; i++) {
        struct ws_client_host host = {&P[i], client_send, client_forget};
        P[i].pid = 100 + (uint32_t)i;
        P[i].client = checked(ws_client_create(&host));
        program_connect(&P[i]);
    }
}

void programs_stop(void)
{
    machine_stop();
    for (size_t i = 0; i < PROGRAMS; i++) {
        struct program *p = &P[i];
        size_t kept = 0;
        for (size_t k = 0; k < PROGRAM_SURFACES; k++)
            kept += p->surfaces[k].number != 0;
        size_t before = p->forgotten;
        ws_client_destroy(p->client);
        CHECK(p->forgotten == before + kept);
        for (size_t k = 0; k < PROGRAM_SURFACES; k++)
            free(p->surfaces[k].pixels);
        wire_cut(&p->out);
        wire_cut(&p->in);
        free(p->out.messages);
        free(p->in.messages);
        free(p->commits);
    }
}

// ---- what a program does ----

ws_window_id program_window(struct program *p)
{
    for (int tries = 0; tries < 10; tries++) {
        uint32_t serial = 0;
        struct ws_message answer = {0};
        UNTIL(ws_client_state(p->client) == WS_CLIENT_READY);
        CHECK(ws_client_request(p->client, WS_MSG_CREATE_WINDOW, 0, &serial) == WS_OK);
        UNTIL(ws_client_take_reply(p->client, serial, &answer) || answer.type != 0);
        CHECK(answer.type == WS_MSG_REPLY);
        if (answer.u.reply.status == WS_OK)
            return answer.u.reply.value;
        CHECK(answer.u.reply.status == WS_ERR_OFFLINE); // then again
    }
    check_failed(__FILE__, __LINE__, "no window");
    return 0;
}

struct program_surface *program_surface(struct program *p, uint32_t width, uint32_t height)
{
    struct program_surface *surface = p->surfaces;
    while (surface->number != 0)
        surface++;
    free(surface->pixels);
    *surface = (struct program_surface){.width = width, .height = height};
    surface->pixels = checked(calloc((size_t)width * height, 4));
    CHECK(ws_client_add_surface(p->client, surface->pixels, width, height, width * 4,
                                &surface->number) == WS_OK);
    return surface;
}

// The memory stays until the place is used again: the server may still map it.
void program_surface_end(struct program *p, struct program_surface *surface)
{
    CHECK(ws_client_remove_surface(p->client, surface->number) == WS_OK);
    carry();
    surface->number = 0;
}

void program_change(struct program *p, struct ws_op op)
{
    CHECK(ws_client_change(p->client, &op) == WS_OK);
}

void program_commit(struct program *p)
{
    uint32_t serial = 0;
    CHECK(ws_client_commit(p->client, &serial) == WS_OK);
    if (serial == 0)
        return;
    if (p->commit_count == p->commit_capacity) {
        p->commit_capacity = p->commit_capacity == 0 ? 64 : p->commit_capacity * 2;
        p->commits = checked(realloc(p->commits, p->commit_capacity * sizeof *p->commits));
    }
    p->commits[p->commit_count++] = serial;
}

static struct ws_rect square_of(const struct program_surface *surface, uint32_t frame)
{
    uint32_t across = surface->width - 3;
    uint32_t down = surface->height - 3;
    return (struct ws_rect){(int32_t)(frame * 5 % across), (int32_t)(frame * 3 % down), 3, 3};
}

void program_draw(struct program *p, ws_window_id window, struct program_surface *pair[2],
                  uint32_t pixel, uint32_t frame)
{
    struct program_surface *surface = pair[frame % 2];
    UNTIL(ws_client_surface_free(p->client, surface->number));
    struct ws_rect square = square_of(surface, frame);
    for (uint32_t y = 0; y < surface->height; y++) {
        for (uint32_t x = 0; x < surface->width; x++) {
            bool inside = ws_rect_contains(square, x, y);
            surface->pixels[y * surface->width + x] = inside ? 0xFFFFFF00u : pixel;
        }
    }
    struct ws_op op = op_surface(window, surface->number, surface->width, surface->height);
    if (frame > 0) {
        struct ws_rect last = square_of(surface, frame - 1);
        int32_t left = square.x < last.x ? square.x : last.x;
        int32_t top = square.y < last.y ? square.y : last.y;
        int32_t right = (square.x > last.x ? square.x : last.x) + 3;
        int32_t bottom = (square.y > last.y ? square.y : last.y) + 3;
        op.u.contents.damage = (struct ws_rect){left, top, right - left, bottom - top};
    }
    program_change(p, op);
    program_commit(p);
}
