// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

#include "wires.h"

struct joint {
    struct peer *peer;
    struct wire out;
    struct wire in;
    size_t forgotten;
};

struct trouble trouble;
size_t carried;
size_t script_messages;
static bool over; // no trouble comes any more
static struct joint joints[PROGRAMS];

static struct joint *joint_of(const struct program *p)
{
    return &joints[p - P];
}

struct peer *program_peer(const struct program *p)
{
    return joint_of(p)->peer;
}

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
    struct joint *j = context;
    wire_put(&j->out, bytes, length, memory);
    return true;
}

static void client_forget(void *context, void *memory)
{
    struct joint *j = context;
    (void)memory;
    j->forgotten++;
}

static void server_wire(void *context, const void *bytes, size_t length)
{
    struct joint *j = context;
    wire_put(&j->in, bytes, length, NULL);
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
    struct joint *j = joint_of(p);
    j->peer = peer_connect(p->pid);
    j->peer->wire = server_wire;
    j->peer->wire_context = j;
    CHECK(ws_client_connected(p->client) == WS_OK);
}

static void program_break(struct program *p)
{
    wire_cut(&joint_of(p)->out);
    wire_cut(&joint_of(p)->in);
    ws_client_lost(p->client);
    CHECK(ws_client_state(p->client) == WS_CLIENT_OFFLINE);
}

void server_ends(void)
{
    for (size_t i = 0; i < PROGRAMS; i++) {
        if (ws_client_state(P[i].client) != WS_CLIENT_OFFLINE)
            program_break(&P[i]);
    }
    machine_restart();
}

void program_returns(struct program *p)
{
    program_connect(p);
}

static void server_dies(void)
{
    server_ends();
    for (size_t i = 0; i < PROGRAMS; i++)
        program_connect(&P[i]);
}

static struct peer *stale; // the peer that the next HELLO of its program ends

static void trouble_come(void)
{
    struct program *p = &P[carried % PROGRAMS];
    bool now = carried == trouble.at || (trouble.fault == FAULT_TWICE && carried == trouble.also);
    if (!now || over)
        return;
    switch (trouble.fault) {
    case FAULT_SERVER_DIES:
    case FAULT_TWICE:
        server_dies();
        break;
    case FAULT_CONNECTION_BREAKS:
        program_break(p);
        peer_disconnect(program_peer(p));
        program_connect(p);
        break;
    case FAULT_CONNECTION_STALE:
        program_break(p);
        stale = program_peer(p);
        stale->wire = nobody;
        program_connect(p);
        break;
    default:
        break;
    }
}

// ---- carrying ----

void carry(void)
{
    carry_most(SIZE_MAX);
}

void carry_most(size_t messages)
{
    const size_t end = messages < SIZE_MAX - carried ? carried + messages : SIZE_MAX;
    bool moved = true;
    while (moved && carried < end) {
        moved = false;
        for (size_t i = 0; i < 2 * PROGRAMS; i++) {
            struct program *p = &P[i / 2];
            struct joint *j = &joints[i / 2];
            struct wire *wire = i % 2 == 0 ? &j->out : &j->in;
            if (wire->count == 0)
                continue;
            moved = true;
            carried++;
            trouble_come();
            if (wire->count == 0) // it was lost
                continue;
            struct wire_message message = wire_take(wire);
            if (i % 2 == 0) {
                CHECK(peer_submit(j->peer, message.bytes, message.length, message.memory) == WS_OK);
                if (stale != NULL && stale != j->peer && stale->pid == p->pid) {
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

void programs_start(void)
{
    machine_start(EPOCH);
    carried = 0;
    over = false;
    stale = NULL;
    memset(joints, 0, sizeof joints);
    for (size_t i = 0; i < PROGRAMS; i++) {
        struct ws_client_host host = {&joints[i], client_send, client_forget};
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
        struct joint *j = &joints[i];
        size_t kept = 0;
        for (size_t k = 0; k < PROGRAM_SURFACES; k++)
            kept += p->surfaces[k].number != 0;
        size_t before = j->forgotten;
        ws_client_destroy(p->client);
        CHECK(j->forgotten == before + kept);
        for (size_t k = 0; k < PROGRAM_SURFACES; k++)
            memory_free(p->surfaces[k].memory);
        wire_cut(&j->out);
        wire_cut(&j->in);
        free(j->out.messages);
        free(j->in.messages);
    }
    programs_forget();
}

// ---- what the script asks of the world ----

void *memory_new(uint32_t width, uint32_t height, uint32_t **pixels)
{
    *pixels = checked(calloc((size_t)width * height, sizeof **pixels));
    return *pixels;
}

void memory_free(void *memory)
{
    free(memory);
}

void trouble_over(void)
{
    script_messages = carried;
    over = true;
}

bool server_idle(void)
{
    return ws_server_wake_time(M.server) == 0;
}

uint64_t server_picture(void)
{
    const struct machine_display *d = &M.displays[0];
    size_t count = (size_t)d->display.bounds.width * (size_t)d->display.bounds.height;
    return d->last == 0 ? 0 : picture_sum(d->buffers[d->last - 1].pixels, count);
}

// As ws_server.h says of any moment, and as the programs believe.
void server_check(const struct ws_cursor cursors[PROGRAMS])
{
    picture_check();
    carry();
    CHECK(M.active == joints[0].peer->id);
    for (size_t i = 0; i < PROGRAMS; i++) {
        CHECK(memcmp(&joints[i].peer->cursor, &cursors[i], sizeof cursors[i]) == 0);
        for (size_t k = 0; k < PROGRAM_WINDOWS; k++) {
            const struct ws_window_info *belief = ws_client_window(P[i].client, P[i].windows[k]);
            CHECK(belief == NULL || belief->client == joints[i].peer->id);
        }
    }
}
