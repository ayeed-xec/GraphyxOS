// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// How long the server takes for one message at its limits, without sanitizers. The times are
// printed; a run fails only when one is ten times over what Docs/design/WINDOWSERVER.md allows, so
// that a slow machine does not fail it and work that grows with the square of something does.

#include <time.h>

#include "machine.h"
#include "ws_scene.h"

static double now_ms(void)
{
    struct timespec t;
    timespec_get(&t, TIME_UTC);
    return (double)t.tv_sec * 1e3 + (double)t.tv_nsec / 1e6;
}

static double started;

static void begin(void)
{
    started = now_ms();
}

// `count` messages took the time since begin.
static void end(const char *what, int count, double allowed_ms)
{
    double each = (now_ms() - started) / count;
    printf("skylight_server bench: %-58s %9.4f ms (allowed %.2f)\n", what, each, allowed_ms);
    CHECK(each <= allowed_ms * 10);
}

int main(void)
{
    machine_start(EPOCH);
    struct ws_display big = {1, {0, 0, 1920, 1080}, 1, 60000};
    machine_displays(&big, 1, WS_OK);

    // A usual desktop: 60 windows of three programs.
    struct peer *peers[3] = {peer_ready(10), peer_ready(11), peer_ready(12)};
    ws_window_id window = 0;
    for (uint32_t i = 0; i < 60; i++) {
        struct ws_rect bounds = {(int32_t)(i * 37 % 1100), (int32_t)(i * 23 % 500), 800, 500};
        window = window_shown(peers[i % 3], i + 1, bounds, 0xFF000000u + i * 0x30201u);
        struct ws_op op = op_flags(window, WS_WINDOW_OPAQUE | WS_WINDOW_SHADOW);
        CHECK(commit_ok(peers[i % 3], &op, 1) == WS_OK);
    }
    picture_check();
    mail_drop();
    struct ws_op op = op_surface(window, 60, 800, 500);
    op.u.contents.damage = (struct ws_rect){10, 10, 100, 20};
    begin();
    for (int i = 0; i < 1000; i++)
        CHECK(commit_ok(peers[2], &op, 1) == WS_OK);
    end("commit of new contents, 60 windows", 1000, 0.05);
    refresh();
    refresh();
    begin();
    for (int i = 0; i < 200; i++) {
        op = op_bounds(window, 100 + i, 100, 800, 500);
        CHECK(commit_ok(peers[2], &op, 1) == WS_OK);
        refresh();
        mail_drop();
    }
    end("a window of 800 by 500 dragged, commit and frame", 200, 4);
    begin();
    for (int i = 0; i < 10000; i++)
        pointer(i % 1900, i % 1000);
    end("one pointer input, 60 windows", 10000, 0.05);
    mail_drop();

    // One program at every limit: 4096 windows on screen, 12288 surfaces.
    struct peer *all = peer_ready(20);
    static ws_window_id many[4096];
    static struct ws_op ops[WS_WIRE_MAX_OPS];
    begin();
    for (uint32_t i = 0; i < 4096; i++)
        many[i] = window_new(all, NULL);
    end("CREATE_WINDOW, up to 4096", 4096, 0.05);
    mail_drop();
    begin();
    for (uint32_t i = 0; i < WS_SURFACES_MAX; i++) {
        CHECK(surface_new(all, i + 1, 4, 4, 16) == WS_OK);
        if (i % 512 == 0)
            mail_drop();
    }
    end("ADD_SURFACE, up to 12288", (int)WS_SURFACES_MAX, 0.05);
    begin();
    for (uint32_t i = 0; i < 4096; i += 256) {
        for (uint32_t k = 0; k < 256; k++) {
            int32_t n = (int32_t)(i + k);
            ops[4 * k] = op_bounds(many[n], n % 1900, n % 1000, 40, 40);
            ops[4 * k + 1] = op_surface(many[n], (uint32_t)n + 1, 4, 4);
            ops[4 * k + 2] = op_order(many[n], WS_PLACE_ABOVE, 0);
            ops[4 * k + 3] = op_flags(many[n], WS_WINDOW_SHADOW);
        }
        CHECK(commit_ok(all, ops, 1024) == WS_OK);
    }
    end("commit of 1024 ops that shows 256 windows, up to 4096", 16, 50);
    begin();
    for (int i = 0; i < 50; i++)
        CHECK(commit_ok(all, NULL, 0) == WS_OK);
    end("empty commit, 4096 windows, 12288 surfaces", 50, 2);
    for (uint32_t i = 0; i < 1024; i++)
        ops[i] = op_surface(many[i], 5000 + i, 4, 4);
    begin();
    CHECK(commit_ok(all, ops, 1024) == WS_OK);
    end("commit that gives 1024 windows another surface", 1, 50);
    for (uint32_t i = 0; i < 1024; i++)
        ops[i] =
            op_order(many[i * 3], i % 2 == 0 ? WS_PLACE_BELOW : WS_PLACE_ABOVE, many[4095 - i]);
    begin();
    CHECK(commit_ok(all, ops, 1024) == WS_OK);
    end("commit that orders 1024 of 4096 windows", 1, 50);
    refresh();
    M.now += REFRESH_NS;
    op = op_flags(many[5], WS_WINDOW_OPAQUE);
    CHECK(commit_ok(all, &op, 1) == WS_OK);
    begin();
    refresh();
    end("a frame of 4096 small windows with shadows", 1, 100);
    mail_drop();
    struct ws_message list = request(WS_MSG_LIST_WINDOWS);
    list.u.list.all = 1;
    begin();
    CHECK(ask(all, list).u.reply.value == 4156);
    end("LIST_WINDOWS of 4156", 1, 20);
    mail_drop();
    for (uint32_t i = 0; i < 1024; i++)
        ops[i] = op_destroy(many[i]);
    begin();
    CHECK(commit_ok(all, ops, 1024) == WS_OK);
    end("commit that destroys 1024 windows", 1, 50);
    begin();
    peer_disconnect(all);
    end("a client with 3072 windows and 12288 surfaces goes", 1, 50);
    mail_drop();

    // As many full-size see-through windows as a program can have (ADR-595).
    struct peer *glass = peer_ready(22);
    CHECK(surface_new(glass, 1, 1, 1, 4) == WS_OK);
    surface_fill(glass, 1, 0x40102030u);
    for (uint32_t i = 0; i < 4096; i += 256) {
        for (uint32_t k = 0; k < 256; k++) {
            ws_window_id id = window_new(glass, NULL);
            ops[3 * k] = op_bounds(id, 0, 0, 1920, 1080);
            ops[3 * k + 1] = op_surface(id, 1, 1, 1);
            ops[3 * k + 2] = op_order(id, WS_PLACE_ABOVE, 0);
        }
        CHECK(commit_ok(glass, ops, 768) == WS_OK);
    }
    M.now = ws_server_wake_time(M.server);
    begin();
    CHECK(ws_server_compose(M.server, M.now) == WS_OK);
    end("a frame with 4096 see-through windows of the display's size", 1, 100);
    peer_disconnect(glass);
    refresh();
    mail_drop();

    // All the windows one program may make in an epoch, over two connections. Here and not in
    // check.c, because it takes a million messages.
    M.unchecked = true;
    struct peer *first = peer_ready(21);
    struct peer *second = peer_ready(21);
    struct ws_message create = request(WS_MSG_CREATE_WINDOW);
    begin();
    for (uint32_t made = 0; made < WS_SERVER_CREATED_WINDOWS_MAX; made += 1024) {
        struct peer *maker = made / 1024 % 2 == 0 ? first : second;
        for (uint32_t i = 0; i < 1024; i++) {
            struct ws_message answer = ask(maker, create);
            CHECK(answer.type == WS_MSG_WINDOW_CREATED);
            ops[i] = op_destroy(answer.u.ticket.window);
        }
        CHECK(commit_ok(maker, ops, 1024) == WS_OK);
        refresh();
        mail_drop();
    }
    end("a window made and destroyed", WS_SERVER_CREATED_WINDOWS_MAX, 0.05);
    CHECK(ask(first, create).u.reply.status == WS_ERR_LIMIT);
    CHECK(ask(second, create).u.reply.status == WS_ERR_LIMIT);
    CHECK(ask(peers[0], create).type == WS_MSG_WINDOW_CREATED);
    peer_disconnect(first);
    peer_disconnect(second);
    struct peer *again = peer_ready(21);
    CHECK(ask(again, create).u.reply.status == WS_ERR_LIMIT);
    mail_drop();

    // Many clients that are there and do nothing.
    ws_client_id id;
    struct ws_message query = request(WS_MSG_QUERY_WINDOW);
    query.u.window.window = window;
    for (uint32_t i = 0; i < 4000; i++)
        CHECK(ws_server_connect(M.server, 1000 + i, &id) == WS_OK);
    begin();
    for (int i = 0; i < 1000; i++)
        CHECK(ask(peers[0], query).u.info.client == peers[2]->id);
    end("QUERY_WINDOW beside 4000 idle clients", 1000, 0.02);
    machine_stop();
    printf("skylight_server bench: %lu failed\n", failures);
    return failures == 0 ? 0 : 1;
}
