// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// Whole lives of a client from a string of bytes: a program that changes, draws, creates and
// removes; a server that answers late, refuses, sends input and nonsense, dies and comes back;
// a transport that fails; allocations that fail. stand.c checks every message and notice. At the
// end the server must have exactly what the program wished, and the program every answer.

#include <stdio.h>

#include "stand.h"

#define WINDOWS 12u
#define SURFACES 6u
#define ASKED 8u
#define STEPS_MAX 1500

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

struct known_surface {
    uint32_t number; // 0 for none
    uint32_t width;
    uint32_t height;
};

static ws_window_id windows[WINDOWS];
static struct known_surface surfaces[SURFACES];
static uint32_t asked[ASKED]; // serials of requests whose answer was not taken
static uint16_t asked_type[ASKED];
static ws_window_id under;       // the pointer, as the server knows it
static unsigned long reached[5]; // sessions' steps in each state

static ws_window_id some_window(struct reader *in)
{
    uint32_t at = next(in, WINDOWS + 2);
    return at < WINDOWS ? windows[at] : at == WINDOWS ? 0 : FOREIGN;
}

static struct ws_op some_op(struct reader *in)
{
    ws_window_id window = some_window(in);
    switch (next(in, 9)) {
    case 0:
        return op_level(window, (int32_t)next(in, 5) - 2);
    case 1:
        return op_alpha(window, (float)next(in, 7) / 4.0f - 0.25f);
    case 2:
        return op_flags(window, next(in, 17)); // 16 is none
    case 3:
        return next(in, 3) == 0 ? op_destroy(window) : op_bounds(window, 0, 0, 0, 0);
    case 4:
        return op_bounds(window, (int32_t)next(in, 200) - 100, (int32_t)next(in, 200),
                         (int32_t)next(in, 90) - 1, (int32_t)next(in, 90));
    case 5:
    case 6: {
        const struct known_surface *surface = &surfaces[next(in, SURFACES)];
        if (surface->number == 0)
            return op_surface(window, 0, 0, 0);
        struct ws_op op = op_surface(window, surface->number, surface->width, surface->height);
        if (next(in, 2) == 0)
            op.u.contents.damage = (struct ws_rect){(int32_t)next(in, 4), 0, 1, 1};
        return op;
    }
    default: {
        uint32_t place = next(in, 3);
        ws_window_id beside = place == WS_PLACE_OUT || next(in, 2) == 0 ? 0 : some_window(in);
        // For a client a window that is gone looks like another client's: the server refuses it.
        if (beside != FOREIGN && beside != 0 && ws_client_window(S.client, beside) == NULL)
            S.refused = true;
        return op_order(window, place, beside);
    }
    }
}

static void window_learn(ws_window_id window)
{
    if (ws_client_window(S.client, window) == NULL)
        return; // it could not be restored before the program asked for its number
    scene_add(&S.wished, window);
    for (size_t i = 0; i < WINDOWS; i++) {
        if (windows[i] == 0) {
            windows[i] = window;
            return;
        }
    }
    if (program_change(op_destroy(window)) == WS_ERR_LIMIT) { // no place for it: it goes again
        program_commit();
        program_change(op_destroy(window));
    }
}

static void answers_take(void)
{
    struct ws_message answer;
    for (size_t i = 0; i < ASKED; i++) {
        if (asked[i] == 0 || !ws_client_take_reply(S.client, asked[i], &answer))
            continue;
        asked[i] = 0;
        if (asked_type[i] != WS_MSG_CREATE_WINDOW || answer.u.reply.status != WS_OK)
            continue;
        CHECK(answer.type == WS_MSG_REPLY);
        window_learn(answer.u.reply.value);
    }
}

static void program_step(struct reader *in)
{
    static const uint16_t types[] = {WS_MSG_CREATE_WINDOW, WS_MSG_CREATE_WINDOW,
                                     WS_MSG_QUERY_WINDOW, WS_MSG_LIST_WINDOWS,
                                     WS_MSG_LIST_DISPLAYS};
    uint32_t at;
    switch (next(in, 10)) {
    case 0:
        at = next(in, ASKED);
        if (asked[at] != 0)
            break;
        asked_type[at] = types[next(in, 5)];
        ws_client_request(S.client, asked_type[at], next(in, 2), &asked[at]);
        break;
    case 1: {
        struct known_surface *surface = &surfaces[next(in, SURFACES)];
        if (surface->number != 0) {
            // It is unknown when the server refused it; the program may not know that yet.
            if (program_remove(surface->number) != WS_ERR_INVALID)
                surface->number = 0;
            break;
        }
        surface->width = 4 + next(in, 4) * 4;
        surface->height = 4 + next(in, 2) * 4;
        surface->number = program_surface(surface->width, surface->height);
        break;
    }
    case 2: {
        struct ws_cursor cursor = {.shape = next(in, 2)};
        const struct known_surface *surface = &surfaces[next(in, SURFACES)];
        if (next(in, 2) == 0 && surface->number != 0)
            cursor = (struct ws_cursor){WS_CURSOR_SURFACE, surface->number, 1 + next(in, 4), 1, 0};
        ws_client_set_cursor(S.client, &cursor);
        break;
    }
    case 3:
        ws_client_set_key_window(S.client, some_window(in));
        break;
    case 4:
        ws_client_activate(S.client, next(in, 2) == 1);
        break;
    case 5:
        program_commit();
        break;
    default:
        for (uint32_t i = 1 + next(in, 5); i > 0; i--) {
            struct ws_op op = some_op(in);
            if (program_change(op) != WS_OK || op.kind != WS_OP_DESTROY)
                continue;
            for (size_t k = 0; k < WINDOWS; k++) {
                if (windows[k] == op.window)
                    windows[k] = 0;
            }
            if (S.entered == op.window)
                S.entered = 0; // nobody says that it was left
        }
        break;
    }
}

static void lose(bool restart)
{
    under = 0;
    stand_lose(restart);
}

static void input_some(struct reader *in)
{
    struct ws_event event = {.type = (uint16_t)(1 + next(in, WS_EVENT_FLAGS_CHANGED)),
                             .time_ns = 50 + S.next_event};
    event.button = (uint16_t)next(in, 12);
    event.key_code = (uint16_t)next(in, 5);
    event.x = next(in, 90);
    if (scene_find(&S.scene, under) == NULL)
        under = 0;
    event.window = under;
    if (event.type == WS_EVENT_MOUSE_ENTERED) {
        if (S.scene.count == 0 || under != 0)
            return;
        event.window = S.scene.windows[next(in, 200) % S.scene.count].id;
    }
    else if (event.type == WS_EVENT_MOUSE_EXITED && under == 0) {
        return;
    }
    // One that the program destroyed, or never knew, is no use to look at here.
    if (event.window != 0 && ws_client_window(S.client, event.window) == NULL)
        return;
    if (stand_event(event) != WS_OK)
        return;
    if (event.type == WS_EVENT_MOUSE_ENTERED)
        under = event.window;
    else if (event.type == WS_EVENT_MOUSE_EXITED)
        under = 0;
}

static void nonsense(struct reader *in)
{
    uint8_t bytes[96];
    struct ws_message message = {.type = (uint16_t)(WS_MSG_WELCOME + next(in, 10))};
    message.serial = next(in, 3) == 0 ? 0 : 0x40000000u + next(in, 9); // of no message
    size_t length = ws_wire_encode(&message, bytes, sizeof bytes);
    if (length == 0 || next(in, 3) == 0) {
        length = next(in, sizeof bytes);
        for (size_t i = 0; i < length; i++)
            bytes[i] = (uint8_t)next(in, 256);
    }
    bool harmless = message.type == WS_MSG_DISPLAYS_CHANGED || message.type == WS_MSG_VISIBILITY ||
                    message.type == WS_MSG_SURFACE_RELEASED;
    enum ws_status status = ws_client_receive(S.client, bytes, length);
    CHECK(status != WS_ERR_LIMIT && (status != WS_OK || harmless));
}

static void step(struct reader *in)
{
    static const enum ws_status refusals[] = {WS_ERR_NO_MEMORY, WS_ERR_LIMIT, WS_ERR_INVALID};
    enum ws_client_state state = ws_client_state(S.client);
    reached[state]++;
    switch (next(in, 24)) {
    case 0:
        if (S.up)
            stand_answer(S.sent_count == 1 ? WS_OK : refusals[next(in, 3)]);
        break;
    case 1:
    case 2:
    case 3:
    case 4:
        for (uint32_t i = 1 + next(in, 6); i > 0; i--)
            stand_answer(WS_OK);
        break;
    case 5:
        stand_present_one(20 + next(in, 9));
        break;
    case 6:
        if (next(in, 3) == 0)
            stand_present(7);
        else
            stand_release();
        break;
    case 7:
    case 8:
        if (state == WS_CLIENT_RESTORING || state == WS_CLIENT_READY)
            input_some(in);
        break;
    case 9:
        if (next(in, 3) == 0)
            lose(next(in, 3) != 0);
        break;
    case 10:
        if (next(in, 4) == 0)
            S.sends_left = next(in, 20);
        break;
    case 11:
        alloc_countdown = 1 + (long)next(in, 12);
        break;
    case 12:
        program_read();
        program_forget();
        break;
    case 13:
        if (state != WS_CLIENT_OFFLINE)
            nonsense(in);
        break;
    default:
        if (state == WS_CLIENT_OFFLINE) {
            if (next(in, 4) != 0) {
                program_step(in); // while there is no server
                break;
            }
            lose(false); // `send` may have failed
            S.sends_left = -1;
            stand_connect();
            break;
        }
        program_step(in);
        break;
    }
    answers_take();
}

static void session(const uint8_t *bytes, size_t length)
{
    struct reader in = {bytes, length};
    memset(windows, 0, sizeof windows);
    memset(surfaces, 0, sizeof surfaces);
    memset(asked, 0, sizeof asked);
    alloc_failed = false;
    under = 0;
    stand_start();
    stand_connect();
    for (int i = 0; i < STEPS_MAX && in.length > 0; i++)
        step(&in);
    alloc_countdown = -1;
    S.sends_left = -1;
    if (next(&in, 2) == 0 || !S.up) {
        lose(true);
        stand_connect();
    }
    stand_settle();
    answers_take();
    stand_settle();
    CHECK(ws_client_state(S.client) == WS_CLIENT_READY);
    CHECK(scene_same(&S.scene, &S.wished));
    CHECK(S.commit_count == 0);
    CHECK(S.active == S.told_active);
    for (size_t i = 0; i < ASKED; i++)
        CHECK(asked[i] == 0);
    for (size_t i = 0; i < SURFACES; i++) {
        uint32_t number = surfaces[i].number;
        bool shown = scene_shows(&S.wished, number) || S.cursor.surface == number;
        if (number != 0 && ws_client_surface_free(S.client, number))
            CHECK(!shown);
        else if (number != 0 && shown)
            CHECK(program_remove(number) == WS_ERR_INVALID);
        else if (number != 0) // neither free nor shown: the server refused it
            CHECK(program_remove(number) == WS_ERR_NOT_FOUND);
    }
    stand_stop();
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
    // It is of use only when it comes to where the faults were.
    for (size_t i = 0; i < WS_CLIENT_REFUSED; i++)
        CHECK(reached[i] > (unsigned long)count);
    printf("skylight_client fuzz: %ld sessions, %lu checks; steps offline %lu, greeting %lu, "
           "restoring %lu, ready %lu\n",
           count, checks, reached[0], reached[1], reached[2], reached[3]);
    return failures != 0;
}
#else
int LLVMFuzzerTestOneInput(const uint8_t *bytes, size_t length);
int LLVMFuzzerTestOneInput(const uint8_t *bytes, size_t length)
{
    session(bytes, length);
    return 0;
}
#endif
