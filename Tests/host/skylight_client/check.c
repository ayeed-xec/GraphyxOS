// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// The client half against ws_client.h. The server is stand.c.

#include <math.h>
#include <stdio.h>

#include "stand.h"

#define W 8u
#define H 6u

static bool same_rect(struct ws_rect r, int32_t x, int32_t y, int32_t width, int32_t height)
{
    return r.x == x && r.y == y && r.width == width && r.height == height;
}

// A window with contents and bounds on screen in front, wished but not committed.
static ws_window_id shown(uint32_t *surface)
{
    ws_window_id window = program_window();
    *surface = program_surface(W, H);
    CHECK(program_change(op_bounds(window, 1, 2, 30, 20)) == WS_OK);
    CHECK(program_change(op_surface(window, *surface, W, H)) == WS_OK);
    CHECK(program_change(op_order(window, WS_PLACE_ABOVE, 0)) == WS_OK);
    return window;
}

static void settled_check(void)
{
    stand_settle();
    CHECK(scene_same(&S.scene, &S.wished));
    CHECK(S.commit_count == 0);
}

static void restart(void)
{
    stand_lose(true);
    stand_connect();
}

static bool sent_op(const struct ws_message *commit, uint32_t at, struct ws_op *op)
{
    size_t offset = 0;
    for (uint32_t i = 0; ws_wire_next_op(commit, &offset, op); i++) {
        if (i == at)
            return true;
    }
    return false;
}

static enum ws_status answer_of(uint32_t serial, struct ws_message *out)
{
    CHECK(ws_client_take_reply(S.client, serial, out));
    CHECK(out->serial == serial);
    CHECK(!ws_client_take_reply(S.client, serial, out)); // once
    return out->type == WS_MSG_REPLY ? (enum ws_status)out->u.reply.status : WS_OK;
}

// ---- the connection ----

static void t_greeting(void)
{
    static const struct ws_client_host none;
    CHECK(ws_client_create(NULL) == NULL && ws_client_create(&none) == NULL);
    stand_start();
    uint32_t serial = 9;
    CHECK(ws_client_state(S.client) == WS_CLIENT_OFFLINE);
    CHECK(ws_client_request(S.client, WS_MSG_CREATE_WINDOW, 0, &serial) == WS_ERR_OFFLINE);
    CHECK(ws_client_commit(S.client, &serial) == WS_OK && serial == 0);
    ws_client_lost(S.client); // nothing to lose
    CHECK(ws_client_receive(S.client, "", 0) == WS_ERR_OFFLINE);
    stand_connect();
    CHECK(ws_client_state(S.client) == WS_CLIENT_GREETING);
    CHECK(ws_client_connected(S.client) == WS_ERR_INVALID && S.sent_count == 1);
    struct ws_message early = {.type = WS_MSG_DISPLAYS_CHANGED};
    CHECK(stand_give(&early) == WS_ERR_INVALID);
    CHECK(stand_answer(WS_OK));
    CHECK(ws_client_state(S.client) == WS_CLIENT_READY);
    CHECK(S.sent_count == 1); // there was nothing to restore
    CHECK(program_told(WS_MSG_DISPLAYS_CHANGED, NULL) && S.notice_count == 0);
    CHECK(ws_client_connected(S.client) == WS_ERR_INVALID);
    stand_stop();
    ws_client_destroy(NULL);
}

// The refusal carries the serial of the HELLO, as ws_wire.h says of every answer (finding 32).
static void t_refused(void)
{
    stand_start();
    stand_connect();
    CHECK(stand_answer(WS_ERR_VERSION));
    CHECK(ws_client_state(S.client) == WS_CLIENT_REFUSED);
    CHECK(ws_client_connected(S.client) == WS_ERR_VERSION);
    ws_client_lost(S.client);
    CHECK(ws_client_state(S.client) == WS_CLIENT_REFUSED);
    program_read();
    CHECK(S.notice_count == 0);
    stand_stop();
    // Later on too: what is owed is paid, for nobody else will.
    stand_ready();
    uint32_t surface;
    shown(&surface);
    CHECK(program_commit() != 0);
    restart();
    CHECK(stand_answer(WS_ERR_VERSION));
    program_read();
    CHECK(S.commit_count == 0);
    stand_stop();
    // And an active program is told that it no longer is.
    stand_ready();
    CHECK(ws_client_activate(S.client, true) == WS_OK);
    stand_answer_all();
    program_read();
    CHECK(S.told_active);
    restart();
    program_read();
    CHECK(S.told_active); // not yet: the next server may make it active again
    CHECK(stand_answer(WS_ERR_VERSION));
    program_read();
    CHECK(!S.told_active);
    stand_stop();
}

// ---- requests ----

static void t_requests(void)
{
    struct ws_message answer;
    uint32_t serial[4];
    stand_ready();
    CHECK(ws_client_request(S.client, WS_MSG_COMMIT, 0, serial) == WS_ERR_INVALID);
    CHECK(ws_client_request(S.client, WS_MSG_LIST_WINDOWS, 2, serial) == WS_ERR_INVALID);
    ws_window_id window[3];
    for (int i = 0; i < 3; i++)
        window[i] = program_window();
    CHECK(window[0] != window[1]);
    CHECK(!ws_client_take_reply(S.client, 12345, &answer));

    // QUERY of what is there and what is not.
    CHECK(ws_client_request(S.client, WS_MSG_QUERY_WINDOW, window[1], &serial[0]) == WS_OK);
    CHECK(ws_client_request(S.client, WS_MSG_QUERY_WINDOW, 5, &serial[1]) == WS_OK);
    CHECK(!ws_client_take_reply(S.client, serial[0], &answer));
    stand_answer_all();
    CHECK(answer_of(serial[1], &answer) == WS_ERR_NOT_FOUND);
    CHECK(answer_of(serial[0], &answer) == WS_OK && answer.type == WS_MSG_WINDOW_INFO);
    CHECK(answer.u.info.window == window[1] && answer.u.info.pid == 77);

    // A list is whole: all its entries, and its REPLY not before them (finding 31).
    S.displays = 2;
    CHECK(ws_client_request(S.client, WS_MSG_LIST_WINDOWS, 1, &serial[2]) == WS_OK);
    CHECK(ws_client_request(S.client, WS_MSG_LIST_DISPLAYS, 0, &serial[3]) == WS_OK);
    CHECK(ws_client_request(S.client, WS_MSG_LIST_WINDOWS, 0, &serial[0]) == WS_OK); // none
    program_read();
    program_forget();
    stand_answer_all();
    CHECK(answer_of(serial[2], &answer) == WS_OK && answer.u.reply.value == 3);
    CHECK(answer_of(serial[3], &answer) == WS_OK && answer.u.reply.value == 2);
    CHECK(answer_of(serial[0], &answer) == WS_OK && answer.u.reply.value == 0);
    program_read();
    CHECK(S.notice_count == 5);
    for (size_t i = 0; i < 3; i++) {
        CHECK(S.notices[i].type == WS_MSG_WINDOW_INFO && S.notices[i].serial == serial[2]);
        CHECK(S.notices[i].u.info.window == window[i]);
    }
    CHECK(S.notices[4].type == WS_MSG_DISPLAY_INFO && S.notices[4].u.display.id == 2);
    program_forget();

    // Its answer waits for the last entry.
    CHECK(ws_client_request(S.client, WS_MSG_LIST_DISPLAYS, 0, &serial[0]) == WS_OK);
    S.answered++;
    struct ws_message reply = {.type = WS_MSG_REPLY, .serial = serial[0]};
    reply.u.reply.value = 1;
    CHECK(stand_give(&reply) == WS_OK);
    CHECK(!ws_client_take_reply(S.client, serial[0], &answer));
    struct ws_message wrong = {.type = WS_MSG_REPLY, .serial = serial[0]};
    CHECK(stand_give(&wrong) == WS_ERR_INVALID);
    stand_lose(false); // half a list has failed
    CHECK(answer_of(serial[0], &answer) == WS_ERR_OFFLINE);
    stand_stop();
}

static void t_request_limits(void)
{
    struct ws_message answer;
    uint32_t serial[WS_CLIENT_REQUESTS_MAX + 1];
    stand_ready();
    for (size_t i = 0; i < WS_CLIENT_REQUESTS_MAX; i++)
        CHECK(ws_client_request(S.client, WS_MSG_QUERY_WINDOW, 5, &serial[i]) == WS_OK);
    CHECK(ws_client_request(S.client, WS_MSG_QUERY_WINDOW, 5, &serial[0]) == WS_ERR_LIMIT);
    stand_answer_all();
    CHECK(ws_client_request(S.client, WS_MSG_QUERY_WINDOW, 5, &serial[0]) == WS_ERR_LIMIT);
    CHECK(answer_of(serial[7], &answer) == WS_ERR_NOT_FOUND);
    CHECK(ws_client_request(S.client, WS_MSG_CREATE_WINDOW, 0, &serial[7]) == WS_OK);
    CHECK(ws_client_request(S.client, WS_MSG_QUERY_WINDOW, 5, &serial[0]) == WS_ERR_LIMIT);
    CHECK(stand_answer(WS_ERR_LIMIT)); // the server refuses the window
    CHECK(answer_of(serial[7], &answer) == WS_ERR_LIMIT);
    CHECK(ws_client_request(S.client, WS_MSG_CREATE_WINDOW, 0, &serial[7]) == WS_OK);
    stand_lose(true);
    CHECK(answer_of(serial[7], &answer) == WS_ERR_OFFLINE);
    CHECK(answer_of(serial[8], &answer) == WS_ERR_NOT_FOUND);
    stand_stop();

    // Messages of all kinds that nobody answers.
    stand_ready();
    uint32_t surface = 0;
    enum ws_status status = WS_OK;
    size_t count = 0;
    while (status == WS_OK && count < 2000) {
        status = ws_client_add_surface(S.client, (void *)++S.next_memory, 1, 1, 4, &surface);
        count++;
    }
    CHECK(status == WS_ERR_LIMIT);
    S.memories = count - 1;
    S.next_memory--;
    CHECK(ws_client_request(S.client, WS_MSG_QUERY_WINDOW, 5, &serial[0]) == WS_ERR_LIMIT);
    for (uint32_t i = 1; i < count; i++)
        CHECK(program_remove(i) == WS_OK); // host_send sees that they are never too many
    CHECK(S.forgotten == count - 1);
    stand_answer_all();
    CHECK(S.surface_count == 0);
    stand_stop();
}

// The client's own messages leave nothing behind, however many there are (finding 28).
static void t_no_leak(void)
{
    stand_ready();
    ws_window_id window = program_window();
    for (uint32_t i = 0; i < 3000; i++) {
        uint32_t surface = program_surface(1, 1);
        CHECK(ws_client_set_key_window(S.client, i % 2 == 0 ? window : 0) == WS_OK);
        CHECK(ws_client_set_cursor(S.client, &(struct ws_cursor){.shape = i % 2}) == WS_OK);
        CHECK(program_change(op_level(window, (int32_t)i)) == WS_OK);
        CHECK(program_remove(surface) == WS_OK);
        CHECK(program_commit() != 0);
        stand_answer_all();
        stand_present(i);
        program_read();
        CHECK(S.notice_count == 1);
        program_forget();
    }
    CHECK(S.surface_count == 0);
    settled_check();
    stand_stop();
}

// ---- changes and commits ----

static void t_changes(void)
{
    struct ws_op op;
    stand_ready();
    ws_window_id a = program_window();
    ws_window_id b = program_window();
    uint32_t one = program_surface(W, H);
    uint32_t two = program_surface(W, H);
    stand_answer_all();
    size_t before = S.sent_count;

    // What is refused changes nothing (findings 37 and 25).
    op = op_level(a, 1);
    op.kind = 0;
    CHECK(program_change(op) == WS_ERR_INVALID);
    op.kind = 99;
    CHECK(program_change(op) == WS_ERR_INVALID);
    CHECK(program_change(op_level(77, 1)) == WS_ERR_NOT_FOUND);
    CHECK(program_change(op_flags(a, 16)) == WS_ERR_INVALID);
    CHECK(program_change(op_alpha(a, NAN)) == WS_ERR_INVALID);
    CHECK(program_change(op_alpha(a, INFINITY)) == WS_ERR_INVALID);
    CHECK(program_change(op_bounds(a, 0, 0, -1, 1)) == WS_ERR_INVALID);
    CHECK(program_change(op_bounds(a, INT32_MAX, 0, 1, 1)) == WS_ERR_INVALID);
    CHECK(program_change(op_order(a, WS_PLACE_ABOVE, a)) == WS_ERR_INVALID);
    CHECK(program_change(op_order(a, WS_PLACE_ABOVE, b)) == WS_ERR_INVALID); // b is off screen
    CHECK(program_change(op_order(a, WS_PLACE_OUT, b)) == WS_ERR_INVALID);
    CHECK(program_change(op_order(a, 3, 0)) == WS_ERR_INVALID);
    CHECK(program_change(op_surface(a, 99, W, H)) == WS_ERR_NOT_FOUND);
    CHECK(program_change(op_surface(a, one, W + 1, H)) == WS_ERR_INVALID);
    CHECK(program_change(op_surface(a, 0, W, 0)) == WS_ERR_INVALID);
    op = op_surface(a, one, W, H);
    op.u.contents.damage.x = 1;
    CHECK(program_change(op) == WS_ERR_INVALID);
    op.u.contents.damage = (struct ws_rect){INT32_MAX, 0, INT32_MAX, 1};
    CHECK(program_change(op) == WS_ERR_INVALID);
    CHECK(program_commit() == 0 && S.sent_count == before);

    // Alpha is limited, not refused (finding 37).
    CHECK(program_change(op_alpha(a, 1.5f)) == WS_OK);
    CHECK(ws_client_window(S.client, a)->alpha == 1.0f);
    CHECK(program_change(op_alpha(a, -2.0f)) == WS_OK);
    CHECK(ws_client_window(S.client, a)->alpha == 0.0f);

    // The belief, before anything is sent.
    CHECK(program_change(op_bounds(a, 5, 6, 7, 8)) == WS_OK);
    CHECK(program_change(op_order(a, WS_PLACE_ABOVE, 0)) == WS_OK);
    const struct ws_window_info *info = ws_client_window(S.client, a);
    CHECK(info->window == a && info->client == S.number && info->pid == 0);
    CHECK(same_rect(info->bounds, 5, 6, 7, 8) && info->on_screen == 1);
    CHECK(ws_client_window(S.client, 77) == NULL);
    CHECK(S.sent_count == before);

    // Later SETs take the place of earlier ones; ORDERs are all kept; the order stays.
    CHECK(program_change(op_bounds(a, 9, 6, 7, 8)) == WS_OK);
    CHECK(program_change(op_order(b, WS_PLACE_BELOW, a)) == WS_OK);
    CHECK(program_change(op_order(b, WS_PLACE_ABOVE, a)) == WS_OK);
    uint32_t serial = program_commit();
    const struct ws_message *commit = stand_sent(0);
    CHECK(serial != 0 && commit->serial == serial && commit->u.commit.count == 5);
    CHECK(sent_op(commit, 0, &op) && op.kind == WS_OP_SET_ALPHA && op.u.alpha == 0.0f);
    CHECK(sent_op(commit, 1, &op) && op.kind == WS_OP_SET_BOUNDS && op.u.bounds.x == 9);
    CHECK(sent_op(commit, 2, &op) && op.kind == WS_OP_ORDER && op.window == a);
    CHECK(sent_op(commit, 4, &op) && op.u.order.place == WS_PLACE_ABOVE && op.window == b);

    // Damage: joined for the same surface, full once it is another (finding 37).
    op = op_surface(a, one, W, H);
    op.u.contents.damage = (struct ws_rect){0, 0, 0, 0};
    CHECK(program_change(op) == WS_OK);
    op.u.contents.damage = (struct ws_rect){1, 1, 2, 1};
    CHECK(program_change(op) == WS_OK);
    op.u.contents.damage = (struct ws_rect){4, 3, 1, 2};
    CHECK(program_change(op) == WS_OK);
    CHECK(program_commit() != 0 && sent_op(stand_sent(0), 0, &op));
    CHECK(same_rect(op.u.contents.damage, 1, 1, 4, 4));
    op.u.contents.damage = (struct ws_rect){0, 0, 1, 1};
    CHECK(program_change(op) == WS_OK);
    op.u.contents.surface = two;
    op.u.contents.damage = (struct ws_rect){2, 2, 1, 1};
    CHECK(program_change(op) == WS_OK);
    CHECK(program_change(op_surface(b, one, W, H)) == WS_OK);
    CHECK(program_change(op_surface(b, 0, 0, 0)) == WS_OK);
    CHECK(program_commit() != 0 && sent_op(stand_sent(0), 0, &op));
    CHECK(op.u.contents.surface == two && same_rect(op.u.contents.damage, 0, 0, W, H));
    CHECK(sent_op(stand_sent(0), 1, &op) && op.u.contents.surface == 0);

    // DESTROY takes the window's SETs back, not its ORDERs.
    CHECK(program_change(op_level(b, 3)) == WS_OK);
    CHECK(program_change(op_flags(a, WS_WINDOW_OPAQUE)) == WS_OK);
    CHECK(program_change(op_alpha(b, 0.5f)) == WS_OK);
    CHECK(program_change(op_order(b, WS_PLACE_OUT, 0)) == WS_OK);
    CHECK(program_change(op_destroy(b)) == WS_OK);
    CHECK(ws_client_window(S.client, b) == NULL);
    CHECK(program_change(op_level(b, 3)) == WS_ERR_NOT_FOUND);
    CHECK(program_change(op_order(a, WS_PLACE_BELOW, b)) == WS_OK); // as beside another client's
    CHECK(program_commit() != 0 && stand_sent(0)->u.commit.count == 4);
    CHECK(sent_op(stand_sent(0), 0, &op) && op.window == a);
    CHECK(sent_op(stand_sent(0), 2, &op) && op.kind == WS_OP_DESTROY);
    CHECK(program_change(op_order(a, WS_PLACE_BELOW, b)) == WS_OK);
    program_commit();
    settled_check();
    CHECK(S.refusals == 0);
    stand_stop();
}

static void t_change_limit(void)
{
    stand_ready();
    ws_window_id a = program_window();
    ws_window_id b = program_window();
    CHECK(program_change(op_level(b, 1)) == WS_OK);
    for (uint32_t i = 1; i < WS_WIRE_MAX_OPS; i++)
        CHECK(program_change(op_order(a, i % 2 + 1, 0)) == WS_OK);
    CHECK(program_change(op_order(a, WS_PLACE_OUT, 0)) == WS_ERR_LIMIT);
    CHECK(ws_client_window(S.client, a)->on_screen == 1); // nothing happened
    CHECK(program_change(op_level(a, 1)) == WS_ERR_LIMIT);
    CHECK(program_change(op_level(b, 2)) == WS_OK); // takes the place of an earlier one
    // DESTROY gives back the place of what it replaces, and that is found again.
    CHECK(program_change(op_destroy(b)) == WS_OK);
    CHECK(program_change(op_destroy(a)) == WS_ERR_LIMIT);
    CHECK(program_commit() != 0 && stand_sent(0)->u.commit.count == WS_WIRE_MAX_OPS);
    settled_check();
    // Many windows made and ended in one commit leave no holes.
    ws_window_id window[WS_WIRE_MAX_OPS];
    for (size_t i = 0; i < 700; i++) {
        window[i] = program_window();
        CHECK(program_change(op_level(window[i], 1)) == WS_OK);
    }
    for (size_t i = 0; i < 699; i++)
        CHECK(program_change(op_destroy(window[i])) == WS_OK);
    CHECK(program_change(op_flags(window[699], 1)) == WS_OK);
    CHECK(program_change(op_level(window[699], 5)) == WS_OK);
    settled_check();
    CHECK(S.scene.count == 2 && S.refusals == 0); // `a` and the last one
    stand_stop();
}

// Commits without their PRESENTED are limited.
static void t_commit_limit(void)
{
    stand_ready();
    ws_window_id window = program_window();
    for (uint32_t i = 0; i < WS_CLIENT_COMMITS_MAX; i++) {
        CHECK(program_change(op_level(window, (int32_t)i)) == WS_OK);
        CHECK(program_commit() != 0);
        stand_answer_all();
    }
    uint32_t serial = 5;
    CHECK(program_change(op_level(window, -5)) == WS_OK);
    CHECK(ws_client_commit(S.client, &serial) == WS_ERR_LIMIT && serial == 0);
    CHECK(stand_present_one(3));
    struct ws_message presented;
    CHECK(program_told(WS_MSG_PRESENTED, &presented) && presented.u.presented.time_ns == 3);
    CHECK(program_commit() != 0);
    settled_check();
    stand_stop();
}

// ---- a commit that is refused (finding 25) ----

static void t_repair(void)
{
    stand_ready();
    uint32_t surface[3];
    ws_window_id window[3];
    for (int i = 0; i < 3; i++)
        window[i] = shown(&surface[i]);
    settled_check();
    program_forget();

    // It would have changed one window, ordered another out, and destroyed the third.
    CHECK(program_change(op_bounds(window[0], 9, 9, 9, 9)) == WS_OK);
    CHECK(program_change(op_surface(window[0], 0, 0, 0)) == WS_OK);
    CHECK(program_change(op_order(window[1], WS_PLACE_OUT, 0)) == WS_OK);
    CHECK(program_change(op_destroy(window[2])) == WS_OK);
    uint32_t lost = program_commit();
    CHECK(program_change(op_level(window[0], 4)) == WS_OK); // waits, and is not part of it
    stand_answer(WS_ERR_NO_MEMORY);
    struct ws_message notice;
    CHECK(program_told(WS_MSG_REPLY, &notice) && notice.serial == lost);
    CHECK(notice.u.reply.status == WS_ERR_NO_MEMORY);
    CHECK(stand_sent(0)->type == WS_MSG_COMMIT); // the repair
    stand_answer_all();
    CHECK(S.scene.count == 2 && scene_find(&S.scene, window[2]) == NULL);
    CHECK(scene_find(&S.scene, window[0])->info.level == 0);
    CHECK(same_rect(scene_find(&S.scene, window[0])->info.bounds, 9, 9, 9, 9));
    CHECK(scene_find(&S.scene, window[0])->surface == 0);
    CHECK(scene_find(&S.scene, window[1])->info.on_screen == 0);
    stand_present(5);
    program_read();
    CHECK(S.notice_count == 0); // nothing of the repair is told
    settled_check();

    // When the repair is refused too, the next commit brings it again, not before.
    CHECK(program_change(op_bounds(window[1], 3, 3, 3, 3)) == WS_OK);
    CHECK(program_commit() != 0);
    stand_answer(WS_ERR_NO_MEMORY);
    stand_answer(WS_ERR_NO_MEMORY);
    CHECK(program_told(WS_MSG_REPLY, NULL) && program_told(WS_MSG_REPLY, NULL));
    size_t sent = S.sent_count;
    uint32_t add = program_surface(1, 1);
    stand_answer_all();
    CHECK(S.sent_count == sent + 1);
    CHECK(program_remove(add) == WS_OK);
    settled_check();
    CHECK(same_rect(scene_find(&S.scene, window[1])->info.bounds, 3, 3, 3, 3));

    // Several under way, the first of which is refused.
    for (int i = 0; i < 5; i++) {
        CHECK(program_change(op_bounds(window[i % 2], i, i, i + 1, 4)) == WS_OK);
        CHECK(program_change(op_order(window[i % 2], WS_PLACE_ABOVE, 0)) == WS_OK);
        CHECK(program_commit() != 0);
    }
    stand_answer(WS_ERR_LIMIT);
    settled_check();
    // And a loss while a repair is due.
    CHECK(program_change(op_destroy(window[0])) == WS_OK);
    CHECK(program_commit() != 0);
    stand_answer(WS_ERR_LIMIT);
    restart();
    settled_check();
    CHECK(S.scene.count == 1);
    stand_stop();
}

// ---- surfaces ----

static void t_surface_checks(void)
{
    stand_ready();
    uint32_t n = 0;
    void *memory = (void *)1;
    struct ws_client *c = S.client;
    CHECK(ws_client_add_surface(c, NULL, 1, 1, 4, &n) == WS_ERR_INVALID);
    CHECK(ws_client_add_surface(c, memory, 0, 1, 4, &n) == WS_ERR_INVALID);
    CHECK(ws_client_add_surface(c, memory, 1, 0, 4, &n) == WS_ERR_INVALID);
    CHECK(ws_client_add_surface(c, memory, WS_SURFACE_SIDE_MAX + 1, 1, 65540, &n) ==
          WS_ERR_INVALID);
    CHECK(ws_client_add_surface(c, memory, 1, WS_SURFACE_SIDE_MAX + 1, 4, &n) == WS_ERR_INVALID);
    CHECK(ws_client_add_surface(c, memory, 2, 1, 4, &n) == WS_ERR_INVALID);
    CHECK(ws_client_add_surface(c, memory, 1, 1, 6, &n) == WS_ERR_INVALID);
    CHECK(ws_client_add_surface(c, memory, 1, 1, WS_ROW_BYTES_MAX + 4, &n) == WS_ERR_INVALID);
    CHECK(S.sent_count == 1);
    CHECK(ws_client_remove_surface(c, 1) == WS_ERR_NOT_FOUND && !ws_client_surface_free(c, 1));
    uint32_t surface = program_surface(W, H);
    const struct ws_message *add = stand_sent(0);
    CHECK(add->type == WS_MSG_ADD_SURFACE && add->u.add_surface.surface == surface);
    CHECK(add->u.add_surface.width == W && add->u.add_surface.row_bytes == W * 4);
    CHECK(S.sent[S.sent_count - 1].memory == (void *)S.next_memory);
    CHECK(ws_client_surface_free(c, surface));
    stand_stop();
}

// Two surfaces that take turns, as every program that draws has them (finding 23).
static void t_surface_turns(void)
{
    stand_ready();
    uint32_t surface[2];
    ws_window_id window = shown(&surface[0]);
    surface[1] = program_surface(W, H);
    CHECK(!ws_client_surface_free(S.client, surface[0])); // a waiting change shows it
    CHECK(ws_client_surface_free(S.client, surface[1]));
    program_commit();
    for (uint32_t i = 1; i < 200; i++) {
        uint32_t next = surface[i % 2];
        uint32_t last = surface[(i + 1) % 2];
        CHECK(ws_client_surface_free(S.client, next));
        CHECK(program_change(op_surface(window, next, W, H)) == WS_OK);
        CHECK(!ws_client_surface_free(S.client, next));
        program_commit();
        CHECK(!ws_client_surface_free(S.client, last)); // the server may still read it
        stand_answer_all();
        CHECK(!ws_client_surface_free(S.client, last));
        CHECK(!program_told(WS_MSG_SURFACE_RELEASED, NULL));
        stand_release();
        struct ws_message released;
        CHECK(program_told(WS_MSG_SURFACE_RELEASED, &released));
        CHECK(released.u.surface.surface == last && ws_client_surface_free(S.client, last));
        CHECK(!program_told(WS_MSG_SURFACE_RELEASED, NULL));
        stand_present(i);
    }
    CHECK(S.forgotten == 0); // the memory stays the client's
    settled_check();
    stand_stop();
}

static void t_surface_release(void)
{
    stand_ready();
    uint32_t one;
    ws_window_id window = shown(&one);
    uint32_t two = program_surface(W, H);
    settled_check();
    program_forget();

    // A release that a later show crosses is not the end.
    CHECK(program_change(op_surface(window, two, W, H)) == WS_OK);
    program_commit();
    stand_answer_all();
    CHECK(program_change(op_surface(window, one, W, H)) == WS_OK);
    program_commit();
    struct ws_message released = {.type = WS_MSG_SURFACE_RELEASED};
    released.u.surface.surface = one;
    CHECK(stand_give(&released) == WS_OK);
    CHECK(!ws_client_surface_free(S.client, one));
    stand_answer_all();
    CHECK(!ws_client_surface_free(S.client, one));
    CHECK(program_change(op_surface(window, 0, 0, 0)) == WS_OK);
    program_commit();
    stand_answer_all();
    CHECK(!ws_client_surface_free(S.client, one));
    CHECK(stand_give(&released) == WS_OK);
    CHECK(ws_client_surface_free(S.client, one));
    released.u.surface.surface = 12345; // unknown: it crossed with a removal
    CHECK(stand_give(&released) == WS_OK);
    settled_check();
    program_forget();

    // A change that was replaced before it was sent, and a notice that was not read in time.
    CHECK(program_change(op_surface(window, one, W, H)) == WS_OK);
    CHECK(program_change(op_surface(window, two, W, H)) == WS_OK);
    CHECK(ws_client_surface_free(S.client, one));
    CHECK(program_change(op_surface(window, one, W, H)) == WS_OK); // `one` is used again
    struct ws_message notice;
    CHECK(program_told(WS_MSG_SURFACE_RELEASED, &notice));
    CHECK(notice.u.surface.surface == two);
    CHECK(!program_told(WS_MSG_SURFACE_RELEASED, NULL));
    settled_check();

    // A refused commit shows nothing.
    CHECK(program_change(op_surface(window, two, W, H)) == WS_OK);
    program_commit();
    CHECK(program_change(op_surface(window, one, W, H)) == WS_OK);
    program_commit();
    stand_answer(WS_ERR_NO_MEMORY);
    CHECK(ws_client_surface_free(S.client, two));
    settled_check();
    stand_stop();
}

static void t_surface_remove(void)
{
    stand_ready();
    uint32_t surface;
    ws_window_id window = shown(&surface);
    CHECK(program_remove(surface) == WS_ERR_INVALID);
    settled_check();
    CHECK(program_remove(surface) == WS_ERR_INVALID);
    CHECK(program_change(op_surface(window, 0, 0, 0)) == WS_OK);
    size_t sent = S.sent_count;
    CHECK(program_remove(surface) == WS_OK); // but its window is not told yet (finding 37)
    CHECK(S.sent_count == sent && S.forgotten == 1);
    CHECK(program_remove(surface) == WS_ERR_NOT_FOUND);
    CHECK(program_change(op_surface(window, surface, W, H)) == WS_ERR_NOT_FOUND);
    CHECK(program_commit() != 0);
    CHECK(S.sent_count == sent + 2);
    CHECK(stand_sent(1)->type == WS_MSG_COMMIT && stand_sent(0)->type == WS_MSG_REMOVE_SURFACE);
    settled_check();
    CHECK(S.surface_count == 0);
    // One that the server never had, and one that waits at a loss.
    stand_lose(true);
    uint32_t offline = program_surface(1, 1);
    CHECK(program_remove(offline) == WS_OK && S.forgotten == 2);
    uint32_t next = program_surface(W, H);
    CHECK(program_change(op_surface(window, next, W, H)) == WS_OK);
    stand_connect();
    settled_check();
    CHECK(S.surface_count == 1);
    CHECK(program_change(op_surface(window, 0, 0, 0)) == WS_OK);
    CHECK(program_remove(next) == WS_OK);
    restart();
    settled_check();
    CHECK(S.surface_count == 0 && S.forgotten == S.memories);
    stand_stop();
}

static void t_surface_refused(void)
{
    stand_ready();
    uint32_t good;
    ws_window_id a = shown(&good);
    ws_window_id b = program_window();
    settled_check();
    program_forget();
    // It is refused when a commit already shows it, a change waits with it, and it is the cursor.
    uint32_t bad = program_surface(W, H);
    CHECK(program_change(op_surface(a, bad, W, H)) == WS_OK);
    program_commit();
    CHECK(program_change(op_surface(b, bad, W, H)) == WS_OK);
    struct ws_cursor cursor = {WS_CURSOR_SURFACE, bad, 1, 0, 0};
    CHECK(ws_client_set_cursor(S.client, &cursor) == WS_OK);
    CHECK(stand_answer(WS_ERR_NO_MEMORY));
    struct ws_message notice;
    CHECK(program_told(WS_MSG_REPLY, &notice) && notice.u.reply.value == bad);
    CHECK(notice.u.reply.status == WS_ERR_NO_MEMORY && S.forgotten == 1);
    CHECK(program_change(op_surface(b, bad, W, H)) == WS_ERR_NOT_FOUND);
    CHECK(!ws_client_surface_free(S.client, bad));
    settled_check();
    CHECK(scene_find(&S.scene, a)->surface == 0 && scene_find(&S.scene, b)->surface == 0);
    CHECK(S.cursor.shape == WS_CURSOR_ARROW);
    CHECK(ws_client_surface_free(S.client, good));
    // One that was already removed again.
    bad = program_surface(W, H);
    CHECK(program_remove(bad) == WS_OK);
    stand_answer(WS_ERR_LIMIT);
    stand_answer(WS_ERR_NOT_FOUND);
    program_forget();
    settled_check();
    CHECK(S.surface_count == 1);
    // In a restore.
    CHECK(program_change(op_surface(a, good, W, H)) == WS_OK);
    settled_check();
    restart();
    while (stand_open() > 0)
        stand_answer(S.sent[S.answered].message.type == WS_MSG_ADD_SURFACE ? WS_ERR_LIMIT : WS_OK);
    settled_check();
    CHECK(scene_find(&S.scene, a)->surface == 0 && S.forgotten == S.memories);
    stand_stop();
}

static void t_surface_limit(void)
{
    stand_start(); // offline, so that nothing else limits it
    uint32_t surface = 0;
    for (uint32_t i = 0; i < WS_SURFACES_MAX; i++)
        surface = program_surface(1, 1);
    uint32_t more;
    CHECK(ws_client_add_surface(S.client, (void *)1, 1, 1, 4, &more) == WS_ERR_LIMIT);
    CHECK(program_remove(surface) == WS_OK);
    program_surface(1, 1);
    stand_connect();
    stand_answer(WS_OK);
    CHECK(stand_open() == 256);
    S.surface_capacity = 0; // the stand-in looks through them all: not with so many
    S.up = false;
    stand_lose(true);
    stand_stop();
}

// ---- the cursor, the key window, being active ----

static void t_cursor(void)
{
    stand_ready();
    uint32_t surface = program_surface(16, 32);
    stand_answer_all();
    size_t sent = S.sent_count;
    struct ws_client *c = S.client;
    static const struct ws_cursor bad[] = {
        {3, 0, 0, 0, 0},
        {WS_CURSOR_ARROW, 1, 0, 0, 0},
        {WS_CURSOR_HIDDEN, 0, 1, 0, 0},
        {2, 1, 0, 0, 0},
        {2, 1, 5, 0, 0},
        {2, 1, 3, 0, 0},
        {2, 1, 1, 16, 0},
        {2, 1, 1, 0, 32},
        {2, 1, 1, -1, 0},
        {2, 1, 2, 8, 0},
        {2, 1, 1, 0, INT32_MIN},
        {WS_CURSOR_ARROW, 0, 0, 0, 1},
    };
    CHECK(surface == 1);
    for (size_t i = 0; i < sizeof bad / sizeof bad[0]; i++)
        CHECK(ws_client_set_cursor(c, &bad[i]) == WS_ERR_INVALID);
    struct ws_cursor cursor = {WS_CURSOR_SURFACE, 9, 1, 0, 0};
    CHECK(ws_client_set_cursor(c, &cursor) == WS_ERR_NOT_FOUND);
    uint32_t large = program_surface(WS_CURSOR_SIDE_MAX + 1, 1);
    cursor.surface = large;
    CHECK(ws_client_set_cursor(c, &cursor) == WS_ERR_INVALID);
    stand_answer_all();
    CHECK(S.sent_count == sent + 1);

    cursor = (struct ws_cursor){WS_CURSOR_SURFACE, surface, 2, 7, 15};
    CHECK(ws_client_set_cursor(c, &cursor) == WS_OK);
    CHECK(!ws_client_surface_free(c, surface) && program_remove(surface) == WS_ERR_INVALID);
    // Wishes made while one is under way: only the last is sent.
    struct ws_cursor hidden = {.shape = WS_CURSOR_HIDDEN};
    struct ws_cursor arrow = {.shape = WS_CURSOR_ARROW};
    CHECK(ws_client_set_cursor(c, &arrow) == WS_OK);
    CHECK(ws_client_set_cursor(c, &hidden) == WS_OK);
    CHECK(S.sent_count == sent + 2);
    CHECK(!ws_client_surface_free(c, surface));
    stand_answer(WS_OK);
    CHECK(S.sent_count == sent + 3 && stand_sent(0)->u.cursor.shape == WS_CURSOR_HIDDEN);
    stand_answer_all();
    CHECK(!ws_client_surface_free(c, surface));
    stand_release();
    CHECK(ws_client_surface_free(c, surface) && program_told(WS_MSG_SURFACE_RELEASED, NULL));

    // It is there again after a restart, and so is a hidden one.
    CHECK(ws_client_set_cursor(c, &cursor) == WS_OK);
    stand_answer_all();
    restart();
    settled_check();
    CHECK(memcmp(&S.cursor, &cursor, sizeof cursor) == 0);
    CHECK(!ws_client_surface_free(c, surface));
    CHECK(ws_client_set_cursor(c, &hidden) == WS_OK);
    settled_check();
    CHECK(ws_client_surface_free(c, surface));
    restart();
    settled_check();
    CHECK(S.cursor.shape == WS_CURSOR_HIDDEN);
    // Refused: told, and with the serial it was sent with.
    CHECK(ws_client_set_cursor(c, &cursor) == WS_OK);
    uint32_t serial = stand_sent(0)->serial;
    program_forget();
    stand_answer(WS_ERR_NO_MEMORY);
    struct ws_message notice;
    CHECK(program_told(WS_MSG_REPLY, &notice) && notice.serial == serial);
    stand_stop();
}

static size_t sent_count_of(uint16_t type)
{
    size_t count = 0;
    for (size_t i = 0; i < S.sent_count; i++)
        count += S.sent[i].message.type == type;
    return count;
}

static void t_key_window(void)
{
    stand_ready();
    ws_window_id a = program_window();
    ws_window_id b = program_window();
    CHECK(ws_client_set_key_window(S.client, 5) == WS_ERR_NOT_FOUND);
    CHECK(ws_client_set_key_window(S.client, a) == WS_OK);
    stand_answer_all();
    CHECK(S.key == a);
    // Acknowledged or not, it is the key window again after a restart (finding 22).
    restart();
    settled_check();
    CHECK(S.key == a);
    CHECK(ws_client_set_key_window(S.client, b) == WS_OK);
    CHECK(ws_client_set_key_window(S.client, a) == WS_OK);
    CHECK(ws_client_set_key_window(S.client, b) == WS_OK);
    restart();
    settled_check();
    CHECK(S.key == b && sent_count_of(WS_MSG_SET_KEY_WINDOW) == 1);
    // Not once it was destroyed, or could not be restored.
    CHECK(program_change(op_destroy(b)) == WS_OK);
    settled_check();
    restart();
    settled_check();
    CHECK(S.key == 0 && sent_count_of(WS_MSG_SET_KEY_WINDOW) == 0);
    CHECK(ws_client_set_key_window(S.client, a) == WS_OK);
    settled_check();
    restart();
    stand_answer(WS_OK);
    stand_answer(WS_ERR_LIMIT);
    settled_check();
    CHECK(S.scene.count == 0 && sent_count_of(WS_MSG_SET_KEY_WINDOW) == 0);
    stand_stop();
}

// Findings 22 and 33.
static void t_activity(void)
{
    stand_ready();
    CHECK(ws_client_activate(S.client, true) == WS_OK);
    stand_answer_all();
    program_read();
    CHECK(S.told_active);
    // An active program is ready again after a restart, is active, and is not told so twice.
    restart();
    stand_answer_all();
    CHECK(ws_client_state(S.client) == WS_CLIENT_READY);
    CHECK(S.active && sent_count_of(WS_MSG_ACTIVATE) == 1);
    program_forget();
    CHECK(!program_told(WS_MSG_EVENT, NULL) && S.told_active);
    // Lost before the server answered.
    restart();
    stand_answer(WS_OK);
    restart();
    stand_answer_all();
    CHECK(S.active);
    // The server takes it away: nothing asks for it any more.
    stand_give(&(struct ws_message){.type = WS_MSG_DISPLAYS_CHANGED});
    S.active = false;
    CHECK(stand_event((struct ws_event){.type = WS_EVENT_APP_DEACTIVATED, .time_ns = 4}) == WS_OK);
    program_read();
    CHECK(!S.told_active);
    restart();
    stand_answer_all();
    CHECK(!S.active && sent_count_of(WS_MSG_ACTIVATE) == 0);

    // It stops while there is no server: it is told at once, and nothing is asked.
    CHECK(ws_client_activate(S.client, true) == WS_OK);
    stand_answer_all();
    program_read();
    CHECK(S.told_active);
    stand_lose(true);
    program_read();
    CHECK(S.told_active);
    CHECK(ws_client_activate(S.client, false) == WS_OK);
    program_read();
    CHECK(!S.told_active);
    stand_connect();
    stand_answer_all();
    CHECK(!S.active && sent_count_of(WS_MSG_ACTIVATE) == 0);
    // The same with the message lost on its way.
    CHECK(ws_client_activate(S.client, true) == WS_OK);
    stand_answer_all();
    program_read();
    CHECK(S.told_active && ws_client_activate(S.client, false) == WS_OK);
    restart();
    program_read();
    CHECK(!S.told_active);
    stand_answer_all();
    CHECK(sent_count_of(WS_MSG_ACTIVATE) == 0);
    // The answer came, but the event that follows it was lost.
    for (int on = 1; on >= 0; on--) {
        CHECK(ws_client_activate(S.client, on == 1) == WS_OK);
        struct ws_message yes = {.type = WS_MSG_REPLY, .serial = stand_sent(0)->serial};
        CHECK(stand_give(&yes) == WS_OK);
        restart();
        stand_answer_all();
        program_read();
        CHECK(S.active == (on == 1) && S.told_active == S.active);
        CHECK(sent_count_of(WS_MSG_ACTIVATE) == (size_t)on);
    }
    // An ask without an answer is asked again, and an old one is not (finding 33).
    CHECK(ws_client_activate(S.client, true) == WS_OK);
    restart();
    stand_answer_all();
    CHECK(S.active && ws_client_activate(S.client, false) == WS_OK);
    stand_answer_all();
    restart();
    stand_answer_all();
    program_read();
    CHECK(!S.active && !S.told_active);
    // Asked, told, and taken away again: the old wish is no reason to ask.
    CHECK(ws_client_activate(S.client, true) == WS_OK);
    stand_answer_all();
    S.active = false;
    CHECK(stand_event((struct ws_event){.type = WS_EVENT_APP_DEACTIVATED, .time_ns = 4}) == WS_OK);
    restart();
    stand_answer_all();
    program_read();
    CHECK(!S.active && !S.told_active && sent_count_of(WS_MSG_ACTIVATE) == 0);
    // The restore asks for it, the program changes its mind meanwhile, and the server refuses: the
    // ACTIVATE with 0 changes nothing there, so the client half says that it is over.
    CHECK(ws_client_activate(S.client, true) == WS_OK);
    stand_answer_all();
    program_read();
    CHECK(S.told_active);
    restart();
    while (stand_open() > 0 && sent_count_of(WS_MSG_ACTIVATE) == 0)
        stand_answer(WS_OK);
    CHECK(ws_client_activate(S.client, false) == WS_OK);
    while (stand_open() > 1)
        stand_answer(WS_OK);
    stand_answer(WS_ERR_NO_MEMORY);
    struct ws_message refusal;
    CHECK(program_told(WS_MSG_REPLY, &refusal) && refusal.u.reply.value == 0);
    stand_answer_all();
    program_read();
    CHECK(!S.active && !S.told_active);
    CHECK(ws_client_activate(S.client, true) == WS_OK);
    stand_answer_all();
    program_read();

    // The server refuses it after a restart: the program is told that it is over.
    CHECK(ws_client_activate(S.client, true) == WS_OK);
    stand_answer_all();
    restart();
    while (stand_open() > 0) {
        uint16_t type = S.sent[S.answered].message.type;
        stand_answer(type == WS_MSG_ACTIVATE ? WS_ERR_NO_MEMORY : WS_OK);
    }
    program_read();
    CHECK(!S.told_active);
    stand_stop();
}

// ---- events ----

static struct ws_event event_of(uint16_t type, ws_window_id window)
{
    return (struct ws_event){.type = type, .window = window, .time_ns = 100};
}

// All of them, in order, however many wait and whenever they are read (findings 26 and 27).
static void t_event_order(void)
{
    stand_ready();
    uint32_t read = 0;
    struct ws_message message;
    for (uint32_t i = 0; i < 9000; i++) {
        CHECK(stand_event(event_of(WS_EVENT_MOUSE_MOVED, 0)) == WS_OK);
        // Reads one for every two, then catches up now and then.
        for (uint32_t k = i % 1000 == 999 ? 2000 : i % 2; k > 0; k--) {
            if (!ws_client_next_notice(S.client, &message))
                break;
            CHECK(message.type == WS_MSG_EVENT && message.u.event.number == ++read);
        }
    }
    while (ws_client_next_notice(S.client, &message))
        CHECK(message.u.event.number == ++read);
    CHECK(read == 9000);
    // At the limit a message is not taken, and can be given again.
    for (uint32_t i = 0; i < WS_CLIENT_EVENTS_MAX; i++)
        CHECK(stand_event(event_of(WS_EVENT_SCROLL, 0)) == WS_OK);
    CHECK(stand_event(event_of(WS_EVENT_SCROLL, 0)) == WS_ERR_LIMIT);
    CHECK(stand_give(&(struct ws_message){.type = WS_MSG_DISPLAYS_CHANGED}) == WS_OK);
    CHECK(ws_client_next_notice(S.client, &message));
    CHECK(stand_event(event_of(WS_EVENT_SCROLL, 0)) == WS_OK);
    CHECK(stand_event(event_of(WS_EVENT_SCROLL, 0)) == WS_ERR_LIMIT);
    program_read();
    CHECK(S.notices[S.notice_count - 1].u.event.number == S.next_event);
    stand_stop();
}

static void t_visibility(void)
{
    stand_ready();
    ws_window_id a = program_window();
    ws_window_id b = program_window();
    struct ws_message seen = {.type = WS_MSG_VISIBILITY};
    seen.u.visibility.window = a;
    seen.u.visibility.visible = 1;
    CHECK(stand_give(&seen) == WS_OK);
    seen.u.visibility.window = b;
    CHECK(stand_give(&seen) == WS_OK);
    seen.u.visibility.window = a;
    seen.u.visibility.visible = 0;
    CHECK(stand_give(&seen) == WS_OK);
    seen.u.visibility.window = 99;
    CHECK(stand_give(&seen) == WS_OK);
    program_read(); // the last of each window, at the place of the last
    CHECK(S.notice_count == 2 && S.notices[0].u.visibility.window == b);
    CHECK(S.notices[1].u.visibility.window == a && S.notices[1].u.visibility.visible == 0);
    program_forget();
    // One that was not read is taken back when the window or the connection goes.
    seen.u.visibility.window = a;
    CHECK(stand_give(&seen) == WS_OK);
    CHECK(program_change(op_destroy(a)) == WS_OK);
    seen.u.visibility.window = b;
    CHECK(stand_give(&seen) == WS_OK);
    stand_lose(true);
    CHECK(!program_told(WS_MSG_VISIBILITY, NULL));
    stand_stop();
}

// What was down comes up, whatever its number, and nothing else does (finding 37).
static void t_holds(void)
{
    stand_ready();
    ws_window_id window = program_window();
    program_read();
    program_forget();
    struct ws_event event = event_of(WS_EVENT_MOUSE_ENTERED, window);
    CHECK(stand_event(event) == WS_OK);
    event = event_of(WS_EVENT_MOUSE_DOWN, window);
    event.click_count = 2;
    for (uint16_t button = 0; button < 12; button++) {
        event.button = button;
        event.x = button;
        CHECK(stand_event(event) == WS_OK);
    }
    event.type = WS_EVENT_MOUSE_UP;
    event.button = 3;
    CHECK(stand_event(event) == WS_OK);
    event = event_of(WS_EVENT_KEY_DOWN, window);
    event.key_code = 9;
    CHECK(stand_event(event) == WS_OK);
    CHECK(stand_event(event) == WS_OK); // it repeats: still one key
    event.key_code = 10;
    CHECK(stand_event(event) == WS_OK);
    event.type = WS_EVENT_KEY_UP;
    CHECK(stand_event(event) == WS_OK);
    event = event_of(WS_EVENT_MOUSE_DRAGGED, window);
    event.x = 40.5;
    event.y = 7;
    event.window_x = 30.5;
    event.window_y = 2;
    event.time_ns = 777;
    event.modifiers = WS_MOD_SHIFT;
    CHECK(stand_event(event) == WS_OK);
    program_read();
    program_forget();
    stand_lose(true);
    program_read();
    CHECK(S.downs == 0 && S.keys == 0 && S.entered == 0);
    CHECK(S.notice_count == 11 + 1 + 1);
    for (size_t i = 0; i < S.notice_count; i++) {
        const struct ws_event *up = &S.notices[i].u.event;
        CHECK(up->time_ns == 777 && up->click_count == 0 && up->window == window);
        CHECK(up->modifiers == WS_MOD_SHIFT);
        CHECK(up->type == WS_EVENT_KEY_UP || (up->x == 40.5 && up->window_x == 30.5));
    }
    CHECK(S.notices[S.notice_count - 1].u.event.type == WS_EVENT_MOUSE_EXITED);
    program_forget();
    stand_connect();
    stand_answer_all();
    stand_lose(true); // once
    CHECK(!program_told(WS_MSG_EVENT, NULL));
    // A window that is destroyed is not left.
    stand_connect();
    stand_answer_all();
    CHECK(stand_event(event_of(WS_EVENT_MOUSE_ENTERED, window)) == WS_OK);
    CHECK(program_change(op_destroy(window)) == WS_OK);
    program_read();
    program_forget();
    S.entered = 0;
    stand_lose(true);
    CHECK(!program_told(WS_MSG_EVENT, NULL));
    stand_stop();
}

// ---- the restore ----

static void t_restore(void)
{
    stand_ready();
    uint32_t surface[4];
    ws_window_id window[4];
    for (int i = 0; i < 4; i++)
        window[i] = shown(&surface[i]);
    ws_window_id plain = program_window(); // nothing of it differs from a new one
    CHECK(program_change(op_level(window[1], -3)) == WS_OK);
    CHECK(program_change(op_alpha(window[1], 0.25f)) == WS_OK);
    CHECK(program_change(op_flags(window[1], WS_WINDOW_SHADOW)) == WS_OK);
    CHECK(program_change(op_order(window[0], WS_PLACE_BELOW, FOREIGN)) == WS_OK);
    CHECK(program_change(op_order(window[2], WS_PLACE_OUT, 0)) == WS_OK);
    CHECK(program_change(op_destroy(window[3])) == WS_OK); // it stays away (finding 24)
    settled_check();
    CHECK(program_change(op_level(plain, 0)) == WS_OK);
    restart();
    CHECK(ws_client_state(S.client) == WS_CLIENT_GREETING);
    stand_answer(WS_OK);
    CHECK(ws_client_state(S.client) == WS_CLIENT_RESTORING);
    CHECK(S.sent_count == 1 + 4 + 4); // the HELLO, windows, surfaces
    CHECK(S.sent[4].message.type == WS_MSG_RESTORE_WINDOW &&
          S.sent[5].message.type == WS_MSG_ADD_SURFACE);
    for (int i = 0; i < 7; i++)
        stand_answer(WS_OK);
    CHECK(S.sent_count == 9 && ws_client_state(S.client) == WS_CLIENT_RESTORING);
    program_forget();
    stand_answer(WS_OK);
    CHECK(S.sent_count == 10 && ws_client_state(S.client) == WS_CLIENT_READY);
    CHECK(program_told(WS_MSG_DISPLAYS_CHANGED, NULL));
    // 3 bounds, 3 contents, level, alpha, flags, 2 orders, and in and out for the one that was
    // shown before. `plain` needs nothing.
    CHECK(stand_sent(0)->u.commit.count == 13);
    settled_check();
    CHECK(S.scene.count == 4 && S.scene.order[0] == window[1] && S.scene.order[1] == window[0]);
    CHECK(ws_client_window(S.client, plain)->client == S.number);

    // The same server, a new connection: numbers of the same epoch.
    stand_lose(false);
    stand_connect();
    settled_check();
    // Contents that waited at the loss come back whole (finding 37).
    CHECK(program_change(op_surface(window[2], surface[3], W, H)) == WS_OK);
    restart();
    settled_check();
    CHECK(scene_find(&S.scene, window[2])->surface == surface[3]);
    CHECK(S.refusals == 0);
    stand_stop();
}

// Changes made at any moment of a loss and a restore are part of it.
static void t_restore_changes(void)
{
    for (int moment = 0; moment < 8; moment++) {
        stand_ready();
        uint32_t surface[3];
        ws_window_id window[3];
        for (int i = 0; i < 3; i++)
            window[i] = shown(&surface[i]);
        program_commit();
        stand_lose(true);
        if (moment > 0)
            stand_connect();
        for (int i = 1; i < moment; i++)
            stand_answer(WS_OK);
        CHECK(program_change(op_destroy(window[1])) == WS_OK);
        CHECK(program_change(op_bounds(window[0], 50, 50, 5, 5)) == WS_OK);
        CHECK(program_change(op_order(window[0], WS_PLACE_ABOVE, 0)) == WS_OK);
        CHECK(program_change(op_surface(window[2], surface[0], W, H)) == WS_OK);
        CHECK(program_remove(surface[2]) == WS_OK);
        uint32_t more = program_surface(W, H);
        CHECK(program_change(op_surface(window[0], more, W, H)) == WS_OK);
        CHECK(ws_client_set_key_window(S.client, window[0]) == WS_OK);
        if (moment == 0)
            stand_connect();
        settled_check();
        CHECK(S.scene.count == 2 && S.key == window[0] && S.refusals == 0);
        CHECK(S.surface_count == 3);
        stand_stop();
    }
}

static void t_restore_refused(void)
{
    stand_ready();
    uint32_t surface[3];
    ws_window_id window[3];
    for (int i = 0; i < 3; i++)
        window[i] = shown(&surface[i]);
    settled_check();
    restart();
    stand_answer(WS_OK);
    stand_answer(WS_OK);
    stand_answer(WS_ERR_NOT_OWNER);
    CHECK(ws_client_window(S.client, window[1]) == NULL);
    CHECK(program_change(op_level(window[1], 1)) == WS_ERR_NOT_FOUND);
    struct ws_message gone;
    CHECK(program_told(WS_MSG_WINDOW_INFO, &gone));
    CHECK(gone.u.info.window == window[1] && gone.u.info.client == 0);
    settled_check();
    CHECK(S.scene.count == 2 && ws_client_surface_free(S.client, surface[1]));
    // The last commit of the restore is refused: a repair, and what was owed is paid.
    CHECK(program_change(op_level(window[0], 1)) == WS_OK);
    program_commit();
    restart();
    while (S.sent[S.answered].message.type != WS_MSG_COMMIT)
        stand_answer(WS_OK);
    CHECK(S.commit_count == 1);
    program_forget();
    stand_answer(WS_ERR_NO_MEMORY);
    struct ws_message paid;
    CHECK(program_told(WS_MSG_PRESENTED, &paid) && paid.u.presented.time_ns == 0);
    CHECK(S.commit_count == 0);
    CHECK(program_change(op_level(window[0], 2)) == WS_OK);
    settled_check();
    stand_stop();
}

// More than one commit holds, and never more than 256 messages at once (finding 29).
static void t_restore_large(void)
{
    enum { MANY = 1500 };
    static ws_window_id window[MANY];
    stand_ready();
    uint32_t surface = program_surface(W, H);
    for (int i = 0; i < MANY; i++) {
        window[i] = program_window();
        CHECK(program_change(op_bounds(window[i], i, 0, 5, 5)) == WS_OK);
        CHECK(program_change(op_surface(window[i], surface, W, H)) == WS_OK);
        uint32_t place = i % 3 == 0 ? WS_PLACE_BELOW : WS_PLACE_ABOVE;
        CHECK(program_change(op_order(window[i], place, 0)) == WS_OK);
        if (i % 300 == 299)
            stand_settle();
    }
    for (int i = 0; i < MANY; i += 100)
        CHECK(program_change(op_destroy(window[i])) == WS_OK);
    settled_check();
    uint32_t owed = 0;
    CHECK(program_change(op_level(window[1], 7)) == WS_OK);
    owed = program_commit();
    restart();
    stand_answer_all();
    CHECK(ws_client_state(S.client) == WS_CLIENT_READY && S.owed_count == 5);
    program_forget();
    for (uint64_t i = 1; i <= 4; i++)
        stand_present_one(i);
    CHECK(!program_told(WS_MSG_PRESENTED, NULL));
    stand_present_one(5);
    struct ws_message paid;
    CHECK(program_told(WS_MSG_PRESENTED, &paid));
    CHECK(paid.u.presented.commit_serial == owed && paid.u.presented.time_ns == 5);
    settled_check();
    // And a repair of all that.
    CHECK(program_change(op_level(window[2], 7)) == WS_OK);
    program_commit();
    stand_answer(WS_ERR_NO_MEMORY);
    settled_check();
    stand_stop();
}

// Every commit from before a loss is PRESENTED once (finding 30).
static void t_owed(void)
{
    stand_ready();
    ws_window_id window = program_window();
    size_t owed = 0;
    for (int round = 0; round < 40; round++) {
        bool ready = ws_client_state(S.client) == WS_CLIENT_READY;
        CHECK(program_change(op_level(window, round + 1)) == WS_OK);
        CHECK((program_commit() != 0) == ready);
        if (round % 3 == 0)
            stand_answer(WS_OK);
        ready = ws_client_state(S.client) == WS_CLIENT_READY;
        owed += ready;
        CHECK(program_change(op_flags(window, (uint32_t)round % 16)) == WS_OK);
        CHECK((program_commit() != 0) == ready);
        restart(); // with one that was accepted, or none
        for (int i = 0; i < round % 5; i++)
            stand_answer(WS_OK);
    }
    CHECK(owed > 10 && S.commit_count > owed);
    settled_check();
    CHECK(S.commit_count == 0);
    // A restore that has nothing to say pays at READY.
    CHECK(program_change(op_destroy(window)) == WS_OK);
    program_commit();
    restart();
    stand_answer_all();
    struct ws_message paid;
    program_forget();
    CHECK(program_told(WS_MSG_PRESENTED, &paid) && paid.u.presented.time_ns == 0);
    CHECK(S.commit_count == 0 && S.scene.count == 0);
    // Refused commits have no PRESENTED, before a loss or after.
    window = program_window();
    CHECK(program_change(op_level(window, 1)) == WS_OK);
    program_commit();
    stand_answer(WS_ERR_LIMIT);
    program_forget();
    restart();
    settled_check();
    CHECK(!program_told(WS_MSG_PRESENTED, NULL));
    stand_stop();
}

// ---- a script, broken at every place ----

// What a program does without looking at what became of it.
static void script(void)
{
    static ws_window_id window[4];
    uint32_t surface[4];
    for (int i = 0; i < 4; i++) {
        window[i] = 0;
        surface[i] = program_surface(W, H);
        uint32_t serial = 0;
        struct ws_message answer;
        if (ws_client_request(S.client, WS_MSG_CREATE_WINDOW, 0, &serial) != WS_OK)
            continue;
        stand_answer_all();
        if (!ws_client_take_reply(S.client, serial, &answer))
            continue; // its end comes with the loss
        if (answer.type != WS_MSG_REPLY || answer.u.reply.status != WS_OK)
            continue;
        window[i] = answer.u.reply.value;
        scene_add(&S.wished, window[i]);
        program_change(op_bounds(window[i], i, i, 20, 20));
        program_change(op_order(window[i], WS_PLACE_ABOVE, 0));
        if (surface[i] != 0)
            program_change(op_surface(window[i], surface[i], W, H));
        program_commit();
    }
    ws_client_set_key_window(S.client, window[1]);
    ws_client_activate(S.client, true);
    ws_client_set_cursor(S.client, &(struct ws_cursor){.shape = WS_CURSOR_HIDDEN});
    program_change(op_destroy(window[2]));
    program_remove(surface[2]);
    program_change(op_alpha(window[3], 0.5f));
    program_commit();
    stand_answer(WS_OK);
    if (surface[0] != 0)
        program_change(op_surface(window[3], surface[0], W, H));
    program_commit();
    stand_answer_all();
    stand_release();
}

// `send` fails at every message, in the first life and in the restore (finding 37).
static void t_send_fails(void)
{
    size_t broken = 0;
    for (long first = 0; first < 60; first++) {
        for (long second = -1; second < 14; second += 3) {
            stand_ready();
            S.sends_left = first;
            script();
            bool failed = !S.up;
            broken += failed;
            if (failed)
                CHECK(ws_client_state(S.client) == WS_CLIENT_OFFLINE);
            for (int again = 0; again < 2; again++) {
                stand_lose(true);
                S.sends_left = again == 0 ? second : -1;
                stand_connect();
                stand_answer_all();
                CHECK((ws_client_state(S.client) == WS_CLIENT_READY) == S.up);
            }
            settled_check();
            CHECK(S.refusals == 0 && S.active == S.told_active);
            stand_stop();
            if (!failed)
                break;
        }
    }
    CHECK(broken > 80);
}

// Each allocation fails once: nothing is lost by it but what was refused.
static void t_no_memory(void)
{
    long failing = 0;
    for (long n = 1; n < 1000; n++) {
        stand_ready();
        alloc_failed = false;
        alloc_countdown = n;
        script();
        if (!alloc_failed) {
            restart();
            stand_answer_all();
        }
        bool done = !alloc_failed;
        alloc_countdown = -1;
        settled_check();
        CHECK(ws_client_state(S.client) == WS_CLIENT_READY && S.refusals == 0);
        restart();
        settled_check();
        stand_stop();
        failing = n;
        if (done)
            break;
    }
    alloc_failed = false;
    CHECK(failing > 20 && failing < 1000);
    // A client that cannot be made.
    static const struct ws_client_host none;
    alloc_countdown = 1;
    CHECK(ws_client_create(&none) == NULL);
    alloc_countdown = -1;
}

// ---- what no server sends ----

static void t_nonsense(void)
{
    stand_ready();
    ws_window_id window = program_window();
    settled_check();
    program_forget();
    static const uint16_t types[] = {WS_MSG_WELCOME, WS_MSG_REPLY, WS_MSG_WINDOW_INFO,
                                     WS_MSG_DISPLAY_INFO, WS_MSG_WINDOW_CREATED};
    for (size_t i = 0; i < sizeof types / sizeof types[0]; i++) {
        struct ws_message message = {.type = types[i]};
        if (types[i] == WS_MSG_WELCOME) {
            message.u.welcome.version = WS_WIRE_VERSION;
            message.u.welcome.client = 1;
            message.u.welcome.epoch = 7;
        }
        if (types[i] == WS_MSG_WINDOW_CREATED)
            message.u.ticket.window = 9;
        if (types[i] == WS_MSG_DISPLAY_INFO)
            message.u.display = (struct ws_display){1, {0, 0, 1, 1}, 1, 60000};
        for (uint32_t serial = 0; serial < 3; serial++) {
            message.serial = serial;
            uint8_t bytes[256];
            size_t length = ws_wire_encode(&message, bytes, sizeof bytes);
            if (length != 0)
                CHECK(ws_client_receive(S.client, bytes, length) == WS_ERR_INVALID);
        }
    }
    struct ws_message presented = {.type = WS_MSG_PRESENTED};
    presented.u.presented.commit_serial = 3;
    presented.u.presented.time_ns = 1;
    CHECK(stand_give(&presented) == WS_ERR_INVALID); // nobody waits for it
    // The answer to a later message first, or of another kind.
    CHECK(program_change(op_level(window, 1)) == WS_OK);
    uint32_t first = program_commit();
    program_surface(1, 1);
    struct ws_message reply = {.type = WS_MSG_REPLY, .serial = first + 1};
    CHECK(stand_give(&reply) == WS_ERR_INVALID);
    struct ws_message info = {.type = WS_MSG_WINDOW_INFO, .serial = first};
    info.u.info.window = window;
    CHECK(stand_give(&info) == WS_ERR_INVALID);
    // Not whole, too long, another version, a client's message.
    uint8_t bytes[64];
    size_t length = ws_wire_encode(&reply, bytes, sizeof bytes);
    for (size_t i = 0; i < length; i++)
        CHECK(ws_client_receive(S.client, bytes, i) == WS_ERR_TRUNCATED);
    bytes[8] = 0xff;
    bytes[10] = 0xff; // a length above the wire's limit is no "later"
    CHECK(ws_client_receive(S.client, bytes, length) == WS_ERR_INVALID);
    struct ws_message hello = {.type = WS_MSG_LIST_DISPLAYS, .serial = first};
    CHECK(stand_give(&hello) == WS_ERR_INVALID);
    CHECK(S.notice_count == 0 && !program_told(WS_MSG_EVENT, NULL));
    settled_check();
    // The number of a window there is.
    uint32_t serial;
    CHECK(ws_client_request(S.client, WS_MSG_CREATE_WINDOW, 0, &serial) == WS_OK);
    struct ws_message created = {.type = WS_MSG_WINDOW_CREATED, .serial = serial};
    created.u.ticket.window = window;
    CHECK(stand_give(&created) == WS_ERR_INVALID);
    stand_answer_all();
    stand_stop();
    // A WELCOME that is none.
    stand_start();
    stand_connect();
    struct ws_message welcome = {.type = WS_MSG_WELCOME, .serial = stand_sent(0)->serial};
    welcome.u.welcome.version = WS_WIRE_VERSION;
    welcome.u.welcome.epoch = 7;
    uint8_t other[128];
    length = ws_wire_encode(&welcome, other, sizeof other);
    if (length != 0)
        CHECK(ws_client_receive(S.client, other, length) == WS_ERR_INVALID);
    CHECK(ws_client_state(S.client) == WS_CLIENT_GREETING);
    stand_stop();
}

int main(void)
{
    t_greeting();
    t_refused();
    t_requests();
    t_request_limits();
    t_no_leak();
    t_changes();
    t_change_limit();
    t_commit_limit();
    t_repair();
    t_surface_checks();
    t_surface_turns();
    t_surface_release();
    t_surface_remove();
    t_surface_refused();
    t_surface_limit();
    t_cursor();
    t_key_window();
    t_activity();
    t_event_order();
    t_visibility();
    t_holds();
    t_restore();
    t_restore_changes();
    t_restore_refused();
    t_restore_large();
    t_owed();
    t_send_fails();
    t_no_memory();
    t_nonsense();
    printf("skylight_client: %lu checks, %lu failed\n", checks, failures);
    return failures != 0;
}
