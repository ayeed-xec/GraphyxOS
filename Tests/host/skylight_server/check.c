// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// Host suite for the window server. What is expected comes from ws_server.h, ws_wire.h and
// ADR-590 to ADR-593, never from the code under test.

#include <math.h>

#include "machine.h"
#include "ws_scene.h"

#define RED 0xFFFF0000u
#define GREEN 0xFF00FF00u
#define BLUE 0xFF0000FFu

static struct ws_display display(uint32_t id, int32_t x, int32_t y, int32_t width, int32_t height,
                                 uint32_t scale, uint32_t refresh_mhz)
{
    return (struct ws_display){id, {x, y, width, height}, scale, refresh_mhz};
}

static struct ws_message list_windows(struct peer *peer, bool all)
{
    struct ws_message list = request(WS_MSG_LIST_WINDOWS);
    list.u.list.all = all;
    return ask(peer, list);
}

static struct ws_message with_window(uint16_t type, ws_window_id window)
{
    struct ws_message message = request(type);
    message.u.window.window = window;
    return message;
}

static struct ws_message restore(ws_window_id window, const uint8_t ticket[WS_WIRE_TOKEN_SIZE])
{
    struct ws_message message = request(WS_MSG_RESTORE_WINDOW);
    message.u.ticket.window = window;
    memcpy(message.u.ticket.ticket, ticket, WS_WIRE_TOKEN_SIZE);
    return message;
}

static struct ws_message activate(bool active)
{
    struct ws_message message = request(WS_MSG_ACTIVATE);
    message.u.activate.active = active;
    return message;
}

static enum ws_status surface_remove(struct peer *peer, uint32_t surface)
{
    struct ws_message message = request(WS_MSG_REMOVE_SURFACE);
    message.u.surface.surface = surface;
    return ask_status(peer, message);
}

static struct ws_window_info info_of(struct peer *asker, ws_window_id window)
{
    struct ws_message info = ask(asker, with_window(WS_MSG_QUERY_WINDOW, window));
    CHECK(info.type == WS_MSG_WINDOW_INFO && info.u.info.window == window);
    return info.u.info;
}

static bool window_exists(struct peer *asker, ws_window_id window)
{
    struct ws_message info = ask(asker, with_window(WS_MSG_QUERY_WINDOW, window));
    CHECK(info.type == WS_MSG_WINDOW_INFO || info.u.reply.status == WS_ERR_NOT_FOUND);
    return info.type == WS_MSG_WINDOW_INFO;
}

// The next event for the peer, checked to be of the type and for the window.
static struct ws_event event(struct peer *peer, uint16_t type, ws_window_id window)
{
    struct ws_message message = {0};
    CHECK(mail_take(peer, WS_MSG_EVENT, &message));
    CHECK(message.u.event.type == type);
    CHECK(message.u.event.window == window);
    return message.u.event;
}

static uint64_t presented(struct peer *peer, uint32_t serial)
{
    struct ws_message message = {0};
    CHECK(mail_take(peer, WS_MSG_PRESENTED, &message));
    CHECK(message.u.presented.commit_serial == serial);
    return message.u.presented.time_ns;
}

static void released(struct peer *peer, uint32_t surface)
{
    struct ws_message message = {0};
    CHECK(mail_take(peer, WS_MSG_SURFACE_RELEASED, &message));
    CHECK(message.u.surface.surface == surface);
}

static void t_create(void)
{
    machine_start(EPOCH);
    struct ws_server_config config;
    struct ws_server_host host;
    for (int i = 0; i < 9; i++) {
        machine_config(&config, &host);
        switch (i) {
        case 0:
            config.seal = NULL;
            break;
        case 1:
            config.epoch = 0;
            break;
        case 2:
            config.epoch = WS_EPOCH_MAX + 1;
            break;
        case 3:
            host.send = NULL;
            break;
        case 4:
            host.map_surface = NULL;
            break;
        case 5:
            host.unmap_surface = NULL;
            break;
        case 6:
            host.replaced = NULL;
            break;
        case 7:
            host.begin_frame = NULL;
            break;
        default:
            host.end_frame = NULL;
            break;
        }
        CHECK(ws_server_create(&config, &host) == NULL);
    }
    ws_server_destroy(NULL);
    machine_stop();
}

static struct ws_message hello(uint16_t least, uint16_t most)
{
    struct ws_message message = request(WS_MSG_HELLO);
    message.u.hello.version_min = least;
    message.u.hello.version_max = most;
    return message;
}

static void t_hello(void)
{
    machine_start(EPOCH);
    // The token is the seal of what ws_server.h says.
    struct peer *a = peer_ready(300);
    uint8_t input[17] = {1, EPOCH, 0, 0, 0, 0, 0, 0, 0, 300 & 0xff, 300 >> 8};
    for (int i = 0; i < 4; i++) {
        input[5 + i] = (uint8_t)(a->id >> (8 * i));
        input[13 + i] = (uint8_t)(process(300).version >> (8 * i));
    }
    uint8_t token[WS_WIRE_TOKEN_SIZE];
    seal_bytes(&M, input, sizeof input, token);
    CHECK(memcmp(token, a->token, sizeof token) == 0);

    // A second HELLO, a server's message and serial 0 break the protocol.
    struct ws_message message = hello(3, 3);
    message.serial = 9;
    CHECK(ask_raw(a, &message) == WS_ERR_INVALID);
    message = request(WS_MSG_DISPLAYS_CHANGED);
    CHECK(ask_raw(a, &message) == WS_ERR_INVALID);
    message = request(WS_MSG_CREATE_WINDOW);
    CHECK(ask_raw(a, &message) == WS_ERR_INVALID);
    CHECK(ws_server_receive(M.server, a->id, "WSV1", 4, M.now) == WS_ERR_TRUNCATED);
    CHECK(ws_server_receive(M.server, 12345, "WSV1", 4, M.now) != WS_OK);

    // Nothing may come before it.
    struct peer *b = peer_connect(300);
    message.serial = 1;
    CHECK(ask_raw(b, &message) == WS_ERR_INVALID);

    // A range with ours in it is welcome, one without gets words, and then nothing.
    struct peer *c = peer_connect(300);
    CHECK(ask(c, hello(1, 900)).type == WS_MSG_WELCOME);
    struct peer *d = peer_connect(300);
    CHECK(ask_status(d, hello(WS_WIRE_VERSION + 1, 900)) == WS_ERR_VERSION);
    message.serial = 2;
    CHECK(ask_raw(d, &message) == WS_ERR_INVALID);
    message = hello(3, 3);
    message.serial = 3;
    CHECK(ask_raw(d, &message) == WS_ERR_INVALID);

    // One in another version's layout is answered in that version (finding 36).
    struct peer *e = peer_connect(300);
    uint8_t old[24] = {'W', 'S', 'V', '1', 1, 0, WS_MSG_HELLO, 0, 24, 0, 0, 0, 77,
                       0,   0,   0,   1,   0, 1};
    CHECK(ws_server_receive(M.server, e->id, old, sizeof old, M.now) == WS_OK);
    CHECK(mail_take(e, WS_MSG_REPLY, &message));
    CHECK(message.serial == 77 && message.u.reply.status == WS_ERR_VERSION);
    CHECK(ws_server_receive(M.server, e->id, old, sizeof old, M.now) != WS_OK);
    CHECK(ws_server_receive(M.server, a->id, old, sizeof old, M.now) == WS_ERR_VERSION);
    machine_stop();
}

static struct ws_message claim(const struct peer *former, const uint8_t *token)
{
    struct ws_message message = hello(WS_WIRE_VERSION, WS_WIRE_VERSION);
    message.u.hello.former_epoch = M.epoch;
    message.u.hello.former_client = former->id;
    memcpy(message.u.hello.former_token, token, WS_WIRE_TOKEN_SIZE);
    return message;
}

// Finding 4 and 20, ADR-590.
static void t_claims(void)
{
    machine_start(EPOCH);
    struct peer *former = peer_ready(10);
    struct peer former_copy = *former;
    uint8_t ticket[WS_WIRE_TOKEN_SIZE];
    ws_window_id window = window_new(former, ticket);
    uint8_t bad[WS_WIRE_TOKEN_SIZE];
    memcpy(bad, former->token, sizeof bad);
    bad[31] ^= 1;

    // A claim that does not stand leaves the former one alone and gets a new connection.
    struct peer *wrong_token = peer_connect(10);
    CHECK(ask(wrong_token, claim(former, bad)).type == WS_MSG_WELCOME);
    struct peer *wrong_pid = peer_connect(11);
    CHECK(ask(wrong_pid, claim(former, former->token)).type == WS_MSG_WELCOME);
    CHECK(window_exists(former, window) && !former->replaced);
    // Neither is the window theirs, nor another process's that has the ticket.
    CHECK(ask_status(wrong_token, restore(window, ticket)) == WS_ERR_NOT_OWNER);
    CHECK(ask_status(wrong_pid, restore(window, ticket)) == WS_ERR_NOT_OWNER);

    // One that stands ends the former one.
    struct peer *next = peer_connect(10);
    former->told = true;
    CHECK(ask(next, claim(&former_copy, former_copy.token)).type == WS_MSG_WELCOME);
    CHECK(!window_exists(next, window) && former->replaced);
    uint8_t byte = 0;
    CHECK(ws_server_receive(M.server, former_copy.id, &byte, 1, M.now) != WS_OK);
    ws_server_disconnect(M.server, former_copy.id, M.now);
    ws_server_writable(M.server, former_copy.id);

    // The ticket decides, not the claim: another connection of the program may use it.
    CHECK(ask_status(wrong_pid, restore(window, ticket)) == WS_ERR_NOT_OWNER);
    ticket[0] ^= 1;
    CHECK(ask_status(next, restore(window, ticket)) == WS_ERR_NOT_OWNER);
    ticket[0] ^= 1;
    CHECK(ask_status(next, restore(window + 1, ticket)) == WS_ERR_NOT_OWNER);
    struct ws_message answer = ask(wrong_token, restore(window, ticket));
    CHECK(answer.u.reply.status == WS_OK && answer.u.reply.value == window);
    CHECK(ask_status(next, restore(window, ticket)) == WS_ERR_NOT_OWNER); // in use
    // Claiming a client that never said HELLO, or itself, does nothing.
    struct peer *silent = peer_connect(10);
    struct peer *self = peer_connect(10);
    CHECK(ask(self, claim(self, former_copy.token)).type == WS_MSG_WELCOME);
    struct peer *other = peer_connect(10);
    CHECK(ask(other, claim(silent, former_copy.token)).type == WS_MSG_WELCOME);
    CHECK(ask(silent, hello(3, 3)).type == WS_MSG_WELCOME);
    machine_stop();

    // After a restart the ticket still holds, for the same process only.
    machine_start(EPOCH + 1);
    struct peer *stranger = peer_ready(11);
    CHECK(ask_status(stranger, restore(window, ticket)) == WS_ERR_NOT_OWNER);
    struct peer *same = peer_ready(10);
    CHECK(ask_status(same, restore(window, ticket)) == WS_OK);
    CHECK(info_of(stranger, window).pid == 10);
    // The ticket is the seal of what ws_server.h says.
    uint8_t input[13] = {2, 0, 0, 0, 0, 10};
    for (int i = 0; i < 4; i++) {
        input[1 + i] = (uint8_t)(window >> (8 * i));
        input[9 + i] = (uint8_t)(process(10).version >> (8 * i));
    }
    uint8_t seal[WS_WIRE_TOKEN_SIZE];
    seal_bytes(&M, input, sizeof input, seal);
    CHECK(memcmp(seal, ticket, sizeof seal) == 0);
    machine_stop();
}

// Findings 5 and 21, ADR-591.
static void t_connections(void)
{
    machine_start(EPOCH);
    M.unchecked = true;
    ws_client_id last = 0;
    ws_client_id id = 0;
    for (int i = 0; i < 6000; i++) { // more than may be connected at one time
        CHECK(ws_server_connect(M.server, process(50), &id) == WS_OK);
        CHECK(id > last);
        last = id;
        ws_server_disconnect(M.server, id, M.now);
    }
    // One program has eight connections, all programs together 4096.
    ws_client_id own[WS_SERVER_PROGRAM_CONNECTIONS_MAX];
    for (size_t i = 0; i < WS_SERVER_PROGRAM_CONNECTIONS_MAX; i++)
        CHECK(ws_server_connect(M.server, process(50), &own[i]) == WS_OK);
    CHECK(ws_server_connect(M.server, process(50), &id) == WS_ERR_LIMIT);
    ws_server_disconnect(M.server, own[3], M.now);
    CHECK(ws_server_connect(M.server, process(50), &own[3]) == WS_OK);
    // A pid that is used again is another program.
    struct ws_program_id again = process(50);
    again.version++;
    CHECK(ws_server_connect(M.server, again, &id) == WS_OK);
    ws_server_disconnect(M.server, id, M.now);
    // One user has 3072.
    size_t more = WS_SERVER_USER_CONNECTIONS_MAX - WS_SERVER_PROGRAM_CONNECTIONS_MAX;
    for (size_t i = 0; i < more; i++)
        CHECK(ws_server_connect(M.server, process((uint32_t)(100 + i / 8)), &id) == WS_OK);
    CHECK(ws_server_connect(M.server, process(60), &id) == WS_ERR_LIMIT);
    ws_server_disconnect(M.server, own[0], M.now);
    CHECK(ws_server_connect(M.server, process(60), &id) == WS_OK);
    more = WS_SERVER_CONNECTIONS_MAX - WS_SERVER_USER_CONNECTIONS_MAX;
    ws_client_id theirs = 0;
    for (size_t i = 0; i < more; i++) {
        struct ws_program_id other = process((uint32_t)(5000 + i / 8));
        other.user = 88;
        CHECK(ws_server_connect(M.server, other, &theirs) == WS_OK);
    }
    struct ws_program_id last_one = process(61);
    last_one.user = 0;
    CHECK(ws_server_connect(M.server, last_one, &id) == WS_ERR_LIMIT);
    ws_server_disconnect(M.server, theirs, M.now);
    CHECK(ws_server_connect(M.server, last_one, &id) == WS_OK);
    machine_stop();
}

static struct peer *of_user(uint32_t pid, uint32_t user)
{
    struct ws_program_id program = process(pid);
    program.user = user;
    return peer_ready_as(program);
}

static enum ws_status windows_more(struct peer *peer, size_t count)
{
    enum ws_status status = WS_OK;
    for (size_t i = 0; i < count && status == WS_OK; i++) {
        struct ws_message answer = ask(peer, request(WS_MSG_CREATE_WINDOW));
        if (answer.type != WS_MSG_WINDOW_CREATED)
            status = (enum ws_status)answer.u.reply.status;
        mail_drop();
    }
    return status;
}

static enum ws_status surfaces_more(struct peer *peer, uint32_t first, uint32_t count)
{
    enum ws_status status = WS_OK;
    for (uint32_t i = 0; i < count && status == WS_OK; i++)
        status = surface_new(peer, first + i, 1, 1, 4);
    mail_drop();
    return status;
}

// What a user may have with however many programs, and all users together (ADR-659).
static void t_user_limits(void)
{
    enum { EACH = WS_SCENE_MAX_WINDOWS_PER_CLIENT };
    machine_start(EPOCH);
    struct peer *first[4], *second[2];
    for (uint32_t i = 0; i < 4; i++)
        first[i] = of_user(20 + i, 501);
    for (uint32_t i = 0; i < 2; i++)
        second[i] = of_user(30 + i, 502);
    for (size_t i = 0; i < WS_SERVER_USER_WINDOWS_MAX / EACH; i++)
        CHECK(windows_more(first[i], EACH) == WS_OK);
    CHECK(windows_more(first[3], 1) == WS_ERR_LIMIT);
    CHECK(windows_more(second[0], WS_SERVER_WINDOWS_MAX - WS_SERVER_USER_WINDOWS_MAX) == WS_OK);
    CHECK(windows_more(second[1], 1) == WS_ERR_LIMIT);

    // Lists that nobody reads: what the server keeps of them is bounded.
    struct ws_message list = request(WS_MSG_LIST_WINDOWS);
    list.u.list.all = 1;
    struct peer *readers[17];
    for (uint32_t i = 0; i < 17; i++) {
        readers[i] = of_user(40 + i / 4, 501);
        peer_reads(readers[i], 0);
        ask(readers[i], list);
    }
    peer_reads(readers[16], -1);
    struct ws_message answer = answer_take(readers[16], readers[16]->serial);
    CHECK(answer.type == WS_MSG_REPLY && answer.u.reply.status == WS_ERR_LIMIT);
    CHECK(ask(second[0], list).u.reply.status == WS_OK);
    mail_drop();
    peer_disconnect(readers[3]);
    CHECK(ask(readers[16], list).u.reply.status == WS_OK);

    // What goes makes room.
    peer_disconnect(first[0]);
    CHECK(windows_more(first[3], 1) == WS_OK);
    machine_stop();

    machine_start(EPOCH);
    for (uint32_t i = 0; i < 4; i++)
        first[i] = of_user(20 + i / 2, 501); // two connections each
    struct peer *other = of_user(30, 502);
    CHECK(surfaces_more(first[0], 1, WS_SURFACES_MAX - 1) == WS_OK);
    CHECK(surfaces_more(first[1], 1, 1) == WS_OK);
    CHECK(surfaces_more(first[1], 2, 1) == WS_ERR_LIMIT); // the program's
    CHECK(surfaces_more(first[2], 1, WS_SERVER_USER_SURFACES_MAX - WS_SURFACES_MAX) == WS_OK);
    struct peer *third = of_user(22, 501);
    CHECK(surfaces_more(third, 1, 1) == WS_ERR_LIMIT); // the user's
    CHECK(surfaces_more(other, 1, WS_SERVER_SURFACES_MAX - WS_SERVER_USER_SURFACES_MAX) == WS_OK);
    CHECK(surfaces_more(other, 50000, 1) == WS_ERR_LIMIT); // all of them
    CHECK(surface_remove(other, 1) == WS_OK);
    CHECK(surfaces_more(other, 50000, 1) == WS_OK);
    peer_disconnect(first[0]);
    CHECK(surfaces_more(third, 1, 1) == WS_OK);
    machine_stop();
}

// Counts of a program that is gone stay with it, and are not another's (ADR-652).
static void t_program_versions(void)
{
    machine_start(EPOCH);
    uint8_t ticket[WS_WIRE_TOKEN_SIZE];
    struct peer *first = peer_ready(30);
    ws_window_id window = window_new(first, ticket);
    peer_disconnect(first);
    struct ws_program_id next = process(30);
    next.version++;
    struct peer *second = peer_connect_as(next);
    CHECK(ask(second, hello(3, 3)).type == WS_MSG_WELCOME);
    CHECK(ask_status(second, restore(window, ticket)) == WS_ERR_NOT_OWNER);
    // The kernel's versions went round: the same version, but another pid.
    struct ws_program_id round = process(30);
    round.pid = 31;
    struct peer *third = peer_connect_as(round);
    CHECK(ask(third, hello(3, 3)).type == WS_MSG_WELCOME);
    CHECK(ask_status(third, restore(window, ticket)) == WS_ERR_NOT_OWNER);
    CHECK(info_of(third, window_new(third, NULL)).pid == 31);
    machine_stop();
}

static void t_window_limit(void)
{
    machine_start(EPOCH);
    struct peer *a = peer_ready(20);
    struct peer *b = peer_ready(20);
    struct peer *c = peer_ready(21);
    ws_window_id window = 0;
    for (int i = 0; i < 2048; i++) {
        window = window_new(a, NULL);
        window_new(b, NULL);
        mail_drop();
    }
    // The limit is the program's, over its connections.
    struct ws_message answer = ask(a, request(WS_MSG_CREATE_WINDOW));
    CHECK(answer.type == WS_MSG_REPLY && answer.u.reply.status == WS_ERR_LIMIT);
    CHECK(ask(b, request(WS_MSG_CREATE_WINDOW)).u.reply.status == WS_ERR_LIMIT);
    CHECK(ask(c, request(WS_MSG_CREATE_WINDOW)).type == WS_MSG_WINDOW_CREATED);
    const struct ws_op destroy = op_destroy(window);
    CHECK(commit_ok(a, &destroy, 1) == WS_OK);
    CHECK(ask(b, request(WS_MSG_CREATE_WINDOW)).type == WS_MSG_WINDOW_CREATED);
    CHECK(ask(b, request(WS_MSG_CREATE_WINDOW)).u.reply.status == WS_ERR_LIMIT);

    // Finding 1: a list of any length is one answer. 4097 windows, none on screen.
    mail_drop();
    answer = list_windows(c, true);
    CHECK(answer.u.reply.status == WS_OK && answer.u.reply.value == 4097);
    CHECK(mail_count(c, WS_MSG_WINDOW_INFO) == 4097);
    ws_window_id before = 0;
    size_t of_c = 0;
    for (size_t i = 0; i < M.mail_count; i++) {
        const struct ws_window_info *info = &M.mail[i].message.u.info;
        if (M.mail[i].message.type != WS_MSG_WINDOW_INFO)
            continue;
        CHECK(info->window > before);
        before = info->window;
        CHECK(info->pid == (info->client == c->id ? 21u : 20u));
        of_c += info->client == c->id;
    }
    CHECK(of_c == 1);
    machine_stop();
}

static void t_lists(void)
{
    machine_start(EPOCH);
    struct peer *a = peer_ready(30);
    struct peer *b = peer_ready(31);
    // An empty list leaves nothing open (finding 1).
    for (int i = 0; i < 3; i++) {
        struct ws_message answer = list_windows(a, i % 2);
        CHECK(answer.type == WS_MSG_REPLY && answer.u.reply.status == WS_OK);
        CHECK(answer.u.reply.value == 0);
    }
    // Forty windows of two clients in turn, every third one on screen at another level.
    ws_window_id windows[40];
    for (int i = 0; i < 40; i++) {
        struct peer *owner = i % 2 == 0 ? a : b;
        windows[i] = window_new(owner, NULL);
        struct ws_op ops[] = {
            op_bounds(windows[i], i, 2 * i, 10 + i, 20),
            op_level(windows[i], i % 5),
            op_alpha(windows[i], 0.5f),
            op_flags(windows[i], WS_WINDOW_SHADOW),
            op_order(windows[i], WS_PLACE_ABOVE, 0),
        };
        CHECK(commit_ok(owner, ops, i % 3 == 0 ? 5 : 4) == WS_OK);
    }
    mail_drop();
    struct ws_message answer = list_windows(a, true);
    uint32_t serial = answer.serial;
    CHECK(answer.u.reply.value == 40);
    int32_t level = INT32_MAX;
    ws_window_id last = UINT32_MAX;
    for (int i = 0; i < 40; i++) {
        struct ws_message message = {0};
        CHECK(mail_take(a, WS_MSG_WINDOW_INFO, &message));
        CHECK(message.serial == serial);
        const struct ws_window_info *info = &message.u.info;
        int32_t n = 0;
        while (n < 40 && windows[n] != info->window)
            n++;
        CHECK(n < 40);
        bool on_screen = i < 14; // 0, 3 and so on to 39
        CHECK(info->on_screen == on_screen && (n % 3 == 0) == on_screen);
        CHECK(info->client == (n % 2 == 0 ? a->id : b->id));
        CHECK(info->pid == (n % 2 == 0 ? 30u : 31u));
        CHECK(info->level == n % 5 && info->flags == WS_WINDOW_SHADOW);
        CHECK(fabsf(info->alpha - 0.5f) < 0.001f);
        // The place is told only of a window that was on screen (claim 17).
        CHECK(info->bounds.x == (on_screen ? n : 0) && info->bounds.y == (on_screen ? 2 * n : 0));
        CHECK(info->bounds.width == (on_screen ? 10 + n : 0));
        CHECK(info->bounds.height == (on_screen ? 20 : 0));
        if (i == 14) {
            last = 0;
        }
        if (on_screen) {
            // Front to back: by level, then the last ordered in first.
            CHECK(info->level < level || (info->level == level && info->window < last));
            level = info->level;
        }
        else {
            CHECK(info->window > last);
        }
        last = info->window;
    }
    CHECK(mail_count(a, 0) == 0);
    answer = list_windows(b, false);
    CHECK(answer.u.reply.value == 14 && mail_count(b, WS_MSG_WINDOW_INFO) == 14);
    CHECK(info_of(a, windows[1]).pid == 31); // of any client's (finding 36)
    CHECK(ask(a, with_window(WS_MSG_QUERY_WINDOW, 99)).u.reply.status == WS_ERR_NOT_FOUND);
    CHECK(ask(a, with_window(WS_MSG_QUERY_WINDOW, 0)).u.reply.status == WS_ERR_NOT_FOUND);

    // A list is what was so when it was asked, however slowly it is read, and only one is open.
    mail_drop();
    peer_reads(a, 3);
    answer = list_windows(a, true);
    CHECK(answer.u.reply.value == 40 && mail_count(a, WS_MSG_WINDOW_INFO) == 2);
    struct ws_op destroys[20];
    for (int i = 0; i < 20; i++)
        destroys[i] = op_destroy(windows[2 * i + 1]);
    CHECK(commit_ok(b, destroys, 20) == WS_OK);
    list_windows(a, false);
    uint32_t second = a->serial;
    ask(a, request(WS_MSG_LIST_DISPLAYS));
    peer_reads(a, 20);
    CHECK(mail_count(a, WS_MSG_WINDOW_INFO) == 22 && mail_count(a, 0) == 22);
    peer_reads(a, -1);
    CHECK(mail_count(a, WS_MSG_WINDOW_INFO) == 40);
    struct ws_message refusal = {0};
    for (uint32_t i = 0; i < 2; i++) {
        CHECK(mail_take(a, WS_MSG_REPLY, &refusal));
        CHECK(refusal.serial == second + i && refusal.u.reply.status == WS_ERR_LIMIT);
    }
    mail_drop();
    CHECK(list_windows(a, true).u.reply.value == 20);
    machine_stop();
}

// Finding 15, and what set_displays takes.
static void t_displays(void)
{
    machine_start(EPOCH);
    struct peer *a = peer_ready(40);
    struct peer *silent = peer_connect(41);
    struct ws_display two[2] = {display(5, 0, 0, 80, 60, 2, 60000),
                                display(9, -50, -7, 50, 40, 1, 120000)};
    machine_displays(two, 2, WS_OK);
    CHECK(mail_count(a, WS_MSG_DISPLAYS_CHANGED) == 1 && mail_count(silent, 0) == 0);
    struct ws_message answer = ask(a, request(WS_MSG_LIST_DISPLAYS));
    CHECK(answer.u.reply.status == WS_OK && answer.u.reply.value == 2);
    for (int i = 0; i < 2; i++) {
        struct ws_message message = {0};
        CHECK(mail_take(a, WS_MSG_DISPLAY_INFO, &message) && message.serial == answer.serial);
        CHECK(memcmp(&message.u.display, &two[i], sizeof two[i]) == 0);
    }
    picture_check();

    static const struct ws_display good = {1, {0, 0, 64, 48}, 1, 60000};
    struct ws_display bad[2] = {good, display(2, 64, 0, 10, 10, 1, 60000)};
    for (int i = 0; i < 12; i++) {
        struct ws_display list[2] = {bad[0], bad[1]};
        switch (i) {
        case 0:
            list[1].id = 0;
            break;
        case 1:
            list[1].id = 1;
            break;
        case 2:
            list[1].scale = 0;
            break;
        case 3:
            list[1].scale = 5;
            break;
        case 4:
            list[1].bounds.width = 0;
            break;
        case 5:
            list[1].bounds.height = -1;
            break;
        case 6:
            list[1].bounds.x = WS_COORD_MAX + 1;
            break;
        case 7:
            list[1].refresh_mhz = 0;
            break;
        case 8:
            list[0].bounds.x = 1;
            break;
        case 9:
            list[0].bounds.y = -1;
            break;
        case 10:
            list[1].bounds.x = WS_SIZE_MAX - 9;
            break;
        default:
            list[1].bounds.y = -WS_COORD_MAX;
            break;
        }
        machine_displays(list, 2, WS_ERR_INVALID);
    }
    struct ws_display many[WS_DISPLAYS_MAX + 1];
    for (uint32_t i = 0; i <= WS_DISPLAYS_MAX; i++)
        many[i] = display(i + 1, (int32_t)i * 8, 0, 8, 8, 1, 60000);
    machine_displays(many, WS_DISPLAYS_MAX + 1, WS_ERR_LIMIT);
    mail_drop();
    CHECK(ask(a, request(WS_MSG_LIST_DISPLAYS)).u.reply.value == 2); // the old ones stand
    machine_displays(many, WS_DISPLAYS_MAX, WS_OK);
    picture_check();
    CHECK(!ws_server_wants_vsync(M.server, 77));
    ws_server_vsync(M.server, 77, M.now, 0);

    // Finding 10: coming, going and coming again. One that stays keeps its buffers' past.
    for (size_t i = 0; i < 6; i++) {
        machine_displays(two, i % 2 + 1, WS_OK);
        window_shown(a, 100 + (uint32_t)i, (struct ws_rect){(int32_t)i * 4 - 12, 3, 20, 20},
                     RED + (uint32_t)i * 20);
        refresh();
        pointer((double)i, 2);
        picture_check();
        CHECK(M.displays[0].last_area <= 80 * 60);
    }
    // Together they may be as wide as WS_SIZE_MAX, not more.
    machine_displays(NULL, 0, WS_OK);
    machine_stop();
}

// Finding 2.
static void t_surfaces(void)
{
    machine_start(EPOCH);
    struct peer *a = peer_ready(50);
    static const struct ws_surface_info bad[] = {
        {1, 0, 4, 16},
        {1, 4, 0, 16},
        {1, WS_SURFACE_SIDE_MAX + 1, 1, 65540},
        {1, 1, WS_SURFACE_SIDE_MAX + 1, 4},
        {1, 0x40000000, 1, 0},
        {1, 0x40000001, 1, 4},
        {1, 4, 4, 12},
        {1, 4, 4, 18},
        {1, 4, 4, WS_ROW_BYTES_MAX + 4},
        {1, 0xffffffff, 0xffffffff, 0xfffffffc},
    };
    for (size_t i = 0; i < sizeof bad / sizeof bad[0]; i++)
        CHECK(surface_new(a, bad[i].surface, bad[i].width, bad[i].height, bad[i].row_bytes) ==
              WS_ERR_INVALID);
    CHECK(surface_new(a, 1, WS_SURFACE_SIDE_MAX, 1, WS_ROW_BYTES_MAX) == WS_OK);
    CHECK(surface_new(a, 1, 4, 4, 16) == WS_ERR_INVALID); // in use
    CHECK(surface_remove(a, 1) == WS_OK && !surface_held(a, 1));
    CHECK(surface_remove(a, 1) == WS_ERR_NOT_FOUND);
    CHECK(surface_remove(a, 0) == WS_ERR_NOT_FOUND);

    M.map_refuse = true;
    CHECK(surface_new(a, 1, 4, 4, 16) == WS_ERR_INVALID);
    M.map_refuse = false;
    M.map_null = true;
    CHECK(surface_new(a, 1, 4, 4, 16) == WS_ERR_INVALID);
    M.map_null = false;
    M.map_offset = 2;
    CHECK(surface_new(a, 1, 4, 4, 16) == WS_ERR_INVALID);
    M.map_offset = 0;
    CHECK(M.surface_count == 0);

    // Longer rows than the picture needs.
    CHECK(surface_new(a, 3, 8, 6, 52) == WS_OK);
    surface_fill(a, 3, GREEN);
    ws_window_id window = window_new(a, NULL);
    struct ws_op ops[3] = {op_bounds(window, 20, 20, 8, 6), op_surface(window, 3, 8, 6),
                           op_order(window, WS_PLACE_ABOVE, 0)};
    CHECK(commit_ok(a, ops, 3) == WS_OK);
    picture_check();
    CHECK(pixel_at(1, 27, 25) == GREEN && pixel_at(1, 20, 25) == GREEN);
    CHECK(pixel_at(1, 28, 25) == BACKGROUND);

    // What a commit may name, and which op it is told.
    struct ws_op two[2] = {op_level(window, 1), op_surface(window, 9, 8, 6)};
    struct ws_message answer = commit(a, two, 2);
    CHECK(answer.u.reply.status == WS_ERR_NOT_FOUND && answer.u.reply.value == 1);
    two[1] = op_surface(window, 3, 8, 7);
    answer = commit(a, two, 2);
    CHECK(answer.u.reply.status == WS_ERR_INVALID && answer.u.reply.value == 1);
    CHECK(info_of(a, window).level == 0);
    two[1] = op_order(window, WS_PLACE_ABOVE, window);
    answer = commit(a, two, 2);
    CHECK(answer.u.reply.status == WS_ERR_INVALID && answer.u.reply.value == 1);

    // Another client's surface of the same number is another one.
    struct peer *b = peer_ready(51);
    ws_window_id other = window_new(b, NULL);
    ops[0] = op_surface(other, 3, 8, 6);
    CHECK(commit_ok(b, ops, 1) == WS_ERR_NOT_FOUND);

    // Finding 16: surface 0 takes the contents away.
    ops[0] = op_surface(window, 0, 0, 0);
    mail_drop();
    CHECK(commit_ok(a, ops, 1) == WS_OK);
    released(a, 3);
    picture_check();
    CHECK(pixel_at(1, 24, 23) == BACKGROUND);
    machine_stop();
}

// Findings 11, 21 and 35.
static void t_release(void)
{
    machine_start(EPOCH);
    struct peer *a = peer_ready(60);
    ws_window_id window = window_shown(a, 1, (struct ws_rect){0, 0, 16, 16}, RED);
    CHECK(surface_new(a, 2, 16, 16, 64) == WS_OK);
    surface_fill(a, 2, BLUE);
    mail_drop();
    // Two surfaces in turn: each time one goes, it is told.
    for (uint32_t i = 0; i < 6; i++) {
        struct ws_op op = op_surface(window, 2 - i % 2, 16, 16);
        CHECK(commit_ok(a, &op, 1) == WS_OK);
        released(a, 1 + i % 2);
        CHECK(mail_count(a, WS_MSG_SURFACE_RELEASED) == 0);
    }
    // Set and replaced in one commit: it was used for a moment, so it is told too.
    struct ws_op both[2] = {op_surface(window, 2, 16, 16), op_surface(window, 1, 16, 16)};
    CHECK(commit_ok(a, both, 2) == WS_OK);
    released(a, 2);
    // The same one again releases nothing, and neither does one of two windows.
    CHECK(commit_ok(a, &both[1], 1) == WS_OK);
    ws_window_id second = window_new(a, NULL);
    struct ws_op op = op_surface(second, 1, 16, 16);
    CHECK(commit_ok(a, &op, 1) == WS_OK);
    op = op_surface(window, 2, 16, 16);
    CHECK(commit_ok(a, &op, 1) == WS_OK);
    CHECK(mail_count(a, WS_MSG_SURFACE_RELEASED) == 0);
    op = op_destroy(second);
    CHECK(commit_ok(a, &op, 1) == WS_OK);
    released(a, 1);

    // A cursor's surface is in use too, from its SET_CURSOR to the next one, whoever is active.
    const struct ws_cursor cursor = {WS_CURSOR_SURFACE, 1, 2, 3, 4};
    CHECK(cursor_set(a, cursor) == WS_OK && cursor_set(a, cursor) == WS_OK);
    CHECK(mail_count(a, WS_MSG_SURFACE_RELEASED) == 0);
    op = op_surface(window, 1, 16, 16);
    CHECK(commit_ok(a, &op, 1) == WS_OK);
    released(a, 2);
    op = op_surface(window, 2, 16, 16);
    CHECK(commit_ok(a, &op, 1) == WS_OK);
    CHECK(mail_count(a, WS_MSG_SURFACE_RELEASED) == 0);
    CHECK(cursor_set(a, (struct ws_cursor){.shape = WS_CURSOR_HIDDEN}) == WS_OK);
    released(a, 1);

    // Removed while shown: it stays on the glass, its number is not free, and no release comes.
    CHECK(surface_remove(a, 2) == WS_OK && surface_held(a, 2));
    CHECK(surface_remove(a, 2) == WS_ERR_NOT_FOUND);
    CHECK(surface_new(a, 2, 4, 4, 16) == WS_ERR_INVALID);
    op = op_surface(window, 2, 16, 16);
    CHECK(commit_ok(a, &op, 1) == WS_ERR_NOT_FOUND);
    op = op_bounds(window, 30, 20, 16, 16);
    CHECK(commit_ok(a, &op, 1) == WS_OK);
    picture_check();
    CHECK(pixel_at(1, 40, 30) == BLUE);
    op = op_surface(window, 1, 16, 16);
    CHECK(commit_ok(a, &op, 1) == WS_OK);
    CHECK(!surface_held(a, 2) && mail_count(a, WS_MSG_SURFACE_RELEASED) == 0);
    CHECK(surface_new(a, 2, 4, 4, 16) == WS_OK); // now it is

    // A number can be used again and again, far more often than there may be surfaces.
    for (int i = 0; i < 13000; i++) {
        CHECK(surface_new(a, 77, 1, 1, 4) == WS_OK);
        CHECK(surface_remove(a, 77) == WS_OK);
        mail_drop();
    }
    CHECK(M.surface_count == 2);
    for (uint32_t i = 2; i < WS_SURFACES_MAX; i++)
        CHECK(surface_new(a, 1000000 - i, 1, 1, 4) == WS_OK);
    CHECK(surface_new(a, 3, 1, 1, 4) == WS_ERR_LIMIT);
    CHECK(surface_remove(a, 1000000 - 5) == WS_OK);
    CHECK(surface_new(a, 3, 1, 1, 4) == WS_OK);
    peer_disconnect(a);
    CHECK(M.surface_count == 0);
    machine_stop();
}

// A release that waits in the outbox when the surface is used again is not so any more.
static void t_release_waiting(void)
{
    machine_start(EPOCH);
    struct peer *a = peer_ready(61);
    ws_window_id window = window_shown(a, 1, (struct ws_rect){0, 0, 16, 16}, RED);
    CHECK(surface_new(a, 2, 16, 16, 64) == WS_OK);
    mail_drop();
    peer_reads(a, 0);
    struct ws_op op = op_surface(window, 2, 16, 16);
    commit(a, &op, 1);
    op = op_surface(window, 1, 16, 16);
    commit(a, &op, 1);
    peer_reads(a, -1);
    released(a, 2);
    CHECK(mail_count(a, WS_MSG_SURFACE_RELEASED) == 0);
    // Removed with a release waiting: none comes.
    peer_reads(a, 0);
    op = op_surface(window, 2, 16, 16);
    commit(a, &op, 1);
    struct ws_message gone = request(WS_MSG_REMOVE_SURFACE);
    gone.u.surface.surface = 1;
    ask(a, gone);
    CHECK(!surface_held(a, 1));
    peer_reads(a, -1);
    CHECK(mail_count(a, WS_MSG_SURFACE_RELEASED) == 0);
    machine_stop();
}

static struct ws_op damage_all(ws_window_id window)
{
    return op_surface(window, 1, 16, 16);
}

// Findings 12 to 14, ADR-592.
static void t_presented(void)
{
    machine_start(EPOCH);
    struct peer *a = peer_ready(70);
    ws_window_id window = window_shown(a, 1, (struct ws_rect){0, 0, 16, 16}, RED);
    picture_check();
    mail_drop();
    CHECK(!ws_server_wants_vsync(M.server, 1));

    // In a frame: paid when that frame is on the glass, with the refresh's time.
    struct ws_op op = damage_all(window);
    CHECK(commit_ok(a, &op, 1) == WS_OK);
    uint32_t first = a->serial;
    CHECK(ws_server_wants_vsync(M.server, 1));
    CHECK(ws_server_wake_time(M.server) != 0);
    uint64_t start = M.now;
    // A refresh before the frame says nothing of it.
    ws_server_vsync(M.server, 1, start + 1, 0);
    CHECK(mail_count(a, WS_MSG_PRESENTED) == 0);
    M.now = ws_server_wake_time(M.server);
    CHECK(ws_server_compose(M.server, M.now) == WS_OK);
    uint64_t frame = M.displays[0].last_vsync;
    CHECK(frame > start && ws_server_wake_time(M.server) == 0);
    CHECK(ws_server_wants_vsync(M.server, 1)); // still owed
    // One made after the frame was drawn is not in it, though the frame is not shown yet.
    M.now += 10;
    CHECK(commit_ok(a, &op, 1) == WS_OK);
    uint32_t second = a->serial;
    ws_server_vsync(M.server, 1, frame - 1, 0); // the old frame stays one refresh longer
    CHECK(mail_count(a, WS_MSG_PRESENTED) == 0);
    M.now = frame + 5;
    ws_server_vsync(M.server, 1, frame + 5, frame);
    CHECK(presented(a, first) == frame + 5);
    CHECK(mail_count(a, WS_MSG_PRESENTED) == 0);
    M.displays[0].last_shown = frame;
    picture_check();
    CHECK(presented(a, second) > frame + 5);

    // Nothing to draw: the next refresh after it, not one before it, and without a frame.
    op = op_alpha(window, 1.0f);
    uint64_t begun = M.displays[0].begun;
    CHECK(commit_ok(a, &op, 1) == WS_OK);
    CHECK(ws_server_wants_vsync(M.server, 1) && ws_server_wake_time(M.server) == 0);
    ws_server_vsync(M.server, 1, M.now, 0);
    CHECK(mail_count(a, WS_MSG_PRESENTED) == 0);
    M.now += 7;
    ws_server_vsync(M.server, 1, M.now, 0);
    CHECK(presented(a, a->serial) == M.now);
    CHECK(!ws_server_wants_vsync(M.server, 1) && M.displays[0].begun == begun);
    // The same for no ops at all.
    CHECK(commit_ok(a, NULL, 0) == WS_OK);
    refresh();
    CHECK(presented(a, a->serial) == M.now);

    // Finding 13: without a buffer the damage waits for the next refresh by itself.
    op = damage_all(window);
    surface_fill(a, 1, GREEN);
    CHECK(commit_ok(a, &op, 1) == WS_OK);
    M.buffers_busy = 2;
    refresh();
    CHECK(mail_count(a, WS_MSG_PRESENTED) == 0 && ws_server_wants_vsync(M.server, 1));
    CHECK(ws_server_wake_time(M.server) != 0);
    refresh();
    refresh();
    refresh();
    CHECK(presented(a, a->serial) <= M.now);
    CHECK(pixel_at(1, 3, 40) == BACKGROUND && pixel_at(1, 14, 2) == GREEN);
    picture_check();

    // The limit counts what has not come (finding 14).
    mail_drop();
    peer_reads(a, -1);
    for (uint32_t i = 0; i < WS_PRESENTED_MAX; i++)
        CHECK(commit_ok(a, &op, i % 2) == WS_OK);
    CHECK(commit_ok(a, &op, 1) == WS_ERR_LIMIT);
    refresh();
    refresh();
    CHECK(mail_count(a, WS_MSG_PRESENTED) == WS_PRESENTED_MAX);
    CHECK(commit_ok(a, &op, 1) == WS_OK);
    refresh();
    refresh();

    // Without a display it comes at once, with the time of the call, however many.
    machine_displays(NULL, 0, WS_OK);
    mail_drop();
    for (int i = 0; i < 1500; i++) {
        CHECK(commit_ok(a, &op, 1) == WS_OK);
        CHECK(presented(a, a->serial) == M.now);
        mail_drop();
    }
    CHECK(ws_server_wake_time(M.server) == 0);
    machine_stop();
}

// Commits that wait when the main display changes.
static void t_presented_displays(void)
{
    machine_start(EPOCH);
    struct ws_display one[2] = {display(1, 0, 0, 64, 48, 1, 60000),
                                display(2, 64, 0, 32, 48, 1, 60000)};
    struct ws_display other[2] = {display(2, 0, 0, 32, 48, 1, 60000),
                                  display(1, 32, 0, 64, 48, 1, 60000)};
    machine_displays(one, 2, WS_OK);
    struct peer *a = peer_ready(71);
    ws_window_id window = window_shown(a, 1, (struct ws_rect){0, 0, 16, 16}, RED);
    ws_window_id right = window_shown(a, 2, (struct ws_rect){70, 0, 16, 16}, BLUE);
    picture_check();
    mail_drop();
    // Seen on the second display only: the next refresh of the main one, as ws_server.h says.
    struct ws_op op = op_alpha(right, 0.5f);
    CHECK(commit_ok(a, &op, 1) == WS_OK);
    CHECK(ws_server_wants_vsync(M.server, 1) && ws_server_wants_vsync(M.server, 2));
    M.now++;
    ws_server_vsync(M.server, 2, M.now, 0);
    CHECK(mail_count(a, WS_MSG_PRESENTED) == 0);
    ws_server_vsync(M.server, 1, M.now, 0);
    CHECK(presented(a, a->serial) == M.now);
    picture_check();

    // A frame of the old main display does not pay after the change.
    op = damage_all(window);
    CHECK(commit_ok(a, &op, 1) == WS_OK);
    uint32_t serial = a->serial;
    M.now = ws_server_wake_time(M.server);
    CHECK(ws_server_compose(M.server, M.now) == WS_OK);
    uint64_t old_frame = M.displays[0].last_vsync;
    machine_displays(other, 2, WS_OK);
    M.now = old_frame + 1;
    ws_server_vsync(M.server, 1, M.now, old_frame);
    ws_server_vsync(M.server, 2, M.now, 0);
    CHECK(mail_count(a, WS_MSG_PRESENTED) == 0);
    refresh();
    refresh();
    CHECK(presented(a, serial) == M.now || mail_count(a, WS_MSG_PRESENTED) == 0);
    picture_check();
    // When the last display goes, what waits is paid.
    CHECK(commit_ok(a, &op, 1) == WS_OK);
    machine_displays(NULL, 0, WS_OK);
    CHECK(presented(a, a->serial) == M.now);
    machine_stop();
}

// Findings 6 and 7, ADR-593.
static void t_slow_clients(void)
{
    machine_start(EPOCH);
    struct peer *slow = peer_ready(80);
    struct peer *quick = peer_ready(81);
    ws_window_id theirs = window_shown(slow, 1, (struct ws_rect){0, 0, 16, 16}, RED);
    ws_window_id window = window_shown(quick, 1, (struct ws_rect){20, 0, 16, 16}, GREEN);
    picture_check();
    mail_drop();
    peer_reads(slow, 0);
    struct ws_op op = damage_all(theirs);
    commit(slow, &op, 1);
    // One that does not read holds up nobody.
    op = damage_all(window);
    CHECK(commit_ok(quick, &op, 1) == WS_OK);
    refresh();
    refresh();
    presented(quick, quick->serial);

    // Covering and uncovering its window a thousand times leaves one notice, the last.
    struct ws_op cover[] = {op_flags(window, WS_WINDOW_OPAQUE), op_bounds(window, 0, 0, 16, 16),
                            op_bounds(window, 20, 0, 16, 16)};
    CHECK(commit_ok(quick, cover, 1) == WS_OK);
    for (int i = 0; i < 1000; i++) {
        CHECK(commit_ok(quick, &cover[1 + i % 2], 1) == WS_OK);
        refresh();
        mail_drop();
    }
    machine_displays(&(struct ws_display){1, {0, 0, 64, 48}, 1, 60000}, 1, WS_OK);
    machine_displays(&(struct ws_display){1, {0, 0, 64, 48}, 1, 60000}, 1, WS_OK);
    CHECK(commit_ok(quick, &cover[1], 1) == WS_OK);
    refresh();
    mail_drop();
    peer_reads(slow, -1);
    // In the order they were made; what is newer went to the end.
    static const uint16_t order[] = {WS_MSG_REPLY, WS_MSG_PRESENTED, WS_MSG_DISPLAYS_CHANGED,
                                     WS_MSG_VISIBILITY};
    CHECK(mail_count(slow, 0) == 4);
    for (int i = 0; i < 4; i++) {
        struct ws_message message = {0};
        CHECK(mail_take(slow, 0, &message) && message.type == order[i]);
        if (message.type == WS_MSG_VISIBILITY)
            CHECK(message.u.visibility.window == theirs && message.u.visibility.visible == 0);
    }

    // Requests stay open until their answer is taken: 1024 of them, then it is the client's fault.
    peer_reads(slow, 0);
    for (int i = 0; i < 1024; i++) {
        struct ws_message query = with_window(WS_MSG_QUERY_WINDOW, theirs);
        query.serial = ++slow->serial;
        CHECK(ask_raw(slow, &query) == WS_OK);
    }
    struct ws_message query = with_window(WS_MSG_QUERY_WINDOW, theirs);
    query.serial = ++slow->serial;
    CHECK(ask_raw(slow, &query) == WS_ERR_LIMIT);
    peer_reads(slow, 1);
    CHECK(ask_raw(slow, &query) == WS_OK);
    peer_reads(slow, -1);
    CHECK(mail_count(slow, WS_MSG_WINDOW_INFO) == 1025);

    // Events: the one refused goes first, answers before all of them.
    mail_drop();
    peer_reads(quick, 0);
    pointer(3, 3);
    button(0, true);
    CHECK(mail_count(quick, 0) == 0);
    ask(quick, with_window(WS_MSG_QUERY_WINDOW, theirs));
    peer_reads(quick, -1);
    CHECK(mail_take(quick, WS_MSG_WINDOW_INFO, NULL));
    event(quick, WS_EVENT_MOUSE_ENTERED, window);
    event(quick, WS_EVENT_MOUSE_MOVED, window);
    event(quick, WS_EVENT_APP_ACTIVATED, 0);
    event(quick, WS_EVENT_MOUSE_DOWN, window);

    // One that is gone gets nothing more, and the rest goes on until it is disconnected.
    quick->dead = true;
    button(0, false);
    CHECK(quick->told);
    pointer(5, 5);
    op = damage_all(theirs);
    CHECK(commit_ok(slow, &op, 1) == WS_OK);
    refresh();
    peer_disconnect(quick);
    picture_check();
    machine_stop();
}

static void t_visibility(void)
{
    machine_start(EPOCH);
    struct peer *a = peer_ready(90);
    ws_window_id window = window_new(a, NULL);
    CHECK(mail_count(a, WS_MSG_VISIBILITY) == 0); // not visible is what it starts as
    CHECK(surface_new(a, 1, 8, 8, 32) == WS_OK);
    surface_fill(a, 1, RED);
    struct ws_op ops[3] = {op_bounds(window, 2, 2, 8, 8), op_surface(window, 1, 8, 8),
                           op_order(window, WS_PLACE_ABOVE, 0)};
    CHECK(commit_ok(a, ops, 3) == WS_OK);
    // What is seen is found for a frame, and not for each commit.
    CHECK(mail_count(a, WS_MSG_VISIBILITY) == 0);
    refresh();
    struct ws_message message = {0};
    CHECK(mail_take(a, WS_MSG_VISIBILITY, &message));
    CHECK(message.u.visibility.window == window && message.u.visibility.visible == 1);
    // Another client's disconnect uncovers it again.
    struct peer *b = peer_ready(91);
    ws_window_id cover = window_shown(b, 1, (struct ws_rect){0, 0, 20, 20}, BLUE);
    refresh();
    CHECK(mail_count(a, WS_MSG_VISIBILITY) == 0);
    struct ws_op op = op_flags(cover, WS_WINDOW_OPAQUE);
    CHECK(commit_ok(b, &op, 1) == WS_OK);
    refresh();
    CHECK(mail_take(a, WS_MSG_VISIBILITY, &message) && message.u.visibility.visible == 0);
    peer_disconnect(b);
    refresh();
    CHECK(mail_take(a, WS_MSG_VISIBILITY, &message) && message.u.visibility.visible == 1);
    // A display that goes takes the sight of it away.
    machine_displays(NULL, 0, WS_OK);
    CHECK(mail_take(a, WS_MSG_VISIBILITY, &message) && message.u.visibility.visible == 0);
    machine_stop();
}

// Findings 8 and 35: what the glass shows of the pointer.
static void t_cursor(void)
{
    machine_start(EPOCH);
    struct ws_display two[2] = {display(1, 0, 0, 64, 48, 1, 60000),
                                display(2, 64, 0, 40, 48, 2, 60000)};
    machine_displays(two, 2, WS_OK);
    struct peer *a = peer_ready(100);
    struct peer *b = peer_ready(101);
    window_shown(a, 1, (struct ws_rect){0, 0, 30, 48}, GREEN);
    window_shown(b, 1, (struct ws_rect){30, 0, 70, 48}, BLUE);
    picture_check();
    // The arrow starts at 0, 0 with a black tip, white inside.
    CHECK(pixel_at(1, 0, 0) == 0xFF000000u && pixel_at(1, 1, 4) == 0xFFFFFFFFu);
    CHECK(pixel_at(1, 11, 0) == GREEN);
    // It moves without a trail, over both displays (finding 12).
    for (int i = 0; i < 30; i++) {
        pointer(i * 3.7, i * 1.3);
        if (i % 3 == 0)
            picture_check();
        else
            refresh();
    }
    pointer(70.9, 9.9);
    picture_check();
    CHECK(pixel_at(2, 70, 9) == 0xFF000000u && pixel_at(2, 69, 9) == BLUE);
    CHECK(pixel_at(1, 0, 0) == GREEN);
    pointer(-0.5, 5); // half of a point left of the display is not on it
    picture_check();
    CHECK(pixel_at(1, 0, 5) != 0xFF000000u || pixel_at(1, 0, 6) == 0xFF000000u);

    // A picture of its own: 12 by 8 points at two pixels each, the hot spot at 5, 6.
    CHECK(surface_new(a, 9, 24, 16, 96) == WS_OK);
    surface_fill(a, 9, RED);
    struct ws_cursor cursor = {WS_CURSOR_SURFACE, 9, 2, 5, 6};
    CHECK(cursor_set(a, cursor) == WS_OK);
    pointer(20, 20);
    picture_check();
    CHECK(pixel_at(1, 20, 20) == 0xFF000000u); // a is not active
    CHECK(ask_status(a, activate(true)) == WS_OK);
    picture_check();
    CHECK(pixel_at(1, 15, 14) == RED && pixel_at(1, 26, 21) == RED);
    CHECK(pixel_at(1, 14, 14) == GREEN && pixel_at(1, 27, 21) == GREEN);
    CHECK(pixel_at(1, 15, 13) == GREEN && pixel_at(1, 15, 22) == GREEN);
    // The same surface with another picture is drawn again.
    surface_fill(a, 9, 0xFFABCDEFu);
    CHECK(cursor_set(a, cursor) == WS_OK);
    picture_check();
    CHECK(pixel_at(1, 15, 14) == 0xFFABCDEFu);
    // Removed, it is still shown.
    CHECK(surface_remove(a, 9) == WS_OK && surface_held(a, 9));
    pointer(21, 20);
    picture_check();
    CHECK(pixel_at(1, 27, 21) == 0xFFABCDEFu);
    CHECK(cursor_set(a, cursor) == WS_ERR_NOT_FOUND);
    // A click that activates another client brings that one's cursor.
    pointer(40, 20);
    button(0, true);
    button(0, false);
    CHECK(M.active == b->id);
    picture_check();
    CHECK(pixel_at(1, 40, 20) == 0xFF000000u && pixel_at(1, 35, 14) == BLUE);
    CHECK(cursor_set(b, (struct ws_cursor){.shape = WS_CURSOR_HIDDEN}) == WS_OK);
    picture_check();
    CHECK(pixel_at(1, 40, 20) == BLUE);
    CHECK(ask_status(a, activate(true)) == WS_OK);
    picture_check();
    CHECK(pixel_at(1, 35, 14) == 0xFFABCDEFu);
    CHECK(cursor_set(a, (struct ws_cursor){.shape = WS_CURSOR_ARROW}) == WS_OK);
    CHECK(!surface_held(a, 9));
    picture_check();
    CHECK(pixel_at(1, 40, 20) == 0xFF000000u);

    // What is refused.
    CHECK(surface_new(a, 9, 24, 16, 96) == WS_OK);
    static const struct {
        struct ws_cursor cursor;
        enum ws_status status;
    } bad[] = {
        {{WS_CURSOR_SURFACE, 8, 1, 0, 0}, WS_ERR_NOT_FOUND},
        {{WS_CURSOR_SURFACE, 0, 1, 0, 0}, WS_ERR_NOT_FOUND},
        {{WS_CURSOR_SURFACE, 9, 0, 0, 0}, WS_ERR_INVALID},
        {{WS_CURSOR_SURFACE, 9, 3, 0, 0}, WS_ERR_INVALID}, // 16 is not three times anything
        {{WS_CURSOR_SURFACE, 9, 5, 0, 0}, WS_ERR_INVALID},
        {{WS_CURSOR_SURFACE, 9, 2, 12, 0}, WS_ERR_INVALID},
        {{WS_CURSOR_SURFACE, 9, 2, 0, 8}, WS_ERR_INVALID},
        {{WS_CURSOR_SURFACE, 9, 2, -1, 0}, WS_ERR_INVALID},
        {{WS_CURSOR_SURFACE, 9, 2, INT32_MIN, 0}, WS_ERR_INVALID},
        {{WS_CURSOR_SURFACE, 9, 2, 0, INT32_MIN}, WS_ERR_INVALID},
        {{WS_CURSOR_SURFACE, 9, 2, INT32_MAX, INT32_MAX}, WS_ERR_INVALID},
    };
    for (size_t i = 0; i < sizeof bad / sizeof bad[0]; i++)
        CHECK(cursor_set(a, bad[i].cursor) == bad[i].status);
    CHECK(surface_new(a, 10, 257, 1, 1028) == WS_OK && surface_new(a, 11, 1, 514, 4) == WS_OK);
    CHECK(surface_new(a, 12, 256, 256, 1024) == WS_OK);
    CHECK(cursor_set(a, (struct ws_cursor){WS_CURSOR_SURFACE, 10, 1, 0, 0}) == WS_ERR_INVALID);
    CHECK(cursor_set(a, (struct ws_cursor){WS_CURSOR_SURFACE, 11, 1, 0, 0}) == WS_ERR_INVALID);
    surface_fill(a, 12, RED);
    CHECK(cursor_set(a, (struct ws_cursor){WS_CURSOR_SURFACE, 12, 1, 255, 255}) == WS_OK);
    picture_check();
    CHECK(pixel_at(1, 40, 20) == RED && pixel_at(1, 41, 20) == BLUE);
    // The client's end takes its cursor with it.
    peer_disconnect(a);
    picture_check();
    CHECK(pixel_at(1, 40, 20) != RED);
    // Places no display has.
    pointer(1e300, -1e300);
    picture_check();
    pointer(-1e300, 1e300);
    picture_check();
    machine_stop();
}

// Findings 18, 19 and 36.
static void t_input(void)
{
    machine_start(EPOCH);
    struct peer *a = peer_ready(110);
    struct peer *b = peer_ready(111);
    ws_window_id under = window_shown(a, 1, (struct ws_rect){0, 0, 40, 40}, RED);
    pointer(10, 10);
    event(a, WS_EVENT_MOUSE_ENTERED, under);
    event(a, WS_EVENT_MOUSE_MOVED, under);
    // A window that comes under a pointer that stands still.
    M.now += 1000;
    ws_window_id over = window_shown(b, 1, (struct ws_rect){5, 5, 20, 20}, BLUE);
    CHECK(event(a, WS_EVENT_MOUSE_EXITED, under).time_ns == M.now);
    event(b, WS_EVENT_MOUSE_ENTERED, over);
    // And one that moves, ignores the mouse, or goes away.
    struct ws_op op = op_bounds(over, 11, 5, 20, 20);
    CHECK(commit_ok(b, &op, 1) == WS_OK);
    event(b, WS_EVENT_MOUSE_EXITED, over);
    event(a, WS_EVENT_MOUSE_ENTERED, under);
    op = op_bounds(over, 5, 5, 20, 20);
    CHECK(commit_ok(b, &op, 1) == WS_OK);
    op = op_flags(over, WS_WINDOW_IGNORES_MOUSE);
    CHECK(commit_ok(b, &op, 1) == WS_OK);
    op = op_flags(over, 0);
    CHECK(commit_ok(b, &op, 1) == WS_OK);
    mail_drop();
    button(0, true);
    event(b, WS_EVENT_APP_ACTIVATED, 0);
    event(b, WS_EVENT_MOUSE_DOWN, over);
    CHECK(ask_status(b, with_window(WS_MSG_SET_KEY_WINDOW, over)) == WS_OK);
    CHECK(ask_status(b, with_window(WS_MSG_SET_KEY_WINDOW, under)) == WS_ERR_NOT_OWNER);
    CHECK(ask_status(b, with_window(WS_MSG_SET_KEY_WINDOW, 1)) == WS_ERR_NOT_FOUND);
    struct ws_input key = {.type = WS_INPUT_KEY, .time_ns = M.now, .key_code = 12, .down = 1};
    CHECK(ws_server_input(M.server, &key) == WS_OK);
    event(b, WS_EVENT_KEY_DOWN, over);
    struct ws_input shift = {.type = WS_INPUT_MODIFIERS, .time_ns = M.now, .key_code = 56};
    shift.modifiers = WS_MOD_SHIFT;
    CHECK(ws_server_input(M.server, &shift) == WS_OK);
    struct ws_event flags = event(b, WS_EVENT_FLAGS_CHANGED, over);
    CHECK(flags.modifiers == WS_MOD_SHIFT && flags.key_code == 56);
    // It is destroyed with the button held: the up it was promised still comes, with its number,
    // and keys go to no window.
    op = op_destroy(over);
    CHECK(commit_ok(b, &op, 1) == WS_OK);
    CHECK(ws_server_input(M.server, &shift) == WS_OK);
    event(b, WS_EVENT_FLAGS_CHANGED, 0);
    button(0, false);
    event(b, WS_EVENT_MOUSE_UP, over);
    event(a, WS_EVENT_MOUSE_ENTERED, under);
    CHECK(mail_count(a, 0) == 0);
    // A bad one does nothing.
    struct ws_input bad = {.type = 99};
    CHECK(ws_server_input(M.server, &bad) == WS_ERR_INVALID);
    bad = (struct ws_input){.type = WS_INPUT_POINTER, .x = (double)NAN};
    CHECK(ws_server_input(M.server, &bad) == WS_ERR_INVALID);
    picture_check();
    machine_stop();
}

// Finding 36: who is next.
static void t_activation(void)
{
    machine_start(EPOCH);
    struct peer *a = peer_ready(120);
    struct peer *b = peer_ready(121);
    struct peer *c = peer_ready(122);
    ws_window_id high = window_shown(c, 1, (struct ws_rect){0, 0, 8, 8}, RED);
    window_shown(b, 1, (struct ws_rect){0, 0, 8, 8}, RED);
    window_shown(a, 1, (struct ws_rect){0, 0, 8, 8}, RED);
    struct ws_op op = op_level(high, 3);
    CHECK(commit_ok(c, &op, 1) == WS_OK);
    mail_drop();
    CHECK(ask_status(b, activate(false)) == WS_OK); // is not active
    CHECK(M.active == 0);
    CHECK(ask_status(a, activate(true)) == WS_OK);
    event(a, WS_EVENT_APP_ACTIVATED, 0);
    CHECK(ask_status(b, activate(false)) == WS_OK);
    CHECK(M.active == a->id);
    // a gives it up: b is the front one at level 0, not c, and not a itself.
    CHECK(ask_status(a, activate(false)) == WS_OK);
    event(a, WS_EVENT_APP_DEACTIVATED, 0);
    event(b, WS_EVENT_APP_ACTIVATED, 0);
    peer_disconnect(b);
    event(a, WS_EVENT_APP_ACTIVATED, 0);
    op = op_level(high, 0);
    CHECK(commit_ok(c, &op, 1) == WS_OK);
    peer_disconnect(a);
    event(c, WS_EVENT_APP_ACTIVATED, 0);
    CHECK(ask_status(c, activate(false)) == WS_OK);
    event(c, WS_EVENT_APP_DEACTIVATED, 0);
    CHECK(M.active == 0);
    machine_stop();
}

// Finding 35: flags, windows without contents, shadows, buffers of every age.
static void t_drawing(void)
{
    machine_start(EPOCH);
    struct ws_display big = display(1, 0, 0, 200, 160, 1, 60000);
    machine_displays(&big, 1, WS_OK);
    struct peer *a = peer_ready(130);
    pointer(199, 159);
    // A picture that is half clear shows what is below, unless the window says it is opaque.
    window_shown(a, 1, (struct ws_rect){0, 0, 100, 100}, GREEN);
    ws_window_id window = window_shown(a, 2, (struct ws_rect){50, 50, 60, 60}, 0x80800000u);
    picture_check();
    CHECK(pixel_at(1, 80, 80) != 0xFF800000u);
    struct ws_op op = op_flags(window, WS_WINDOW_OPAQUE);
    CHECK(commit_ok(a, &op, 1) == WS_OK);
    picture_check();
    CHECK(pixel_at(1, 80, 80) == 0xFF800000u);
    // A shadow, but not around a window without contents.
    op = op_flags(window, WS_WINDOW_SHADOW);
    CHECK(commit_ok(a, &op, 1) == WS_OK);
    picture_check();
    CHECK(pixel_at(1, 80, 111) != BACKGROUND);
    op = op_surface(window, 0, 0, 0);
    CHECK(commit_ok(a, &op, 1) == WS_OK);
    picture_check();
    CHECK(pixel_at(1, 80, 111) == BACKGROUND && pixel_at(1, 80, 80) == GREEN);
    // A shadow of a window that is wholly covered itself reaches out from under the cover.
    ws_window_id low = window_shown(a, 3, (struct ws_rect){110, 60, 60, 60}, RED);
    ws_window_id cover = window_shown(a, 4, (struct ws_rect){108, 58, 64, 64}, BLUE);
    const struct ws_op ops[] = {op_flags(low, WS_WINDOW_SHADOW), op_flags(cover, WS_WINDOW_OPAQUE)};
    CHECK(commit_ok(a, ops, 2) == WS_OK);
    picture_check();
    CHECK(pixel_at(1, 140, 124) != BACKGROUND);

    // Only what changed is drawn (finding 12): the places of the last frames, or all of it when a
    // buffer's contents are lost or it is older than the server remembers, which is rare.
    op = op_order(cover, WS_PLACE_OUT, 0);
    CHECK(commit_ok(a, &op, 1) == WS_OK);
    op = op_order(low, WS_PLACE_OUT, 0);
    CHECK(commit_ok(a, &op, 1) == WS_OK);
    ws_window_id small = window_shown(a, 5, (struct ws_rect){0, 120, 10, 10}, RED);
    picture_check();
    int whole = 0;
    for (int32_t i = 1; i < 14; i++) {
        op = op_bounds(small, i * 10, 120, 10, 10);
        CHECK(commit_ok(a, &op, 1) == WS_OK);
        M.forget_buffers = i == 9;
        refresh();
        refresh();
        // The first ones still owe their buffers what happened before.
        CHECK(i < 5 || M.displays[0].last_area <= 500 || M.displays[0].last_area == 200 * 160);
        CHECK(i != 9 || M.displays[0].last_area == 200 * 160);
        whole += M.displays[0].last_area > 500;
        if (i % 3 == 0)
            picture_check();
    }
    CHECK(whole <= 5);
    M.forget_buffers = false;
    picture_check();
    machine_stop();
}

// ---- failures ----

static void pointer_try(double x, double y)
{
    struct ws_input input = {.type = WS_INPUT_POINTER, .time_ns = M.now, .x = x, .y = y};
    enum ws_status status = ws_server_input(M.server, &input);
    CHECK(status == WS_OK || (status == WS_ERR_NO_MEMORY && alloc_failed));
    if (status == WS_OK)
        pointer_note(x, y);
}

// A session that uses everything. Each step may meet a failed allocation; the clients then see a
// refusal or lose their connection, and the picture is right in the end.
static void session(void)
{
    struct peer *a = NULL;
    for (int i = 0; i < 3 && a == NULL; i++) {
        ws_client_id id;
        enum ws_status status = ws_server_connect(M.server, process(140), &id);
        CHECK(status == WS_OK || (status == WS_ERR_NO_MEMORY && alloc_failed));
        if (status != WS_OK)
            continue;
        a = &M.peers[M.peer_count++];
        *a = (struct peer){.id = id, .pid = 140, .room = -1};
    }
    if (a == NULL)
        return;
    CHECK(ask(a, hello(3, 3)).type == WS_MSG_WELCOME);
    ws_window_id windows[6] = {0};
    for (uint32_t i = 0; i < 6; i++) {
        struct ws_message created = ask(a, request(WS_MSG_CREATE_WINDOW));
        CHECK(created.type == WS_MSG_WINDOW_CREATED ||
              (created.u.reply.status == WS_ERR_NO_MEMORY && alloc_failed));
        windows[i] = created.type == WS_MSG_WINDOW_CREATED ? created.u.ticket.window : 0;
        enum ws_status added = surface_new(a, i + 1, 12, 12, 48);
        CHECK(added == WS_OK || (added == WS_ERR_NO_MEMORY && alloc_failed));
        CHECK(surface_held(a, i + 1) == (added == WS_OK));
        if (added == WS_OK)
            surface_fill(a, i + 1, 0xFF000000u + i * 0x203040u);
        if (windows[i] == 0 || added != WS_OK)
            continue;
        struct ws_op ops[] = {op_bounds(windows[i], (int32_t)i * 9, (int32_t)i * 5, 12, 12),
                              op_surface(windows[i], i + 1, 12, 12),
                              op_order(windows[i], WS_PLACE_ABOVE, 0),
                              op_flags(windows[i], i % 2 == 0 ? WS_WINDOW_OPAQUE : 0)};
        struct ws_message answer = commit(a, ops, 4);
        CHECK(answer.u.reply.status == WS_OK || (answer.u.reply.status == WS_ERR_NO_MEMORY &&
                                                 alloc_failed && answer.u.reply.value == 0));
        pointer_try((double)i * 9, (double)i * 6);
        if (i % 2 == 0)
            refresh();
    }
    list_windows(a, true);
    ask(a, request(WS_MSG_LIST_DISPLAYS));
    ask(a, activate(true));
    ask(a, with_window(WS_MSG_SET_KEY_WINDOW, windows[1]));
    if (surface_held(a, 2))
        cursor_set(a, (struct ws_cursor){WS_CURSOR_SURFACE, 2, 1, 3, 3});
    struct ws_input down = {.type = WS_INPUT_BUTTON, .time_ns = M.now, .down = 1};
    enum ws_status status = ws_server_input(M.server, &down);
    CHECK(status == WS_OK || (status == WS_ERR_NO_MEMORY && alloc_failed));
    down.down = 0;
    status = ws_server_input(M.server, &down);
    CHECK(status == WS_OK || (status == WS_ERR_NO_MEMORY && alloc_failed));
    struct ws_display two[2] = {display(1, 0, 0, 64, 48, 1, 60000),
                                display(2, 64, 0, 20, 48, 2, 60000)};
    status = machine_displays_try(two, 2);
    CHECK(status == WS_OK || (status == WS_ERR_NO_MEMORY && alloc_failed));
    refresh();
    if (windows[2] != 0) {
        struct ws_op op = op_destroy(windows[2]);
        commit(a, &op, 1);
    }
    refresh();
}

static void t_allocations(void)
{
    long n = 1;
    do {
        machine_start(EPOCH);
        M.witness = peer_ready(1);
        struct peer *other = peer_ready(141);
        window_shown(other, 1, (struct ws_rect){3, 3, 20, 20}, RED);
        alloc_failed = false;
        alloc_countdown = n;
        session();
        bool failed = alloc_failed;
        alloc_countdown = -1;
        picture_check();
        // The end of a client needs none either.
        alloc_failed = false;
        alloc_countdown = n % 7 + 1;
        for (size_t i = 0; i < M.peer_count; i++) {
            if (M.peers[i].pid == 140)
                peer_disconnect(&M.peers[i]);
        }
        alloc_countdown = -1;
        picture_check();
        machine_stop();
        n++;
        if (!failed)
            break;
    } while (n < 5000);
    CHECK(n > 100 && n < 5000);
    // And making a server.
    bool made = false;
    for (long i = 1; i < 100 && !made; i++) {
        struct ws_server_config config;
        struct ws_server_host host;
        M.epoch = 1;
        machine_config(&config, &host);
        alloc_failed = false;
        alloc_countdown = i;
        struct ws_server *server = ws_server_create(&config, &host);
        CHECK((server == NULL) == alloc_failed);
        made = server != NULL;
        alloc_countdown = -1;
        ws_server_destroy(server);
    }
    CHECK(made);
}

// Every one of many allocations fails: requests are refused one at a time, then the server says
// that it could not even answer.
static void t_no_memory(void)
{
    machine_start(EPOCH);
    struct peer *a = peer_ready(150);
    peer_reads(a, 0);
    struct ws_message query = with_window(WS_MSG_QUERY_WINDOW, 5);
    query.serial = 100;
    alloc_countdown = 1;
    CHECK(ask_raw(a, &query) == WS_OK);
    alloc_countdown = 1;
    query.serial = 101;
    CHECK(ask_raw(a, &query) == WS_ERR_NO_MEMORY);
    alloc_countdown = -1;
    peer_reads(a, -1);
    struct ws_message answer = {0};
    CHECK(mail_take(a, WS_MSG_REPLY, &answer) && answer.serial == 100);
    CHECK(mail_count(a, 0) == 0);
    machine_stop();
}

// Bytes that are no message, in every length.
static void t_garbage(void)
{
    machine_start(EPOCH);
    struct peer *a = peer_ready(160);
    uint32_t random = 12345;
    for (size_t length = 0; length < 300; length++) {
        uint8_t *bytes = __real_malloc(length + 1);
        if (bytes == NULL)
            abort();
        for (size_t i = 0; i < length; i++) {
            random = random * 1103515245 + 12345;
            bytes[i] = (uint8_t)(random >> 16);
        }
        CHECK(ws_server_receive(M.server, a->id, bytes, length, M.now) != WS_OK);
        free(bytes);
    }
    CHECK(mail_count(a, 0) == 0);
    window_shown(a, 1, (struct ws_rect){0, 0, 8, 8}, RED);
    picture_check();
    machine_stop();
}

// A window that cannot be made has moved the others in memory all the same.
static void t_no_memory_window(void)
{
    for (long k = 1; k < 9; k++) {
        for (int drawing = 0; drawing < 2; drawing++) {
            machine_start(EPOCH);
            struct peer *a = peer_ready(170);
            ws_window_id window = 0;
            for (uint32_t i = 0; i < 7; i++) {
                struct ws_rect bounds = {(int32_t)i * 4, 0, 20, 20};
                window = window_shown(a, i + 1, bounds, RED + i);
            }
            picture_check();
            // The commit leaves the scene no room, and the server knows its windows.
            struct ws_op op = op_bounds(window, 30, 5, 20, 20);
            CHECK(commit_ok(a, &op, 1) == WS_OK);
            alloc_failed = false;
            alloc_countdown = k;
            struct ws_message answer = ask(a, request(WS_MSG_CREATE_WINDOW));
            alloc_countdown = -1;
            CHECK(answer.type == WS_MSG_WINDOW_CREATED || alloc_failed);
            if (drawing != 0)
                pointer(3, 3);
            else
                CHECK(ask(a, request(WS_MSG_LIST_WINDOWS)).u.reply.value == 7);
            picture_check();
            machine_stop();
        }
    }
}

// The names of a display's frames go on when it changes, and its old frame pays no new commit.
static void t_frame_names(void)
{
    machine_start(EPOCH);
    struct ws_display slow = display(1, 0, 0, 64, 48, 1, 30000);
    struct ws_display quick = display(1, 0, 0, 64, 48, 1, 240000);
    machine_displays(&slow, 1, WS_OK);
    struct peer *a = peer_ready(171);
    ws_window_id window = window_shown(a, 1, (struct ws_rect){20, 0, 20, 20}, RED);
    picture_check();
    struct ws_op op = op_alpha(window, 0.5f);
    CHECK(commit_ok(a, &op, 1) == WS_OK);
    M.now = ws_server_wake_time(M.server);
    CHECK(ws_server_compose(M.server, M.now) == WS_OK);
    uint64_t old_frame = M.displays[0].last_vsync;
    CHECK(old_frame > M.now);
    machine_displays(&quick, 1, WS_OK);
    mail_drop();
    op = op_alpha(window, 0.6f);
    CHECK(commit_ok(a, &op, 1) == WS_OK);
    for (int i = 0; i < 20 && M.displays[0].frame_count == 0; i++) {
        M.now = ws_server_wake_time(M.server);
        CHECK(ws_server_compose(M.server, M.now) == WS_OK);
    }
    CHECK(M.displays[0].frame_count == 1 && M.displays[0].last_vsync > old_frame);
    ws_server_vsync(M.server, 1, M.now, old_frame);
    CHECK(mail_count(a, WS_MSG_PRESENTED) == 0);
    picture_check();
    CHECK(mail_count(a, WS_MSG_PRESENTED) == 2); // the commit in the old frame waited too

    // Seen on the second display only, which then becomes the main one.
    struct ws_display two[2] = {display(1, 0, 0, 64, 48, 1, 60000),
                                display(2, 0, 0, 128, 48, 1, 60000)};
    struct ws_display swapped[2] = {two[1], two[0]};
    machine_displays(two, 2, WS_OK);
    op = op_bounds(window, 90, 0, 20, 20);
    CHECK(commit_ok(a, &op, 1) == WS_OK);
    picture_check();
    mail_drop();
    op = op_bounds(window, 100, 0, 20, 20);
    CHECK(commit_ok(a, &op, 1) == WS_OK);
    machine_displays(swapped, 2, WS_OK);
    M.now += 1000;
    ws_server_vsync(M.server, 2, M.now, 0);
    CHECK(mail_count(a, WS_MSG_PRESENTED) == 0);
    picture_check();
    CHECK(mail_count(a, WS_MSG_PRESENTED) == 1);
    machine_stop();
}

// What had no memory is made good by the next input, also by one that is refused.
static void t_input_refused(void)
{
    int late = 0;
    for (long k = 1; k < 60; k++) {
        machine_start(EPOCH);
        pointer(10, 10);
        struct peer *a = peer_ready(172);
        CHECK(surface_new(a, 1, 20, 20, 80) == WS_OK);
        ws_window_id window = window_new(a, NULL);
        struct ws_op ops[3] = {op_bounds(window, 0, 0, 20, 20), op_surface(window, 1, 20, 20),
                               op_order(window, WS_PLACE_ABOVE, 0)};
        alloc_countdown = k;
        struct ws_message answer = commit(a, ops, 3);
        alloc_countdown = -1;
        if (answer.u.reply.status == WS_OK && mail_count(a, WS_MSG_EVENT) == 0) {
            late++;
            struct ws_input wrong = {.type = 99, .time_ns = M.now};
            CHECK(ws_server_input(M.server, &wrong) == WS_ERR_INVALID);
            CHECK(mail_count(a, WS_MSG_EVENT) == 1);
        }
        machine_stop();
    }
    CHECK(late > 0);
}

// ADR-595: no program makes the server draw glass without end, and none pays for another.
static void t_glass(void)
{
    machine_start(EPOCH);
    struct peer *a = peer_ready(173);
    struct peer *second = peer_ready(173);
    struct peer *b = peer_ready(174);
    struct ws_rect all = {0, 0, 64, 48};
    static ws_window_id glass[40];
    ws_window_id behind = window_shown(b, 1, all, 0x80000080u);
    CHECK(surface_new(a, 1, 64, 48, 256) == WS_OK && surface_new(second, 1, 64, 48, 256) == WS_OK);
    surface_fill(a, 1, 0x01010101u);
    surface_fill(second, 1, 0x01010101u);
    for (int i = 0; i < 40; i++) {
        struct peer *owner = i % 2 == 0 ? a : second;
        glass[i] = window_new(owner, NULL);
        struct ws_op ops[3] = {op_bounds(glass[i], 0, 0, 64, 48), op_surface(glass[i], 1, 64, 48),
                               op_order(glass[i], WS_PLACE_ABOVE, 0)};
        CHECK(commit_ok(owner, ops, 3) == WS_OK);
    }
    picture_check();
    // Sixteen layers of 1 over the half blue of the other program's window and the background.
    uint32_t red = 0x20 * 127 / 255 + 16;
    uint32_t shown = pixel_at(1, 60, 40) >> 16 & 0xFF;
    CHECK(shown + 4 >= red && shown <= red + 2);

    // One goes from the front: another comes in at the back, also far from the damage.
    struct ws_op op = op_bounds(glass[39], 0, 0, 5, 5);
    CHECK(commit_ok(second, &op, 1) == WS_OK);
    picture_check();
    op = op_bounds(glass[39], 0, 0, 64, 48);
    CHECK(commit_ok(second, &op, 1) == WS_OK);
    picture_check();
    // Without any left out the last whole frame has been.
    for (int i = 0; i < 30; i++) {
        op = op_order(glass[i], WS_PLACE_OUT, 0);
        CHECK(commit_ok(i % 2 == 0 ? a : second, &op, 1) == WS_OK);
        refresh();
    }
    picture_check();
    for (int i = 0; i < 4; i++) {
        op = op_surface(behind, 1, 64, 48);
        op.u.contents.damage = (struct ws_rect){0, 0, 4, 4};
        CHECK(commit_ok(b, &op, 1) == WS_OK);
        picture_check();
    }
    CHECK(M.displays[0].last_area < 64 * 48);
    machine_stop();
}

// What counts against the share and what does not (ADR-595).
static void t_glass_share(void)
{
    enum { MANY = 64 };
    machine_start(EPOCH);
    struct ws_display wide = display(1, 0, 0, 400, 300, 1, 60000);
    M.buffers_in_turn = true;
    machine_displays(&wide, 1, WS_OK);
    struct peer *a = peer_ready(175);
    struct peer *b = peer_ready(176);
    const struct ws_rect all = wide.bounds;
    ws_window_id back = window_shown(a, 1, (struct ws_rect){0, 0, 390, 300}, 0x80008000u);
    static ws_window_id nothing[MANY];
    for (uint32_t i = 0; i < MANY; i++) {
        nothing[i] = window_shown(a, 2 + i, all, 0x80800000u);
        struct ws_op ops[2] = {op_alpha(nothing[i], 0), op_flags(nothing[i], WS_WINDOW_SHADOW)};
        CHECK(commit_ok(a, ops, 2) == WS_OK);
    }
    // Windows with alpha 0 are not drawn and take no room.
    picture_check();
    CHECK((pixel_at(1, 200, 150) >> 8 & 0xFF) >= 0x80);

    // Room for the contents of an opaque window and not for its shadow: only that is left out.
    for (uint32_t i = 0; i < 16; i++) {
        struct ws_op ops[2] = {op_alpha(nothing[i], 0.1f), op_flags(nothing[i], 0)};
        CHECK(commit_ok(a, ops, 2) == WS_OK);
    }
    struct ws_op ops[2] = {op_flags(back, WS_WINDOW_OPAQUE | WS_WINDOW_SHADOW),
                           op_bounds(back, 100, 100, 100, 100)};
    CHECK(commit_ok(a, ops, 2) == WS_OK);
    picture_check();
    CHECK(pixel_at(1, 150, 150) != pixel_at(1, 300, 50));
    CHECK(pixel_at(1, 150, 202) == pixel_at(1, 300, 50));

    // The same windows are left out: only what changed is drawn again.
    for (int i = 0; i < 8; i++)
        refresh();
    for (int i = 0; i < 20; i++) {
        pointer(10 + i, 200);
        refresh();
        if (i >= 8)
            CHECK(M.displays[0].last_area > 0 && M.displays[0].last_area < 2000);
    }
    picture_check();
    ws_window_id small = window_shown(b, 1, (struct ws_rect){300, 200, 10, 10}, RED);
    for (int i = 0; i < 8; i++)
        refresh();
    struct ws_op op = op_surface(small, 1, 10, 10);
    op.u.contents.damage = (struct ws_rect){0, 0, 10, 10};
    for (int i = 0; i < 4; i++) {
        CHECK(commit_ok(b, &op, 1) == WS_OK);
        refresh();
    }
    CHECK(M.displays[0].last_area == 100);
    // One that gives room back brings the shadow, far from its own place and nowhere else.
    op = op_bounds(nothing[0], 0, 0, 390, 10);
    CHECK(commit_ok(a, &op, 1) == WS_OK);
    picture_check();
    CHECK(pixel_at(1, 150, 202) != pixel_at(1, 300, 50));
    op = op_bounds(nothing[0], 0, 0, 400, 300);
    CHECK(commit_ok(a, &op, 1) == WS_OK);
    picture_check();
    // The same without memory, or a buffer, in between.
    op = op_bounds(nothing[0], 0, 0, 390, 10);
    CHECK(commit_ok(a, &op, 1) == WS_OK);
    M.buffers_busy = 2;
    refresh();
    picture_check();
    machine_stop();
}

// What is left out changes far from what the program changed, and on one display only.
static void t_glass_far(void)
{
    enum { HALVES = 25 };
    machine_start(EPOCH);
    M.buffers_in_turn = true;
    const struct ws_display two[2] = {display(1, 0, 0, 400, 300, 1, 60000),
                                      display(2, 400, 0, 400, 300, 1, 60000)};
    machine_displays(two, 2, WS_OK);
    struct peer *a = peer_ready(179);
    // On both displays; behind it one of which contents or shadow alone would have room.
    ws_window_id opaque = window_shown(a, 1, (struct ws_rect){240, 215, 100, 60}, BLUE);
    window_shown(a, 2, (struct ws_rect){350, 200, 100, 80}, 0x80800000u);
    ws_window_id large = window_shown(a, 3, (struct ws_rect){210, 5, 185, 185}, 0x80008000u);
    struct ws_op ops[2] = {op_flags(opaque, WS_WINDOW_OPAQUE | WS_WINDOW_SHADOW),
                           op_flags(large, WS_WINDOW_SHADOW)};
    CHECK(commit_ok(a, ops, 2) == WS_OK);
    picture_check();
    uint32_t with[3] = {pixel_at(1, 290, 277), pixel_at(1, 370, 240), pixel_at(1, 300, 100)};
    const uint32_t beside = pixel_at(2, 420, 240);

    // The left half 25 times, and what leaves room for the shadow of `large` but not for it.
    ws_window_id half = 0;
    for (uint32_t i = 0; i < HALVES; i++)
        half = window_shown(a, 10 + i, (struct ws_rect){0, 0, 200, 300}, 0x01010101u);
    ws_window_id rest = window_shown(a, 50, (struct ws_rect){0, 0, 200, 230}, 0x01010101u);
    struct ws_op less = op_bounds(rest, 0, 0, 200, 100);
    CHECK(commit_ok(a, &less, 1) == WS_OK);
    picture_check();
    CHECK(pixel_at(1, 300, 100) != with[2] && pixel_at(1, 203, 100) == pixel_at(1, 300, 100));
    for (int i = 0; i < 4; i++) {
        // No room at all, then all of it.
        struct ws_op op = op_bounds(rest, 0, 0, 200, 230);
        CHECK(commit_ok(a, &op, 1) == WS_OK);
        picture_check();
        CHECK(pixel_at(1, 290, 277) != with[0] && pixel_at(1, 370, 240) != with[1]);
        CHECK(pixel_at(2, 420, 240) == beside);
        ops[0] = op_bounds(rest, 0, 0, 1, 1);
        ops[1] = op_bounds(half, 0, 0, i % 2 == 0 ? 1 : 200, 1);
        if (i == 2)
            M.buffers_busy = 1;
        CHECK(commit_ok(a, ops, 2) == WS_OK);
        picture_check();
        CHECK(pixel_at(1, 290, 277) == with[0] && pixel_at(1, 370, 240) == with[1]);
        CHECK(pixel_at(1, 300, 100) == with[2] && pixel_at(2, 420, 240) == beside);
        op = op_bounds(half, 0, 0, 200, 300);
        CHECK(commit_ok(a, &op, 1) == WS_OK);
    }
    // While it stays so, both displays draw no more than what the pointer between them touches.
    ops[0] = op_bounds(rest, 0, 0, 200, 230);
    CHECK(commit_ok(a, ops, 1) == WS_OK);
    for (int i = 0; i < 16; i++) {
        pointer(393 + i % 4, 240);
        refresh();
    }
    CHECK(M.displays[0].last_area > 0 && M.displays[0].last_area < 1000);
    CHECK(M.displays[1].last_area > 0 && M.displays[1].last_area < 1000);
    picture_check();
    machine_stop();
}

// Many narrow windows of a large picture: the memory they read counts, not only what they fill.
static void t_glass_memory(void)
{
    enum { MANY = 200 };
    machine_start(EPOCH);
    struct ws_display wide = display(1, 0, 0, 400, 300, 1, 60000);
    machine_displays(&wide, 1, WS_OK);
    struct peer *a = peer_ready(180);
    CHECK(surface_new(a, 1, 4096, 2048, 4096 * 4) == WS_OK);
    surface_fill(a, 1, 0x01010101u);
    for (int i = 0; i < MANY; i++) {
        ws_window_id id = window_new(a, NULL);
        struct ws_op ops[3] = {op_bounds(id, 100, -i * 2, 32, 1000), op_surface(id, 1, 4096, 2048),
                               op_order(id, WS_PLACE_ABOVE, 0)};
        CHECK(commit_ok(a, ops, 3) == WS_OK);
        if (i % 50 == 0)
            refresh();
    }
    picture_check();
    // By area all of them had room. By what they cost, 16 * (32 + 400 + 224 + 16 * 26) for a row
    // and 32 + 2 * 32 + 224 + 16 * 32 for one of theirs, 20 do.
    uint32_t red = pixel_at(1, 110, 100) >> 16 & 0xFF;
    uint32_t bare = pixel_at(1, 200, 100) >> 16 & 0xFF;
    CHECK(red < bare + 21 && red > bare + 10);
    machine_stop();
}

// A frame that cannot find what is seen is made later, and not with something missing.
static void t_no_memory_cover(void)
{
    enum { MANY = 40 };
    machine_start(EPOCH);
    struct peer *a = peer_ready(181);
    const struct ws_rect all = {0, 0, 64, 48};
    window_shown(a, 1, all, 0x80008000u); // seen, but for what is in front of it
    ws_window_id wall = window_shown(a, 2, (struct ws_rect){32, 0, 32, 48}, BLUE);
    struct ws_op op = op_flags(wall, WS_WINDOW_OPAQUE);
    CHECK(commit_ok(a, &op, 1) == WS_OK);
    for (uint32_t i = 0; i < MANY; i++) { // all hidden
        ws_window_id id = window_shown(a, 3 + i, (struct ws_rect){33, 1, 30, 46}, 0x80800000u);
        op = op_order(id, WS_PLACE_BELOW, wall);
        CHECK(commit_ok(a, &op, 1) == WS_OK);
    }
    picture_check();
    uint32_t right = pixel_at(1, 10, 40);
    for (long at = 1; at <= 12; at++) {
        op = op_alpha(wall, at % 2 == 0 ? 1 : 0.999f);
        CHECK(commit_ok(a, &op, 1) == WS_OK);
        op = op_alpha(wall, 1);
        CHECK(commit_ok(a, &op, 1) == WS_OK);
        alloc_countdown = at;
        refresh();
        alloc_countdown = -1;
        CHECK(pixel_at(1, 10, 40) == right);
        refresh();
        refresh();
        picture_check();
        CHECK(pixel_at(1, 10, 40) == right);
    }
    // The wall goes, and what it hid is seen, also when the frame that finds it fails at first.
    for (long at = 1; at <= 12; at++) {
        op = op_bounds(wall, at % 2 == 0 ? 32 : 48, 0, 32, 48);
        CHECK(commit_ok(a, &op, 1) == WS_OK);
        alloc_countdown = at;
        refresh();
        alloc_countdown = -1;
        refresh();
        refresh();
        picture_check();
    }
    machine_stop();
}

static int during_calls;
static struct peer *during_peer;

// What a host must not do then. Nothing of it may happen.
static void during_forbidden(void)
{
    ws_client_id id = 0;
    CHECK(ws_server_connect(M.server, process(7), &id) == WS_ERR_INVALID && id == 0);
    ws_server_disconnect(M.server, during_peer->id, M.now);
    CHECK(ws_server_set_displays(M.server, NULL, 0, M.now) == WS_ERR_INVALID);
    CHECK(ws_server_compose(M.server, M.now) == WS_ERR_INVALID);
    uint8_t bytes[4] = {0};
    CHECK(ws_server_receive(M.server, during_peer->id, bytes, sizeof bytes, M.now) ==
          WS_ERR_INVALID);
    size_t letters = M.mail_count;
    long room = during_peer->room;
    peer_reads(during_peer, 9); // calls ws_server_writable
    CHECK(M.mail_count == letters);
    during_peer->room = room;
    during_peer->full = room == 0;
    uint64_t wake = ws_server_wake_time(M.server);
    ws_server_vsync(M.server, 1, M.now + 1000000000, UINT64_MAX);
    CHECK(ws_server_wake_time(M.server) == wake);
    ws_server_destroy(M.server);
    during_calls++;
}

static void during_input(void)
{
    during_calls++;
    pointer(100 + during_calls * 20, 300);
    if (during_calls == 3)
        button(0, true);
}

// The host may bring inputs while a frame is drawn; they are answered at once and the frame after
// it shows them.
static void t_during_frame(void)
{
    machine_start(EPOCH);
    struct ws_display wide = display(1, 0, 0, 1500, 1000, 1, 60000);
    machine_displays(&wide, 1, WS_OK);
    struct peer *a = peer_ready(177);
    struct peer *b = peer_ready(178);
    for (uint32_t i = 0; i < 6; i++)
        window_shown(a, 1 + i, wide.bounds, 0x20102030u);
    ws_window_id front = window_shown(b, 1, (struct ws_rect){50, 250, 900, 100}, GREEN);
    pointer(5, 5);
    picture_check();
    mail_drop();
    M.during = during_input;
    during_calls = 0;
    struct ws_op op = op_level(front, 1);
    CHECK(commit_ok(b, &op, 1) == WS_OK);
    M.forget_buffers = true;
    refresh();
    CHECK(during_calls >= 5);
    CHECK(mail_count(b, WS_MSG_EVENT) >= 3);
    CHECK(pixel_at(1, 5, 5) == 0xFF000000u); // the frame shows the pointer where it was
    event(b, WS_EVENT_MOUSE_ENTERED, front);
    M.during = during_forbidden;
    during_calls = 0;
    during_peer = a;
    peer_reads(a, 0);
    CHECK(ask(a, request(WS_MSG_LIST_WINDOWS)).type == 0); // the answer waits
    op = op_level(front, 2);
    CHECK(commit_ok(b, &op, 1) == WS_OK);
    refresh();
    CHECK(during_calls >= 5);
    during_calls = 5;
    size_t letters = M.mail_count;
    peer_reads(a, -1);
    CHECK(M.mail_count > letters);
    CHECK(commit_ok(a, NULL, 0) == WS_OK); // it is still there
    pointer(100 + during_calls * 20, 300);
    M.during = NULL;
    M.forget_buffers = false;
    refresh(); // and the next one where it is, without anything else happening
    CHECK(pixel_at(1, 100 + during_calls * 20, 300) == 0xFF000000u);
    picture_check();
    // Only while a frame is made: there is none without a display.
    during_calls = 0;
    M.during = during_input;
    machine_displays(NULL, 0, WS_OK);
    CHECK(during_calls == 0);
    M.during = NULL;
    machine_stop();
}

int main(void)
{
    static void (*const tests[])(void) = {
        t_create,       t_hello,
        t_claims,       t_connections,
        t_user_limits,  t_program_versions,
        t_window_limit, t_lists,
        t_displays,     t_surfaces,
        t_release,      t_release_waiting,
        t_presented,    t_slow_clients,
        t_cursor,       t_presented_displays,
        t_visibility,   t_input,
        t_activation,   t_drawing,
        t_allocations,  t_no_memory,
        t_garbage,      t_no_memory_window,
        t_frame_names,  t_input_refused,
        t_glass,        t_glass_share,
        t_during_frame, t_glass_far,
        t_glass_memory, t_no_memory_cover,
    };
    for (size_t i = 0; i < sizeof tests / sizeof tests[0]; i++)
        tests[i]();
    printf("skylight_server: %lu checks, %lu failed\n", checks, failures);
    return failures == 0 ? 0 : 1;
}
