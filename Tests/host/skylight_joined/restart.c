// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// The windows of two programs lie between each other, all at one level. The server dies, again and
// again, and the programs come back in any order and at any time: each window is where it was
// (ADR-666).
//   restart [rounds]

#include "wires.h"

#define WINDOWS (PROGRAMS * PROGRAM_WINDOWS)

static uint64_t state = 1;

static uint32_t any(uint32_t below)
{
    state ^= state << 13;
    state ^= state >> 7;
    state ^= state << 17;
    return (uint32_t)(state >> 32) % below;
}

struct order {
    ws_window_id windows[WINDOWS];
    size_t count;
};

static struct order order_now(void)
{
    struct order order = {0};
    picture_check();
    struct ws_message answer = ask(M.witness, request(WS_MSG_LIST_WINDOWS));
    CHECK(answer.type == WS_MSG_REPLY && answer.u.reply.status == WS_OK);
    order.count = answer.u.reply.value;
    CHECK(order.count <= WINDOWS);
    for (size_t i = 0; i < order.count && i < WINDOWS; i++) {
        CHECK(mail_take(M.witness, WS_MSG_WINDOW_INFO, &answer));
        order.windows[i] = answer.u.info.window;
    }
    return order;
}

static bool order_is(const struct order *expected)
{
    const struct order now = order_now();
    const bool same = now.count == expected->count &&
                      memcmp(now.windows, expected->windows, sizeof now.windows) == 0;
    if (!same) {
        for (size_t i = 0; i < expected->count && i < WINDOWS; i++)
            fprintf(stderr, "  %08x, now %08x\n", expected->windows[i], now.windows[i]);
    }
    return same;
}

// Their windows in turn, the first of P[0] at the back.
static void windows_make(void)
{
    for (size_t i = 0; i < WINDOWS; i++) {
        struct program *p = &P[i % PROGRAMS];
        struct program_surface *pair[2] = {program_surface(p, 20, 16), program_surface(p, 20, 16)};
        const ws_window_id window = p->windows[i / PROGRAMS] = program_window(p);
        program_change(p, op_bounds(window, 2 + (int32_t)i * 5, 3 + (int32_t)i * 3, 20, 16));
        program_change(p, op_order(window, WS_PLACE_ABOVE, 0));
        program_draw(p, window, pair, 0xFF102030u * (uint32_t)(i + 1) | 0xFF000000u, 0);
        carry();
    }
}

// The one that was active is so again when it is back.
static bool active_is(size_t program)
{
    UNTIL(all_ready());
    return P[program].active && !P[1 - program].active && M.active == program_peer(&P[program])->id;
}

static void late(void)
{
    for (size_t k = 0; k < PROGRAMS * PROGRAMS; k++) {
        const size_t i = k % PROGRAMS, active = k / PROGRAMS; // i comes last
        programs_start();
        windows_make();
        const struct order before = order_now();
        CHECK(before.count == WINDOWS);
        CHECK(ws_client_activate(P[active].client, true) == WS_OK);
        carry();
        CHECK(active_is(active));
        for (int again = 0; again < 3; again++) {
            server_ends();
            program_returns(&P[1 - i]);
            carry();
            CHECK(order_now().count == PROGRAM_WINDOWS);
            program_returns(&P[i]);
            carry();
            CHECK(order_is(&before));
            CHECK(active_is(active));
        }
        programs_stop();
    }
}

// Beside windows of its own only: where one is beside another program's, a program does not know
// (ws_client_change).
static void wander(void)
{
    struct program *p = &P[any(PROGRAMS)];
    const ws_window_id window = p->windows[any(PROGRAM_WINDOWS)];
    const ws_window_id beside = p->windows[any(PROGRAM_WINDOWS)];
    const uint32_t place = any(8) == 0   ? WS_PLACE_OUT
                           : any(2) == 0 ? WS_PLACE_ABOVE
                                         : WS_PLACE_BELOW;
    const bool alone = place == WS_PLACE_OUT || beside == window || any(2) == 0 ||
                       ws_client_window(p->client, beside)->on_screen == 0;
    program_change(p, op_order(window, place, alone ? 0 : beside));
    program_commit(p);
}

static void round_play(void)
{
    for (uint32_t i = any(6); i > 0; i--)
        wander();
    carry();
    const struct order before = order_now();
    for (uint32_t deaths = 1 + any(3); deaths > 0; deaths--) {
        server_ends();
        const size_t first = any(PROGRAMS);
        if (deaths > 1 && any(4) == 0)
            continue;
        program_returns(&P[first]);
        carry_most(any(40));
        if (deaths > 1 && any(3) == 0)
            continue;
        program_returns(&P[1 - first]);
        carry_most(any(80));
    }
    carry();
    CHECK(order_is(&before));
}

int main(int count, char **arguments)
{
    const unsigned long rounds = count > 1 ? strtoul(arguments[1], NULL, 10) : 4000;
    late();
    for (unsigned long i = 0; i < rounds && failures < 20; i++) {
        if (i % 40 == 0) { // before the epochs end
            programs_start();
            windows_make();
        }
        round_play();
        if (i % 40 == 39 || i + 1 == rounds || failures >= 20)
            programs_stop();
    }
    printf("skylight_joined: %lu rounds of restarts: %lu checks, %lu failed\n", rounds, checks,
           failures);
    return failures != 0;
}
