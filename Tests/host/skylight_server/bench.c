// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// How long the server takes for one message at its limits, without sanitizers. The times are
// printed; a run fails when one is three times over what Docs/design/WINDOWSERVER.md allows, so
// that a busy machine does not fail it and work that is not bounded does.

#include <time.h>

#include "machine.h"
#include "ws_scene.h"

static double now_ms(void)
{
    struct timespec t;
    timespec_get(&t, TIME_UTC);
    return (double)t.tv_sec * 1e3 + (double)t.tv_nsec / 1e6;
}

#define SLACK 3 // times what is allowed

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
    CHECK(each <= allowed_ms * SLACK);
}

// The longest time without during_frame, from begin_pauses on.
static double paused;
static double longest;

static void pause_seen(void)
{
    double now = now_ms();
    longest = now - paused > longest ? now - paused : longest;
    paused = now;
}

static void begin_pauses(void)
{
    M.during = pause_seen;
    longest = 0;
    paused = now_ms();
}

static void end_pauses(const char *what, double allowed_ms)
{
    pause_seen();
    M.during = NULL;
    printf("skylight_server bench: %-58s %9.4f ms (allowed %.2f)\n", what, longest, allowed_ms);
    CHECK(longest <= allowed_ms * SLACK);
}

// Shows windows of the peer in front of all, the last at the front, with its surface 1.
static ws_window_id bench_windows(struct peer *peer, const struct ws_rect *bounds, int count,
                                  uint32_t flags)
{
    static struct ws_op ops[WS_WIRE_MAX_OPS];
    ws_window_id id = 0;
    size_t n = 0;
    for (int i = 0; i < count; i++) {
        id = window_new(peer, NULL);
        ops[n++] = op_bounds(id, bounds[i].x, bounds[i].y, bounds[i].width, bounds[i].height);
        ops[n++] = op_surface(id, 1, 1, 1);
        ops[n++] = op_flags(id, flags);
        ops[n++] = op_order(id, WS_PLACE_ABOVE, 0);
        if (n == WS_WIRE_MAX_OPS || i == count - 1) {
            CHECK(commit_ok(peer, ops, n) == WS_OK);
            n = 0;
        }
    }
    return id;
}

static struct peer *bench_peer_of(uint32_t pid, uint32_t user, uint32_t pixel)
{
    struct ws_program_id program = process(pid);
    program.user = user;
    struct peer *peer = peer_ready_as(program);
    CHECK(surface_new(peer, 1, 1, 1, 4) == WS_OK);
    surface_fill(peer, 1, pixel);
    return peer;
}

static struct peer *bench_peer(uint32_t pid, uint32_t pixel)
{
    return bench_peer_of(pid, process(pid).user, pixel);
}

static void bench_frame(const char *what, double allowed_ms)
{
    M.now = ws_server_wake_time(M.server);
    begin_pauses();
    begin();
    CHECK(ws_server_compose(M.server, M.now) == WS_OK);
    end(what, 1, allowed_ms);
    end_pauses("  the longest that an input waits meanwhile", 15);
}

// Windows of one program that lie as badly as they can, on the first target display.
static void bench_bad_windows(void)
{
    struct ws_display target = {1, {0, 0, 1710, 1112}, 2, 60000};
    machine_displays(&target, 1, WS_OK);
    M.buffers_in_turn = true;
    struct peer *other = bench_peer(30, 0xFF00FF00u);
    struct ws_op one = {0};
    for (int kind = 0; kind < 3; kind++) {
        // Behind the lines: windows of the display's size, some a little smaller so that none
        // covers it, or tiny ones.
        static const char *const frames[] = {
            "a frame, 68 opaque lines before 4000 of the display's size",
            "a frame, 68 opaque lines before 4000 of nearly its size",
            "a frame, 60 opaque lines before 4000 of one point"};
        static const char *const commits[] = {"another program's commit of one op beside them",
                                              "the same beside those of nearly its size",
                                              "the same beside those of one point"};
        struct peer *bad = bench_peer(31, 0xFF0000FFu);
        static struct ws_rect bounds[4068];
        for (int i = 0; i < 4000; i++) {
            bounds[i] = target.bounds;
            if (kind == 1)
                bounds[i] = (struct ws_rect){i % 7, i % 5, 1703, 1107};
            if (kind == 2)
                bounds[i] = (struct ws_rect){i % 30 * 50 + 9, i * 23 % 1112, 1, 1};
        }
        // The tiny ones lie behind lines, which leave a little less than 1024 pieces.
        int lines = kind == 2 ? 30 : 34;
        for (int i = 0; i < lines; i++) {
            bounds[4000 + 2 * i] = (struct ws_rect){i * 50 + 9, 0, 1, 1112};
            bounds[4001 + 2 * i] = (struct ws_rect){0, i * 32 + 9, 1710, 1};
        }
        bench_windows(bad, bounds, 4000 + 2 * lines, WS_WINDOW_OPAQUE);
        const struct ws_rect place = {100, 100, 50, 50};
        ws_window_id mine = bench_windows(other, &place, 1, WS_WINDOW_OPAQUE);
        bench_frame(frames[kind], 40);
        mail_drop();
        one = op_level(mine, 1);
        begin();
        for (int i = 0; i < 100; i++) {
            one.u.level = 1 + i % 2;
            CHECK(commit_ok(other, &one, 1) == WS_OK);
        }
        end(commits[kind], 100, 1);
        peer_disconnect(bad);
        refresh();
        mail_drop();
    }

    // Past its share of see-through layers: all of it, and then only a moved pointer.
    struct peer *glass = bench_peer(32, 0x40102030u);
    static struct ws_rect full[100];
    for (int i = 0; i < 100; i++)
        full[i] = target.bounds;
    bench_windows(glass, full, 100, 0);
    bench_frame("a frame of a program past its share of see-through layers", 400);
    for (int i = 0; i < 8; i++) { // so that every buffer has it
        pointer(192 + i, 300);
        refresh();
    }
    // The slowest: a whole redraw now and then must not hide in a mean.
    double slowest = 0;
    for (int i = 0; i < 60; i++) {
        pointer(i * 150 % 1700, i * 400 % 1100);
        double before = now_ms();
        refresh();
        double took = now_ms() - before;
        slowest = took > slowest ? took : slowest;
    }
    printf("skylight_server bench: %-58s %9.4f ms (allowed %.2f)\n",
           "the slowest of 60 frames for the pointer over them", slowest, 4.0);
    CHECK(slowest <= 4 * SLACK);
    peer_disconnect(glass);
    refresh();
    mail_drop();
}

// Narrow see-through windows, higher than the display, of one large picture that they squeeze or
// show as it is: nearly all the time goes into reading memory.
static void bench_large_picture(void)
{
    static const struct {
        int count;
        int32_t width;
        int32_t height;
        uint32_t flags;
        const char *what;
    } cases[] = {{427, 64, 2112, 0, "a frame, 427 windows 64 wide of a picture of 16384 by 8192"},
                 {855, 32, 2112, 0, "the same, 855 windows 32 wide"},
                 {1710, 16, 2112, 0, "the same, 1710 windows 16 wide"},
                 {4000, 1, 2112, 0, "the same, 4000 windows 1 wide"},
                 {400, 256, 4096, 0, "the same, 400 windows 256 wide"},
                 {100, 1710, 4096, 0, "the same, 100 windows 1710 wide"},
                 {60, 8192, 4096, 0, "the same, 60 windows that show it as it is"},
                 {855, 32, 2112, WS_WINDOW_OPAQUE, "the same, 855 opaque windows 32 wide"},
                 {400, 256, 4096, WS_WINDOW_OPAQUE, "the same, 400 opaque windows 256 wide"}};
    struct ws_display target = {1, {0, 0, 1710, 1112}, 2, 60000};
    machine_displays(&target, 1, WS_OK);
    size_t limit = M.map_limit;
    M.map_limit = SIZE_MAX;
    for (size_t k = 0; k < sizeof cases / sizeof cases[0]; k++) {
        struct peer *bad = peer_ready(40);
        CHECK(surface_new(bad, 1, 16384, 8192, 16384 * 4) == WS_OK);
        surface_fill(bad, 1, 0x40102030u);
        static struct ws_op ops[WS_WIRE_MAX_OPS];
        size_t n = 0;
        for (int i = 0; i < cases[k].count; i++) {
            ws_window_id id = window_new(bad, NULL);
            int32_t room = 1710 - cases[k].width;
            ops[n++] =
                op_bounds(id, room > 0 ? i * 97 % room : -(i * 97 % (1 - room)),
                          -(i * 7 % (cases[k].height - 1112)), cases[k].width, cases[k].height);
            ops[n++] = op_surface(id, 1, 16384, 8192);
            ops[n++] = op_flags(id, cases[k].flags);
            ops[n++] = op_order(id, WS_PLACE_ABOVE, 0);
            if (n + 4 > WS_WIRE_MAX_OPS || i == cases[k].count - 1) {
                CHECK(commit_ok(bad, ops, n) == WS_OK);
                n = 0;
            }
        }
        M.now = ws_server_wake_time(M.server);
        begin_pauses();
        begin();
        CHECK(ws_server_compose(M.server, M.now) == WS_OK);
        end(cases[k].what, 1, 400);
        end_pauses("  the longest that an input waits meanwhile", 15);
        peer_disconnect(bad);
        refresh();
        mail_drop();
    }
    M.map_limit = limit;
}

// A change of the order walks every place, also those of windows that have not come back (ADR-666).
// The book is full of them, which is the most there can be.
static void bench_waiting_places(void)
{
    static ws_window_id places[WS_BOOK_PLACES];
    static struct ws_op ops[WS_WIRE_MAX_OPS];
    struct ws_server_config config;
    struct ws_server_host host;
    machine_config(&config, &host);
    for (uint32_t i = 0; i < WS_BOOK_PLACES; i++)
        places[i] = EPOCH << WS_EPOCH_SHIFT | (i + 1);
    for (int waiting = 0; waiting < 2; waiting++) {
        ws_book_write(config.book, places, waiting ? WS_BOOK_PLACES : 0);
        machine_restart();
        struct peer *peer = peer_ready(70);
        for (uint32_t i = 0; i < WS_WIRE_MAX_OPS; i++)
            ops[i] = op_order(window_new(peer, NULL), WS_PLACE_ABOVE, 0);
        CHECK(commit_ok(peer, ops, WS_WIRE_MAX_OPS) == WS_OK);
        const ws_window_id *kept;
        CHECK(ws_book_read(config.book, &kept) == (waiting ? WS_BOOK_PLACES : WS_WIRE_MAX_OPS));
        mail_drop();
        begin();
        for (int i = 0; i < 200; i++)
            CHECK(commit_ok(peer, &ops[i], 1) == WS_OK);
        end(waiting ? "commit of one ORDER, 1024 windows, 15360 places wait"
                    : "commit of one ORDER, 1024 windows, none wait",
            200, 2);
        begin();
        CHECK(commit_ok(peer, ops, WS_WIRE_MAX_OPS) == WS_OK);
        end(waiting ? "commit that orders 1024, 15360 places wait"
                    : "commit that orders 1024, none wait",
            1, 20);
        mail_drop();
    }
}

// Nearly all the windows there may be, of four programs, three of them one user's.
static void bench_all_windows(void)
{
    enum { PROGRAMS = 4, EACH = 4000, MOST = WS_WIRE_MAX_OPS };
    static ws_window_id windows[PROGRAMS][EACH];
    static struct ws_op ops[MOST];
    struct peer *peers[PROGRAMS];
    for (uint32_t p = 0; p < PROGRAMS; p++) {
        peers[p] = bench_peer_of(50 + p, 501 + p / 3, 0xFF405060u);
        for (uint32_t i = 0; p == 0 && i < 2000; i++)
            CHECK(surface_new(peers[p], i + 2, 1, 1, 4) == WS_OK);
        size_t n = 0;
        for (int32_t i = 0; i < EACH; i++) {
            ws_window_id id = windows[p][i] = window_new(peers[p], NULL);
            int32_t at = (int32_t)p * EACH + i;
            ops[n++] = op_bounds(id, at * 37 % 1650, at * 23 % 1060, 40, 40);
            ops[n++] = op_surface(id, 1, 1, 1);
            ops[n++] = op_flags(id, WS_WINDOW_OPAQUE | WS_WINDOW_SHADOW);
            ops[n++] = op_order(id, WS_PLACE_ABOVE, 0);
            if (n + 4 > MOST || i == EACH - 1) {
                CHECK(commit_ok(peers[p], ops, n) == WS_OK);
                n = 0;
            }
        }
        mail_drop();
    }
    bench_frame("a frame of 16000 small windows of 4 programs", 100);
    refresh();
    mail_drop();
    double slowest = 0;
    for (uint32_t round = 0; round < 5; round++) {
        for (uint32_t i = 0; i < MOST; i++)
            ops[i] = op_surface(windows[0][i], 2 + (i + round) % 2000, 1, 1);
        double before = now_ms();
        CHECK(commit_ok(peers[0], ops, MOST) == WS_OK);
        double took = now_ms() - before;
        slowest = took > slowest ? took : slowest;
    }
    printf("skylight_server bench: %-58s %9.4f ms (allowed %.2f)\n",
           "commit of 1024 other surfaces, 16000 windows of 4 programs", slowest, 10.0);
    CHECK(slowest <= 10 * SLACK);
    for (uint32_t i = 0; i < MOST; i++)
        ops[i] = op_order(windows[0][i], i % 2 == 0 ? WS_PLACE_BELOW : WS_PLACE_ABOVE,
                          windows[0][EACH - 1 - i]);
    begin();
    CHECK(commit_ok(peers[0], ops, MOST) == WS_OK);
    end("commit that orders 1024 of them", 1, 20);
    for (uint32_t i = 0; i < MOST; i++)
        ops[i] = op_destroy(windows[1][i]);
    begin();
    CHECK(commit_ok(peers[1], ops, MOST) == WS_OK);
    end("commit that destroys 1024 of them", 1, 20);
    for (uint32_t i = 0; i < MOST; i++) {
        windows[1][i] = window_new(peers[1], NULL);
        ops[i] = op_order(windows[1][i], WS_PLACE_ABOVE, 0);
    }
    CHECK(commit_ok(peers[1], ops, MOST) == WS_OK);
    mail_drop();
    for (uint32_t p = 0; p < PROGRAMS; p++) {
        for (int32_t i = 0; i < EACH; i += MOST) {
            size_t n = 0;
            for (int32_t k = i; k < EACH && n < MOST; k++)
                ops[n++] = op_order(windows[p][k], WS_PLACE_OUT, 0);
            CHECK(commit_ok(peers[p], ops, n) == WS_OK);
        }
    }
    window_new(peers[0], NULL);
    M.now = ws_server_wake_time(M.server);
    begin_pauses();
    begin();
    CHECK(ws_server_compose(M.server, M.now) == WS_OK);
    end("a frame after all 16000 went off the screen, and one new", 1, 20);
    end_pauses("  the longest that an input waits meanwhile", 15);
    for (uint32_t p = 0; p < PROGRAMS; p++)
        peer_disconnect(peers[p]);
    refresh();
    mail_drop();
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
    end("commit of 1024 ops that shows 256 windows, up to 4096", 16, 10);
    begin();
    for (int i = 0; i < 50; i++)
        CHECK(commit_ok(all, NULL, 0) == WS_OK);
    end("empty commit, 4096 windows, 12288 surfaces", 50, 2);
    for (uint32_t i = 0; i < 1024; i++)
        ops[i] = op_surface(many[i], 5000 + i, 4, 4);
    begin();
    CHECK(commit_ok(all, ops, 1024) == WS_OK);
    end("commit that gives 1024 windows another surface", 1, 20);
    for (uint32_t i = 0; i < 1024; i++)
        ops[i] =
            op_order(many[i * 3], i % 2 == 0 ? WS_PLACE_BELOW : WS_PLACE_ABOVE, many[4095 - i]);
    begin();
    CHECK(commit_ok(all, ops, 1024) == WS_OK);
    end("commit that orders 1024 of 4096 windows", 1, 20);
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
    end("commit that destroys 1024 windows", 1, 20);
    begin();
    peer_disconnect(all);
    end("a client with 3072 windows and 12288 surfaces goes", 1, 20);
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
    bench_bad_windows();
    bench_large_picture();
    bench_all_windows();
    machine_displays(&big, 1, WS_OK);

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
    for (uint32_t i = 0; i < 4000; i++) {
        struct ws_program_id program = process(1000 + i);
        program.user = i % 2; // one alone may not have so many
        CHECK(ws_server_connect(M.server, program, &id) == WS_OK);
    }
    begin();
    for (int i = 0; i < 1000; i++)
        CHECK(ask(peers[0], query).u.info.client == peers[2]->id);
    end("QUERY_WINDOW beside 4000 idle clients", 1000, 0.02);
    bench_waiting_places();
    machine_stop();
    printf("skylight_server bench: %lu failed\n", failures);
    return failures == 0 ? 0 : 1;
}
