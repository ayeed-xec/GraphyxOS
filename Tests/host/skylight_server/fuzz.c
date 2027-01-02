// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// Whole sessions from a string of bytes: several clients that speak the protocol, or nearly,
// come and go, stop reading and die, among input, refreshes, changes of the displays, frames that
// fail and allocations that fail. machine.c checks every callback; at the end, and now and then,
// every display must show what the windows say, and nobody may have lost an answer.

#include <math.h>

#include "machine.h"
#include "ws_scene.h"

#define WINDOWS 24u
#define SURFACES 8u
#define CLIENTS 5u
#define STEPS_MAX 600

struct reader {
    const uint8_t *bytes;
    size_t length;
};

static uint32_t next(struct reader *in, uint32_t below)
{
    if (in->length == 0)
        return 0;
    in->length--;
    return *in->bytes++ % below;
}

struct known_window {
    ws_window_id id;
    uint8_t ticket[WS_WIRE_TOKEN_SIZE];
};

static struct known_window windows[WINDOWS]; // of anyone, gone ones too
static struct peer *clients[CLIENTS];
static const uint32_t pids[CLIENTS] = {10, 10, 11, 12, 12};

static const struct ws_display layouts[4][3] = {
    {{1, {0, 0, 64, 48}, 1, 60000}},
    {{1, {0, 0, 64, 48}, 1, 60000}, {2, {64, 0, 32, 40}, 2, 120000}},
    {{2, {0, 0, 32, 40}, 2, 120000},
     {1, {-64, 5, 64, 48}, 1, 60000},
     {3, {0, 40, 20, 9}, 3, 30000}},
    {{1, {0, 0, 50, 50}, 1, 60000}},
};
static const size_t layout_sizes[4] = {1, 2, 3, 1};

static bool alive(const struct peer *peer)
{
    return peer != NULL && peer->id != 0;
}

// A client that breaks the protocol, or cannot be answered, is disconnected, as the host does.
static struct ws_message tell(struct peer *peer, struct ws_message message)
{
    message.serial = ++peer->serial;
    enum ws_status status = ask_raw(peer, &message);
    if (status != WS_OK) {
        CHECK(alloc_failed || peer->told);
        peer_disconnect(peer);
        return (struct ws_message){0};
    }
    return answer_take(peer, message.serial);
}

static ws_window_id some_window(struct reader *in)
{
    uint32_t at = next(in, WINDOWS + 2);
    return at < WINDOWS ? windows[at].id : at - WINDOWS;
}

static void client_come(struct reader *in, uint32_t at)
{
    ws_client_id id;
    if (alive(clients[at]) || M.peer_count >= PEERS_MAX - 2)
        return;
    if (ws_server_connect(M.server, process(pids[at]), &id) != WS_OK) {
        CHECK(alloc_failed);
        return;
    }
    struct peer *peer = &M.peers[M.peer_count++];
    *peer = (struct peer){.id = id, .pid = pids[at], .room = -1};
    clients[at] = peer;
    struct ws_message hello = request(WS_MSG_HELLO);
    hello.u.hello.version_min = 1;
    hello.u.hello.version_max = next(in, 16) == 1 ? 1 : 9;
    struct peer *former = clients[next(in, CLIENTS)];
    if (alive(former) && former != peer && !former->told) {
        // Whether it stands is for the program numbers to say.
        hello.u.hello.former_epoch = M.epoch;
        hello.u.hello.former_client = former->id;
        memcpy(hello.u.hello.former_token, former->token, WS_WIRE_TOKEN_SIZE);
    }
    struct ws_message welcome = tell(peer, hello);
    if (welcome.type != WS_MSG_WELCOME) {
        peer_disconnect(peer);
        return;
    }
    memcpy(peer->token, welcome.u.welcome.token, WS_WIRE_TOKEN_SIZE);
    if (hello.u.hello.former_client != 0 && former->pid == peer->pid) {
        CHECK(former->replaced);
        peer_disconnect(former); // the server did it already
    }
}

static struct ws_op some_op(struct reader *in, const struct peer *peer)
{
    ws_window_id window = some_window(in);
    switch (next(in, 9)) {
    case 0:
        return op_level(window, (int32_t)next(in, 3) - 1);
    case 1:
        return op_order(window, next(in, 3), next(in, 2) == 0 ? 0 : some_window(in));
    case 2:
        return op_alpha(window, (float)next(in, 6) / 4.0f);
    case 3:
        return op_flags(window, next(in, 9)); // no 16: that one is unknown
    case 4:
        return op_destroy(window);
    case 5: {
        static const int32_t odd[4] = {WS_COORD_MAX, -WS_COORD_MAX, WS_SIZE_MAX, 0};
        return op_bounds(window, odd[next(in, 4)], odd[next(in, 4)], odd[next(in, 4)],
                         (int32_t)next(in, 60));
    }
    case 6:
        return op_bounds(window, (int32_t)next(in, 120) - 60, (int32_t)next(in, 60) - 10,
                         (int32_t)next(in, 70), (int32_t)next(in, 70));
    default: {
        uint32_t number = next(in, SURFACES + 1);
        const struct ws_surface_info *info = surface_info(peer, number);
        struct ws_op op = op_surface(window, number, info == NULL ? 0 : info->width,
                                     info == NULL ? 0 : info->height);
        return op;
    }
    }
}

static void commit_some(struct reader *in, struct peer *peer)
{
    struct ws_op ops[8];
    size_t count = next(in, 9);
    for (size_t i = 0; i < count; i++) {
        ops[i] = some_op(in, peer);
        if (ops[i].kind == WS_OP_ORDER && ops[i].u.order.place == WS_PLACE_OUT)
            ops[i].u.order.relative = 0; // the writer takes no other
    }
    struct ws_message answer = commit(peer, ops, count);
    if (answer.type == 0) // it was refused for good; machine.c has seen that this may be
        return;
    CHECK(answer.type == WS_MSG_REPLY);
    CHECK(answer.u.reply.status != WS_ERR_NO_MEMORY || alloc_failed);
}

static void client_step(struct reader *in, struct peer *peer)
{
    struct ws_message message;
    struct ws_message answer;
    uint32_t number;
    switch (next(in, 14)) {
    case 0:
        answer = tell(peer, request(WS_MSG_CREATE_WINDOW));
        if (answer.type == WS_MSG_WINDOW_CREATED) {
            struct known_window *slot = &windows[next(in, WINDOWS)];
            slot->id = answer.u.ticket.window;
            memcpy(slot->ticket, answer.u.ticket.ticket, WS_WIRE_TOKEN_SIZE);
        }
        break;
    case 1: {
        const struct known_window *window = &windows[next(in, WINDOWS)];
        message = request(WS_MSG_RESTORE_WINDOW);
        message.u.ticket.window = window->id == 0 ? 1 : window->id;
        memcpy(message.u.ticket.ticket, window->ticket, WS_WIRE_TOKEN_SIZE);
        tell(peer, message);
        break;
    }
    case 2:
        message = request(WS_MSG_QUERY_WINDOW);
        message.u.window.window = some_window(in);
        tell(peer, message);
        break;
    case 3:
        message = request(next(in, 2) == 0 ? WS_MSG_LIST_WINDOWS : WS_MSG_LIST_DISPLAYS);
        if (message.type == WS_MSG_LIST_WINDOWS)
            message.u.list.all = next(in, 2);
        tell(peer, message);
        break;
    case 4:
    case 5: {
        static const uint32_t sides[6] = {1, 7, 16, 24, 64, 0x40000001};
        message = request(WS_MSG_ADD_SURFACE);
        number = 1 + next(in, SURFACES);
        uint32_t width = sides[next(in, 6)];
        message.u.add_surface = (struct ws_surface_info){number, width, sides[next(in, 5)],
                                                         width * 4 + next(in, 4) * 4};
        bool had = surface_held(peer, number);
        answer = tell(peer, message);
        if (!had && alive(peer) && surface_held(peer, number))
            surface_fill(peer, number, 0xFF000000u | (next(in, 256) * 0x10305u));
        break;
    }
    case 6:
        message = request(WS_MSG_REMOVE_SURFACE);
        message.u.surface.surface = 1 + next(in, SURFACES);
        tell(peer, message);
        break;
    case 7:
        message = request(WS_MSG_SET_KEY_WINDOW);
        message.u.window.window = some_window(in);
        tell(peer, message);
        break;
    case 8:
        message = request(WS_MSG_ACTIVATE);
        message.u.activate.active = next(in, 2);
        tell(peer, message);
        break;
    case 9: {
        struct ws_cursor cursor = {.shape = next(in, 4)};
        if (cursor.shape >= WS_CURSOR_SURFACE) {
            cursor = (struct ws_cursor){WS_CURSOR_SURFACE, 1 + next(in, SURFACES), next(in, 5),
                                        (int32_t)next(in, 20) - 2, (int32_t)next(in, 20) - 2};
        }
        cursor_try(peer, cursor);
        break;
    }
    default:
        commit_some(in, peer);
        break;
    }
}

static void input_some(struct reader *in)
{
    struct ws_input input = {.type = (uint16_t)(1 + next(in, 5)), .time_ns = M.now};
    input.button = (uint16_t)next(in, 3);
    input.key_code = (uint16_t)next(in, 4);
    input.down = (uint8_t)next(in, 2);
    input.modifiers = next(in, 2) * WS_MOD_SHIFT;
    if (input.type == WS_INPUT_POINTER) {
        input.x = (double)next(in, 200) - 70.5;
        input.y = (double)next(in, 80) - 9.25;
    }
    input.delta_y = next(in, 3);
    enum ws_status status = ws_server_input(M.server, &input);
    CHECK(status == WS_OK || (status == WS_ERR_NO_MEMORY && alloc_failed));
    if (status == WS_OK && input.type == WS_INPUT_POINTER)
        pointer_note(input.x, input.y);
}

static struct reader *during_reader;

static void during_some(void)
{
    if (next(during_reader, 4) == 1)
        input_some(during_reader);
}

static void step(struct reader *in)
{
    uint32_t at = next(in, CLIENTS);
    switch (next(in, 16)) {
    case 0:
        refresh();
        break;
    case 1:
        input_some(in);
        break;
    case 2: {
        size_t layout = next(in, 5);
        enum ws_status status = layout == 4
                                    ? machine_displays_try(NULL, 0)
                                    : machine_displays_try(layouts[layout], layout_sizes[layout]);
        CHECK(status == WS_OK || (status == WS_ERR_NO_MEMORY && alloc_failed));
        break;
    }
    case 3:
        M.buffers_busy = next(in, 3);
        M.forget_buffers = next(in, 4) == 0;
        break;
    case 4:
        alloc_countdown = 1 + (long)next(in, 40);
        break;
    case 5:
        if (alive(clients[at]))
            peer_reads(clients[at], (long)next(in, 12) - 1);
        break;
    case 6:
        if (alive(clients[at]) && next(in, 4) == 0)
            clients[at]->dead = true;
        else if (alive(clients[at]))
            peer_disconnect(clients[at]);
        break;
    case 7:
        if (next(in, 4) == 0)
            picture_check();
        break;
    default:
        if (!alive(clients[at]))
            client_come(in, at);
        else
            client_step(in, clients[at]);
        break;
    }
    M.now += next(in, 8) * 1000000;
}

static void session(const uint8_t *bytes, size_t length)
{
    struct reader in = {bytes, length};
    memset(windows, 0, sizeof windows);
    memset(clients, 0, sizeof clients);
    machine_start(EPOCH);
    M.map_limit = 1u << 20;
    M.witness = peer_ready(1);
    during_reader = &in;
    M.during = during_some;
    for (int i = 0; i < STEPS_MAX && in.length > 0; i++)
        step(&in);
    alloc_countdown = -1;
    M.during = NULL;
    M.buffers_busy = 0;
    for (size_t i = 0; i < CLIENTS; i++) {
        if (alive(clients[i]) && clients[i]->told)
            peer_disconnect(clients[i]);
    }
    if (M.display_count == 0)
        machine_displays(layouts[0], 1, WS_OK);
    picture_check();
    // Every request has its one answer, and every commit that was done its PRESENTED.
    for (size_t i = 0; i < CLIENTS; i++) {
        if (!alive(clients[i]))
            continue;
        CHECK(clients[i]->answers == clients[i]->requests);
        CHECK(clients[i]->commits_done == clients[i]->commits_presented);
    }
    machine_stop();
    if (failures != 0) {
        fflush(NULL);
        abort();
    }
}

#ifdef STANDALONE
// Without libFuzzer: sessions from a generator, the same ones each time.
int main(int argc, char **argv)
{
    long count = argc > 1 ? strtol(argv[1], NULL, 10) : 300;
    uint64_t state = 88172645463325252u;
    static uint8_t bytes[4096];
    for (long n = 0; n < count; n++) {
        for (size_t i = 0; i < sizeof bytes; i++) {
            state ^= state << 13;
            state ^= state >> 7;
            state ^= state << 17;
            bytes[i] = (uint8_t)(state >> 32);
        }
        session(bytes, sizeof bytes);
    }
    printf("skylight_server fuzz: %ld sessions, %lu checks\n", count, checks);
    return 0;
}
#else
int LLVMFuzzerTestOneInput(const uint8_t *bytes, size_t length);
int LLVMFuzzerTestOneInput(const uint8_t *bytes, size_t length)
{
    session(bytes, length);
    return 0;
}
#endif
