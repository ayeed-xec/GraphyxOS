// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

/*
 * Host suite for the window-server frame pacer. Every expected value comes from
 * ws_pacer.h, the window-server claims or the small 128-bit reference below.
 * The same file builds the libFuzzer target (and its standalone fallback) when
 * WS_PACER_FUZZ is defined.
 */
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ws_pacer.h"

static uint64_t ref_next_vsync(uint64_t refresh, uint64_t last, uint64_t now)
{
    unsigned __int128 v;

    if (now < last)
        return last;
    v = (unsigned __int128)last +
        ((unsigned __int128)(now - last) / refresh + 1) * refresh;
    return v > (unsigned __int128)UINT64_MAX ? UINT64_MAX : (uint64_t)v;
}

static uint64_t ref_wake(uint64_t target, uint64_t budget)
{
    if (target == 0)
        return 0;
    if (target <= budget)
        return 1;
    return target - budget;
}

static uint32_t ref_divisor(uint32_t hz, uint32_t asked)
{
    if (asked == 0 || hz < asked)
        return 1;
    return hz / asked;
}

static uint64_t ref_vsync_target(uint64_t refresh, uint64_t target, uint64_t report)
{
    unsigned __int128 steps;
    unsigned __int128 v;

    if (target == 0)
        return 0;
    if (target <= report) {
        steps = 1;
    } else {
        unsigned __int128 diff = (unsigned __int128)target - report;
        unsigned __int128 rem = diff % refresh;

        steps = diff / refresh;
        if (rem * 2 > refresh)
            steps++;
        if (steps == 0)
            steps = 1;
    }
    v = (unsigned __int128)report + steps * refresh;
    return v > (unsigned __int128)UINT64_MAX ? UINT64_MAX : (uint64_t)v;
}

static uint64_t ref_damage(uint64_t refresh, uint64_t budget, uint64_t last, uint64_t composed,
                           uint64_t now)
{
    unsigned __int128 v;
    unsigned __int128 threshold;

    if (now < last)
        v = last;
    else
        v = (unsigned __int128)last +
            ((unsigned __int128)(now - last) / refresh + 1) * refresh;
    if (v - now < budget)
        v += refresh;
    if (composed != 0) {
        threshold = (unsigned __int128)composed + refresh / 2;
        if (v <= threshold)
            v = (unsigned __int128)last +
                ((threshold - last) / refresh + 1) * refresh;
    }
    return v > (unsigned __int128)UINT64_MAX ? UINT64_MAX : (uint64_t)v;
}

static uint64_t ref_begin(uint64_t refresh, uint64_t budget, uint64_t last, uint64_t *composed,
                          uint64_t *target, uint64_t now)
{
    uint64_t promised = *target;
    uint64_t result;

    if (promised == 0)
        return 0;
    if (now < promised && promised - now > budget)
        return 0;
    if (now < promised)
        result = promised;
    else
        result = ref_next_vsync(refresh, last, now);
    *target = 0;
    *composed = result;
    return result;
}

#ifndef WS_PACER_FUZZ

static unsigned long checks;

#define CHECK(cond)                                                                                \
    do {                                                                                           \
        checks++;                                                                                  \
        if (!(cond)) {                                                                             \
            fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);                        \
            exit(1);                                                                               \
        }                                                                                          \
    } while (0)

static void make_pacer(struct ws_pacer *p, uint64_t refresh, uint64_t budget, uint64_t first)
{
    memset(p, 0, sizeof(*p));
    CHECK(ws_pacer_init(p, refresh, budget, first) == WS_OK);
}

static void vsync(struct ws_pacer *p, uint64_t t)
{
    ws_pacer_vsync(p, t, t);
}

static uint64_t rng_state = UINT64_C(0x9E3779B97F4A7C15);

static uint32_t rnd32(void)
{
    uint64_t x = rng_state;

    x ^= x << 13;
    x ^= x >> 7;
    x ^= x << 17;
    rng_state = x;
    return (uint32_t)(x >> 32);
}

static void test_init(void)
{
    struct ws_pacer p;
    struct ws_pacer saved;

    memset(&p, 0xA5, sizeof(p));
    saved = p;
    CHECK(ws_pacer_init(&p, 0, 0, 10) == WS_ERR_INVALID);
    CHECK(memcmp(&p, &saved, sizeof(p)) == 0);
    CHECK(ws_pacer_init(&p, 0, 5, 10) == WS_ERR_INVALID);
    CHECK(memcmp(&p, &saved, sizeof(p)) == 0);
    CHECK(ws_pacer_init(&p, 100, 100, 10) == WS_ERR_INVALID);
    CHECK(memcmp(&p, &saved, sizeof(p)) == 0);
    CHECK(ws_pacer_init(&p, 100, 0, 10) == WS_ERR_INVALID);
    CHECK(memcmp(&p, &saved, sizeof(p)) == 0);
    CHECK(ws_pacer_init(&p, 100, 101, 10) == WS_ERR_INVALID);
    CHECK(memcmp(&p, &saved, sizeof(p)) == 0);
    CHECK(ws_pacer_init(&p, 100, UINT64_MAX, 10) == WS_ERR_INVALID);
    CHECK(memcmp(&p, &saved, sizeof(p)) == 0);

    CHECK(ws_pacer_init(&p, 100, 99, 1234) == WS_OK);
    CHECK(p.refresh_ns == 100);
    CHECK(p.budget_ns == 99);
    CHECK(p.last_vsync_ns == 1234);
    CHECK(p.composed_vsync == 0);
    CHECK(p.target_vsync == 0);

    CHECK(ws_pacer_init(&p, 2, 1, 0) == WS_OK);
    CHECK(p.refresh_ns == 2 && p.budget_ns == 1 && p.last_vsync_ns == 0);
    CHECK(p.composed_vsync == 0 && p.target_vsync == 0);
}

static void test_next_vsync(void)
{
    struct ws_pacer p;
    uint64_t last;
    uint64_t refresh = 10;

    make_pacer(&p, 100, 10, 1000);
    CHECK(ws_pacer_next_vsync(&p, 0) == 1000);
    CHECK(ws_pacer_next_vsync(&p, 999) == 1000);
    CHECK(ws_pacer_next_vsync(&p, 1000) == 1100);
    CHECK(ws_pacer_next_vsync(&p, 1001) == 1100);
    CHECK(ws_pacer_next_vsync(&p, 1099) == 1100);
    CHECK(ws_pacer_next_vsync(&p, 1100) == 1200);
    CHECK(ws_pacer_next_vsync(&p, 1150) == 1200);
    CHECK(ws_pacer_next_vsync(&p, 2000) == 2100);
    CHECK(ws_pacer_next_vsync(&p, UINT64_MAX) == UINT64_MAX);
    CHECK(p.last_vsync_ns == 1000);

    last = UINT64_MAX - 25;
    make_pacer(&p, refresh, 1, last);
    CHECK(ws_pacer_next_vsync(&p, last) == UINT64_MAX - 15);
    CHECK(ws_pacer_next_vsync(&p, UINT64_MAX - 15) == UINT64_MAX - 5);
    CHECK(ws_pacer_next_vsync(&p, UINT64_MAX - 5) == UINT64_MAX);
    CHECK(ws_pacer_next_vsync(&p, UINT64_MAX) == UINT64_MAX);

    last = UINT64_MAX - 10;
    make_pacer(&p, refresh, 1, last);
    CHECK(ws_pacer_next_vsync(&p, last) == UINT64_MAX);
    CHECK(ws_pacer_next_vsync(&p, UINT64_MAX - 1) == UINT64_MAX);

    make_pacer(&p, 2, 1, 0);
    CHECK(ws_pacer_next_vsync(&p, 0) == 2);
    CHECK(ws_pacer_next_vsync(&p, UINT64_MAX - 1) == UINT64_MAX);
    CHECK(ws_pacer_next_vsync(&p, UINT64_MAX) == UINT64_MAX);

    make_pacer(&p, 10, 1, 0);
    CHECK(ws_pacer_next_vsync(&p, UINT64_MAX) == UINT64_MAX);
}

static void test_divisor(void)
{
    CHECK(ws_pacer_divisor(60, 60) == 1);
    CHECK(ws_pacer_divisor(60, 30) == 2);
    CHECK(ws_pacer_divisor(60, 24) == 2);
    CHECK(ws_pacer_divisor(60, 0) == 1);
    CHECK(ws_pacer_divisor(60, 120) == 1);
    CHECK(ws_pacer_divisor(120, 24) == 5);
    CHECK(ws_pacer_divisor(120, 50) == 2);
    CHECK(ws_pacer_divisor(0, 5) == 1);

    CHECK(ws_pacer_divisor(120, 60) == 2);
    CHECK(ws_pacer_divisor(120, 30) == 4);
    CHECK(ws_pacer_divisor(60, 15) == 4);
    CHECK(ws_pacer_divisor(60, 1) == 60);
    CHECK(ws_pacer_divisor(120, 119) == 1);
    CHECK(ws_pacer_divisor(0, 0) == 1);
    CHECK(ws_pacer_divisor(1, 1) == 1);
    CHECK(ws_pacer_divisor(120, 0) == 1);
    CHECK(ws_pacer_divisor(100, 30) == 3);
    CHECK(ws_pacer_divisor(240, 24) == 10);
}

static void test_wake_time(void)
{
    struct ws_pacer p;
    uint64_t target;

    memset(&p, 0, sizeof(p));
    p.refresh_ns = 1000;
    p.budget_ns = 200;
    CHECK(ws_pacer_wake_time(&p) == 0);
    p.target_vsync = 1000;
    CHECK(ws_pacer_wake_time(&p) == 800);
    p.target_vsync = 1500;
    CHECK(ws_pacer_wake_time(&p) == 1300);
    p.target_vsync = 200;
    CHECK(ws_pacer_wake_time(&p) == 1);
    p.target_vsync = 100;
    CHECK(ws_pacer_wake_time(&p) == 1);
    p.target_vsync = 1;
    CHECK(ws_pacer_wake_time(&p) == 1);
    p.budget_ns = 0;
    p.target_vsync = 1;
    CHECK(ws_pacer_wake_time(&p) == 1);
    p.target_vsync = 2;
    CHECK(ws_pacer_wake_time(&p) == 2);
    p.budget_ns = 10;
    p.target_vsync = UINT64_MAX;
    CHECK(ws_pacer_wake_time(&p) == UINT64_MAX - 10);
    p.target_vsync = 10;
    CHECK(ws_pacer_wake_time(&p) == 1);
    p.target_vsync = 11;
    CHECK(ws_pacer_wake_time(&p) == 1);
    p.target_vsync = 12;
    CHECK(ws_pacer_wake_time(&p) == 2);

    make_pacer(&p, 100, 30, 30);
    target = ws_pacer_damage(&p, 0);
    CHECK(target == 30);
    CHECK(ws_pacer_wake_time(&p) == 1);
}

static void test_damage_basic(void)
{
    struct ws_pacer p;

    make_pacer(&p, 1000, 200, 10000);
    CHECK(ws_pacer_damage(&p, 5000) == 10000);
    CHECK(p.target_vsync == 10000);
    CHECK(ws_pacer_wake_time(&p) == 9800);
    CHECK(ws_pacer_damage(&p, 6000) == 10000);
    CHECK(p.target_vsync == 10000);
    CHECK(p.composed_vsync == 0);

    make_pacer(&p, 1000, 200, 10000);
    CHECK(ws_pacer_damage(&p, 9700) == 10000);
    make_pacer(&p, 1000, 200, 10000);
    CHECK(ws_pacer_damage(&p, 9800) == 10000);
    make_pacer(&p, 1000, 200, 10000);
    CHECK(ws_pacer_damage(&p, 9801) == 11000);
    make_pacer(&p, 1000, 200, 10000);
    CHECK(ws_pacer_damage(&p, 10000) == 11000);
    make_pacer(&p, 1000, 200, 10000);
    CHECK(ws_pacer_damage(&p, 10500) == 11000);

    // The smallest budget is 1 ns; 0 is refused (ws_pacer_init).
    make_pacer(&p, 1000, 1, 1000);
    CHECK(ws_pacer_damage(&p, 900) == 1000);
    make_pacer(&p, 1000, 1, 1000);
    CHECK(ws_pacer_damage(&p, 999) == 1000);
    make_pacer(&p, 1000, 1, 1000);
    CHECK(ws_pacer_damage(&p, 1000) == 2000);

    make_pacer(&p, 100, 50, 100);
    CHECK(ws_pacer_damage(&p, 0) == 100);
    CHECK(ws_pacer_wake_time(&p) == 50);

    make_pacer(&p, 100, 10, UINT64_MAX - 100);
    CHECK(ws_pacer_damage(&p, UINT64_MAX - 100) == UINT64_MAX);
    CHECK(ws_pacer_wake_time(&p) == UINT64_MAX - 10);
    make_pacer(&p, 100, 10, UINT64_MAX - 100);
    CHECK(ws_pacer_damage(&p, UINT64_MAX - 5) == UINT64_MAX);
    CHECK(p.target_vsync == UINT64_MAX);
    CHECK(ws_pacer_damage(&p, 0) == UINT64_MAX);
}

static void test_damage_composed(void)
{
    struct ws_pacer p;

    make_pacer(&p, 1000, 100, 9000);
    CHECK(ws_pacer_damage(&p, 9500) == 10000);
    CHECK(ws_pacer_begin(&p, 9900) == 10000);
    CHECK(p.composed_vsync == 10000);
    CHECK(p.target_vsync == 0);
    CHECK(ws_pacer_damage(&p, 9500) == 11000);
    CHECK(p.target_vsync == 11000);

    make_pacer(&p, 1000, 100, 9000);
    CHECK(ws_pacer_damage(&p, 9500) == 10000);
    CHECK(ws_pacer_begin(&p, 9900) == 10000);
    vsync(&p, 10500);
    CHECK(p.last_vsync_ns == 10500);
    CHECK(ws_pacer_damage(&p, 10000) == 11500);
    CHECK(p.target_vsync == 11500);

    make_pacer(&p, 1000, 100, 9000);
    CHECK(ws_pacer_damage(&p, 9500) == 10000);
    CHECK(ws_pacer_begin(&p, 9900) == 10000);
    vsync(&p, 10501);
    CHECK(ws_pacer_damage(&p, 10000) == 10501);
    CHECK(p.target_vsync == 10501);

    make_pacer(&p, 1000, 100, 9000);
    CHECK(ws_pacer_damage(&p, 9500) == 10000);
    CHECK(ws_pacer_begin(&p, 9900) == 10000);
    vsync(&p, 9900);
    CHECK(p.last_vsync_ns == 9900);
    CHECK(ws_pacer_damage(&p, 9500) == 10900);
    CHECK(p.target_vsync == 10900);
}

static void test_two_changes_one_frame(void)
{
    struct ws_pacer p;

    make_pacer(&p, 1000, 200, 10000);
    CHECK(ws_pacer_damage(&p, 9500) == 10000);
    CHECK(ws_pacer_damage(&p, 9600) == 10000);
    CHECK(p.target_vsync == 10000);
    CHECK(ws_pacer_begin(&p, 9800) == 10000);
    CHECK(p.composed_vsync == 10000);
    CHECK(p.target_vsync == 0);
    CHECK(ws_pacer_damage(&p, 9801) == 11000);
    CHECK(p.target_vsync == 11000);
    CHECK(ws_pacer_damage(&p, 9802) == 11000);

    make_pacer(&p, 1000, 100, 10000);
    CHECK(ws_pacer_damage(&p, 9500) == 10000);
    CHECK(ws_pacer_begin(&p, 9900) == 10000);
    CHECK(ws_pacer_damage(&p, 9900) == 11000);
    CHECK(ws_pacer_damage(&p, 9905) == 11000);
    CHECK(p.target_vsync == 11000);
}

static void test_vsync(void)
{
    struct ws_pacer p;

    make_pacer(&p, 1000, 100, 1000);
    vsync(&p, 500);
    CHECK(p.last_vsync_ns == 1000);
    CHECK(ws_pacer_next_vsync(&p, 1000) == 2000);
    vsync(&p, 1000);
    CHECK(p.last_vsync_ns == 1000);
    CHECK(p.target_vsync == 0);
    vsync(&p, 1500);
    CHECK(p.last_vsync_ns == 1500);
    CHECK(p.target_vsync == 0);
    CHECK(ws_pacer_next_vsync(&p, 1500) == 2500);

    make_pacer(&p, 1000, 100, 1000);
    CHECK(ws_pacer_damage(&p, 1000) == 2000);
    vsync(&p, 900);
    CHECK(p.target_vsync == 2000);
    CHECK(p.last_vsync_ns == 1000);
    vsync(&p, 1000);
    CHECK(p.target_vsync == 2000);
    CHECK(p.last_vsync_ns == 1000);

    make_pacer(&p, 1000, 100, 1000);
    CHECK(ws_pacer_damage(&p, 1950) == 3000);
    CHECK(p.target_vsync == 3000);
    vsync(&p, 1990);
    CHECK(p.target_vsync == 2990);
    CHECK(p.last_vsync_ns == 1990);
    vsync(&p, 2000);
    CHECK(p.target_vsync == 3000);
    CHECK(p.last_vsync_ns == 2000);

    make_pacer(&p, 1000, 100, 1000);
    CHECK(ws_pacer_damage(&p, 1950) == 3000);
    vsync(&p, 1350);
    CHECK(p.target_vsync == 3350);

    make_pacer(&p, 1000, 100, 1000);
    CHECK(ws_pacer_damage(&p, 1950) == 3000);
    vsync(&p, 1500);
    CHECK(p.target_vsync == 2500);

    make_pacer(&p, 1000, 100, 1000);
    CHECK(ws_pacer_damage(&p, 1000) == 2000);
    vsync(&p, 2500);
    CHECK(p.target_vsync == 3500);
    CHECK(p.last_vsync_ns == 2500);

    make_pacer(&p, 1000, 100, 1000);
    CHECK(ws_pacer_damage(&p, 1000) == 2000);
    vsync(&p, 1999);
    CHECK(p.target_vsync == 2999);

    make_pacer(&p, 100, 10, UINT64_MAX - 1000);
    CHECK(ws_pacer_damage(&p, UINT64_MAX - 1000) == UINT64_MAX - 900);
    vsync(&p, UINT64_MAX - 100);
    CHECK(p.target_vsync == UINT64_MAX);
    vsync(&p, UINT64_MAX);
    CHECK(p.target_vsync == UINT64_MAX);
    CHECK(p.last_vsync_ns == UINT64_MAX);
    vsync(&p, UINT64_MAX);
    CHECK(p.last_vsync_ns == UINT64_MAX);

    make_pacer(&p, 2, 1, 0);
    CHECK(ws_pacer_damage(&p, 0) == 2);
    vsync(&p, UINT64_MAX - 1);
    CHECK(p.target_vsync == UINT64_MAX);
    vsync(&p, UINT64_MAX);
    CHECK(p.target_vsync == UINT64_MAX);
}

static void test_begin(void)
{
    struct ws_pacer p;
    struct ws_pacer saved;
    unsigned long later;

    make_pacer(&p, 1000, 200, 10000);
    saved = p;
    CHECK(ws_pacer_begin(&p, 5000) == 0);
    CHECK(memcmp(&p, &saved, sizeof(p)) == 0);

    for (later = 0; later < 200; later++) {
        make_pacer(&p, 1000, 200, 10000);
        CHECK(ws_pacer_damage(&p, 9500) == 10000);
        CHECK(ws_pacer_wake_time(&p) == 9800);
        CHECK(ws_pacer_begin(&p, 9800 + later) == 10000);
        CHECK(p.target_vsync == 0);
        CHECK(p.composed_vsync == 10000);
        CHECK(ws_pacer_wake_time(&p) == 0);
        CHECK(ws_pacer_begin(&p, 10000) == 0);
    }

    make_pacer(&p, 1000, 200, 10000);
    CHECK(ws_pacer_damage(&p, 9500) == 10000);
    saved = p;
    CHECK(ws_pacer_begin(&p, 9799) == 0);
    CHECK(memcmp(&p, &saved, sizeof(p)) == 0);

    make_pacer(&p, 1000, 1, 10000);
    CHECK(ws_pacer_damage(&p, 9500) == 10000);
    CHECK(ws_pacer_wake_time(&p) == 9999);
    saved = p;
    CHECK(ws_pacer_begin(&p, 9998) == 0);
    CHECK(memcmp(&p, &saved, sizeof(p)) == 0);
    CHECK(ws_pacer_begin(&p, 9999) == 10000);
    CHECK(p.composed_vsync == 10000 && p.target_vsync == 0);

    make_pacer(&p, 1000, 200, 9000);
    CHECK(ws_pacer_damage(&p, 9000) == 10000);
    CHECK(ws_pacer_begin(&p, 10000) == 11000);
    CHECK(p.composed_vsync == 11000);
    CHECK(p.target_vsync == 0);
    CHECK(ws_pacer_wake_time(&p) == 0);

    make_pacer(&p, 1000, 200, 9000);
    CHECK(ws_pacer_damage(&p, 9000) == 10000);
    CHECK(ws_pacer_begin(&p, 12500) == 13000);
    CHECK(p.composed_vsync == 13000);
    CHECK(p.target_vsync == 0);

    make_pacer(&p, 100, 10, UINT64_MAX - 100);
    CHECK(ws_pacer_damage(&p, UINT64_MAX - 100) == UINT64_MAX);
    CHECK(ws_pacer_begin(&p, UINT64_MAX) == UINT64_MAX);
    CHECK(p.composed_vsync == UINT64_MAX);
    CHECK(p.target_vsync == 0);

    make_pacer(&p, 1000, 1, 1000);
    CHECK(ws_pacer_damage(&p, 950) == 1000);
    CHECK(ws_pacer_wake_time(&p) == 999);
    saved = p;
    CHECK(ws_pacer_begin(&p, 998) == 0);
    CHECK(memcmp(&p, &saved, sizeof(p)) == 0);
    CHECK(ws_pacer_begin(&p, 999) == 1000);
    CHECK(p.composed_vsync == 1000);
    CHECK(p.target_vsync == 0);

    make_pacer(&p, 100, 30, 30);
    CHECK(ws_pacer_damage(&p, 0) == 30);
    CHECK(ws_pacer_wake_time(&p) == 1);
    CHECK(ws_pacer_begin(&p, 0) == 30);
    CHECK(p.composed_vsync == 30);
    CHECK(p.target_vsync == 0);
}

static uint64_t true_time(uint64_t refresh, uint64_t index)
{
    return (UINT64_C(1000) + index) * refresh;
}

static int64_t jitter_of(uint64_t refresh)
{
    uint64_t quarter = refresh / 4u;
    uint64_t span = 2u * quarter - 1u;
    uint64_t u = (uint64_t)rnd32() % span;

    return (int64_t)u - (int64_t)(quarter - 1u);
}

static int64_t min2(int64_t a, int64_t b)
{
    return a < b ? a : b;
}

static int64_t max2(int64_t a, int64_t b)
{
    return a > b ? a : b;
}

static void jitter_trial(unsigned long trial)
{
    static const uint64_t rates[] = {4000u, 40000u, 400000u, 1048576u};
    struct ws_pacer p;
    uint64_t refresh = rates[trial % 4u];
    uint64_t quarter = refresh / 4u;
    uint64_t budget;
    uint64_t index0;
    int64_t j0;
    uint64_t report0;
    uint64_t now;
    uint64_t promise;
    uint64_t wake0;
    uint64_t steps;
    uint64_t index_p;
    uint64_t report = 0;
    uint64_t candidate;
    uint64_t target;
    uint64_t wake;
    uint64_t delta;
    uint64_t begin_time;
    uint64_t ret;
    uint64_t after;
    uint64_t expect_after;
    uint64_t wake2;
    uint64_t delta2;
    uint64_t ret2;
    int64_t d;
    int64_t low;
    int64_t high;
    int64_t span;
    unsigned int attempt;
    unsigned int kind;
    bool sent = false;

    if ((rnd32() % 3u) == 0u)
        budget = 1u + (uint64_t)rnd32() % (refresh - 1u);
    else
        budget = 1u + (uint64_t)rnd32() % (refresh / 2u);
    index0 = 10u + (uint64_t)(rnd32() % 10u);
    j0 = jitter_of(refresh);
    report0 = (uint64_t)((int64_t)true_time(refresh, index0) + j0);
    now = report0 + (uint64_t)rnd32() % (2u * refresh);
    make_pacer(&p, refresh, budget, report0);

    promise = ws_pacer_damage(&p, now);
    CHECK(promise == ref_damage(refresh, budget, report0, 0, now));
    CHECK(p.target_vsync == promise);
    CHECK(promise != 0);
    wake0 = ws_pacer_wake_time(&p);
    CHECK(wake0 == ref_wake(promise, budget));
    steps = (promise - report0) / refresh;
    CHECK((promise - report0) % refresh == 0);
    CHECK(steps >= 1);
    index_p = index0 + steps;

    kind = rnd32() % 4u;
    if (kind == 1u) {
        low = (int64_t)budget + 1;
        high = min2(min2((int64_t)(promise - now) - 1, 2 * (int64_t)(quarter - 1u)),
                    j0 + (int64_t)(quarter - 1u));
        if (low <= high) {
            span = high - low + 1;
            d = low + (int64_t)((uint64_t)rnd32() % (uint64_t)span);
            candidate = (uint64_t)((int64_t)true_time(refresh, index_p) + (j0 - d));
            if (index_p > index0 && candidate > report0 && candidate > now &&
                candidate < wake0) {
                report = candidate;
                sent = true;
            }
        }
    } else if (kind == 2u) {
        if (index_p > index0 + 1u) {
            uint64_t index_m = index_p - 1u;

            low = max2(max2((int64_t)budget + 1, (int64_t)(refresh / 2u) + 1),
                       (int64_t)refresh + j0 - (int64_t)(quarter - 1u));
            high = min2((int64_t)(promise - now) - 1,
                        (int64_t)refresh + j0 + (int64_t)(quarter - 1u));
            if (low <= high) {
                span = high - low + 1;
                d = low + (int64_t)((uint64_t)rnd32() % (uint64_t)span);
                candidate = (uint64_t)((int64_t)true_time(refresh, index_m) +
                                       ((int64_t)refresh + j0 - d));
                if (candidate > report0 && candidate > now && candidate < wake0) {
                    report = candidate;
                    sent = true;
                }
            }
        }
    } else {
        for (attempt = 0; attempt < 3u && !sent; attempt++) {
            uint32_t pick = rnd32() % 3u;
            uint64_t index_m = index_p;
            int64_t j1 = jitter_of(refresh);

            if (pick == 1u && index_p > 0)
                index_m = index_p - 1u;
            else if (pick == 2u && index_p > 1u)
                index_m = index_p - 2u;
            candidate = (uint64_t)((int64_t)true_time(refresh, index_m) + j1);
            if (index_m > index0 && candidate > report0 && candidate > now &&
                candidate < wake0) {
                report = candidate;
                sent = true;
            }
        }
    }

    if (sent) {
        vsync(&p, report);
        CHECK(p.target_vsync == ref_vsync_target(refresh, promise, report));
        CHECK(p.last_vsync_ns == report);
    } else {
        CHECK(p.target_vsync == promise);
        CHECK(p.last_vsync_ns == report0);
    }

    target = p.target_vsync;
    wake = ws_pacer_wake_time(&p);
    CHECK(wake == ref_wake(target, budget));
    delta = (uint64_t)rnd32() % budget;
    begin_time = wake + delta;
    ret = ws_pacer_begin(&p, begin_time);
    CHECK(ret == target);
    CHECK(p.target_vsync == 0);
    CHECK(p.composed_vsync == ret);
    if (sent) {
        CHECK(report < wake0);
        if (promise - report < refresh / 2u) {
            CHECK(ret == report + refresh);
        } else {
            uint64_t diff = ret > promise ? ret - promise : promise - ret;

            CHECK(diff < refresh / 2u);
        }
    } else {
        CHECK(ret == promise);
    }

    after = ws_pacer_damage(&p, begin_time);
    expect_after = ref_damage(refresh, budget, p.last_vsync_ns, ret, begin_time);
    CHECK(after == expect_after);
    CHECK(p.target_vsync == after);
    CHECK(after > ret);
    CHECK(after - ret > refresh / 2u);
    CHECK(ws_pacer_damage(&p, begin_time + 1u) == after);

    wake2 = ws_pacer_wake_time(&p);
    CHECK(wake2 == ref_wake(after, budget));
    delta2 = (uint64_t)rnd32() % budget;
    ret2 = ws_pacer_begin(&p, wake2 + delta2);
    CHECK(ret2 == after);
    CHECK(ret2 > ret);
    CHECK(p.composed_vsync == ret2);
    CHECK(p.target_vsync == 0);
}

static void test_random_jitter(void)
{
    unsigned long trial;

    for (trial = 0; trial < 1500; trial++)
        jitter_trial(trial);
}

static void test_random_api(void)
{
    struct ws_pacer p;
    struct ws_pacer saved;
    unsigned int i;

    for (i = 0; i < 800u; i++) {
        uint64_t refresh = 1u + (uint64_t)rnd32() % 1000000u;
        uint64_t budget = (uint64_t)rnd32() % refresh;
        uint64_t first = ((uint64_t)rnd32() << 32) | (uint64_t)rnd32();
        uint64_t queries[6];
        unsigned int q;

        make_pacer(&p, refresh, budget, first);
        queries[0] = 0;
        queries[1] = first / 2u;
        queries[2] = first;
        queries[3] = first == UINT64_MAX ? UINT64_MAX : first + 1u;
        queries[4] = UINT64_MAX;
        queries[5] = ((uint64_t)rnd32() << 32) | (uint64_t)rnd32();
        saved = p;
        for (q = 0; q < 6u; q++) {
            uint64_t got = ws_pacer_next_vsync(&p, queries[q]);

            CHECK(got == ref_next_vsync(refresh, first, queries[q]));
            CHECK(memcmp(&p, &saved, sizeof(p)) == 0);
        }
        CHECK(ws_pacer_wake_time(&p) == 0);
    }

    for (i = 0; i < 500u; i++) {
        uint32_t hz = rnd32();
        uint32_t asked = rnd32();

        CHECK(ws_pacer_divisor(hz, asked) == ref_divisor(hz, asked));
    }

    for (i = 0; i < 500u; i++) {
        uint64_t refresh = 4u * (1u + (uint64_t)(rnd32() % 250000u));
        uint64_t budget = (uint64_t)rnd32() % refresh;
        uint64_t first = ((uint64_t)rnd32() << 32) | (uint64_t)rnd32();
        uint64_t now = ((uint64_t)rnd32() << 32) | (uint64_t)rnd32();
        uint64_t target;
        uint64_t report;
        uint64_t expect_last;
        uint64_t expect_target;

        make_pacer(&p, refresh, budget, first);
        target = ws_pacer_damage(&p, now);
        CHECK(target == ref_damage(refresh, budget, first, 0, now));
        CHECK(p.target_vsync == target);
        if ((rnd32() % 4u) == 0u)
            report = first == 0 ? 0 : first - 1u;
        else
            report = first + 1u + (uint64_t)rnd32() % (2u * refresh);
        expect_last = first;
        expect_target = target;
        if (report > first) {
            expect_last = report;
            expect_target = ref_vsync_target(refresh, target, report);
        }
        vsync(&p, report);
        CHECK(p.last_vsync_ns == expect_last);
        CHECK(p.target_vsync == expect_target);
    }
}

static void test_random_begin_actions(void)
{
    struct ws_pacer p;
    unsigned int i;

    for (i = 0; i < 600u; i++) {
        uint64_t refresh = 4u * (1u + (uint64_t)(rnd32() % 250000u));
        uint64_t budget = (uint64_t)rnd32() % refresh;
        uint64_t first = (uint64_t)rnd32() + (uint64_t)(rnd32() % 1000u);
        uint64_t now = first + (uint64_t)rnd32() % (5u * refresh);
        uint64_t target;
        uint64_t ref_target;
        uint64_t ref_composed = 0;
        uint64_t wake;
        uint64_t begin_at;
        uint64_t want;
        uint64_t got;

        make_pacer(&p, refresh, budget, first);
        target = ws_pacer_damage(&p, now);
        CHECK(target == ref_damage(refresh, budget, first, 0, now));
        ref_target = target;
        wake = ws_pacer_wake_time(&p);
        switch (rnd32() % 4u) {
        case 0:
            begin_at = wake > 0 ? wake - 1u : 0;
            break;
        case 1:
            begin_at = wake;
            break;
        case 2:
            begin_at = target;
            break;
        default:
            begin_at = target + (uint64_t)rnd32() % (2u * refresh);
            break;
        }
        want = ref_begin(refresh, budget, first, &ref_composed, &ref_target, begin_at);
        got = ws_pacer_begin(&p, begin_at);
        CHECK(got == want);
        CHECK(p.target_vsync == ref_target);
        CHECK(p.composed_vsync == ref_composed);
    }
}

// A refresh report later than the moment it is given for is impossible: the pacer ignores
// it, so one bad time cannot freeze the display.
static void test_vsync_future(void)
{
    struct ws_pacer p;

    make_pacer(&p, 1000, 100, 1000);
    ws_pacer_vsync(&p, UINT64_C(1000000000000), 2000);
    CHECK(p.last_vsync_ns == 1000);
    CHECK(ws_pacer_next_vsync(&p, 2000) == 3000);
    CHECK(ws_pacer_damage(&p, 1950) == 3000);
    ws_pacer_vsync(&p, UINT64_C(1000000000000), 2000);
    CHECK(p.last_vsync_ns == 1000);
    CHECK(p.target_vsync == 3000);
    ws_pacer_vsync(&p, 2000, 2000);
    CHECK(p.last_vsync_ns == 2000);
    CHECK(p.target_vsync == 3000);
}

int main(void)
{
    test_init();
    test_next_vsync();
    test_divisor();
    test_wake_time();
    test_damage_basic();
    test_damage_composed();
    test_two_changes_one_frame();
    test_vsync();
    test_vsync_future();
    test_begin();
    test_random_jitter();
    test_random_api();
    test_random_begin_actions();
    printf("skylight_pacer: %lu checks, 0 failed\n", checks);
    return 0;
}

#else /* WS_PACER_FUZZ */

static void fz_die(const char *what, unsigned int line)
{
    fprintf(stderr, "fuzz invariant failed at line %u: %s\n", line, what);
    abort();
}

#define FZ_REQUIRE(cond)                                                                           \
    do {                                                                                           \
        if (!(cond))                                                                               \
            fz_die(#cond, __LINE__);                                                               \
    } while (0)

struct fz_model {
    int valid;
    uint64_t refresh_ns;
    uint64_t budget_ns;
    uint64_t last_vsync_ns;
    uint64_t composed_vsync;
    uint64_t target_vsync;
};

static int fz_same(const struct ws_pacer *p, const struct fz_model *m)
{
    return p->refresh_ns == m->refresh_ns && p->budget_ns == m->budget_ns &&
           p->last_vsync_ns == m->last_vsync_ns &&
           p->composed_vsync == m->composed_vsync &&
           p->target_vsync == m->target_vsync;
}

static uint64_t fz_u64(const uint8_t *data, size_t size, size_t *off)
{
    uint64_t x = 0;
    unsigned int i;
    uint8_t sel = *off < size ? data[(*off)++] : 0;

    for (i = 0; i < 8u; i++) {
        uint8_t b = *off < size ? data[(*off)++] : 0;

        x = (x << 8) | (uint64_t)b;
    }
    switch (sel & 7u) {
    case 0:
        return 0;
    case 1:
        return UINT64_MAX;
    case 2:
        return UINT64_MAX - (x & 3u);
    case 3:
        return (uint64_t)(uint32_t)x;
    case 4:
        return x >> 8;
    case 5:
        return x >> 32;
    default:
        return x;
    }
}

static void ref_vsync_op(struct fz_model *m, uint64_t vsync_ns, uint64_t now)
{
    if (vsync_ns <= m->last_vsync_ns || vsync_ns > now)
        return;
    m->last_vsync_ns = vsync_ns;
    if (m->target_vsync != 0)
        m->target_vsync = ref_vsync_target(m->refresh_ns, m->target_vsync, vsync_ns);
}

static void fz_bytes(const uint8_t *data, size_t size)
{
    struct ws_pacer p;
    struct ws_pacer saved;
    struct fz_model m;
    size_t off = 0;

    memset(&p, 0, sizeof(p));
    memset(&m, 0, sizeof(m));
    while (off < size) {
        uint8_t op = data[off++];

        switch (op % 7u) {
        case 0: {
            uint64_t refresh = fz_u64(data, size, &off);
            uint64_t budget = fz_u64(data, size, &off);
            uint64_t first = fz_u64(data, size, &off);
            enum ws_status st;

            saved = p;
            st = ws_pacer_init(&p, refresh, budget, first);
            if (refresh == 0 || budget == 0 || budget >= refresh) {
                FZ_REQUIRE(st == WS_ERR_INVALID);
                FZ_REQUIRE(memcmp(&p, &saved, sizeof(p)) == 0);
            } else {
                FZ_REQUIRE(st == WS_OK);
                m.valid = 1;
                m.refresh_ns = refresh;
                m.budget_ns = budget;
                m.last_vsync_ns = first;
                m.composed_vsync = 0;
                m.target_vsync = 0;
                FZ_REQUIRE(fz_same(&p, &m));
            }
            break;
        }
        case 1: {
            uint64_t now;
            uint64_t expect;
            uint64_t got;

            if (!m.valid)
                break;
            now = fz_u64(data, size, &off);
            if (m.target_vsync != 0) {
                expect = m.target_vsync;
            } else {
                expect = ref_damage(m.refresh_ns, m.budget_ns, m.last_vsync_ns,
                                    m.composed_vsync, now);
                m.target_vsync = expect;
            }
            got = ws_pacer_damage(&p, now);
            FZ_REQUIRE(got == expect);
            FZ_REQUIRE(fz_same(&p, &m));
            break;
        }
        case 2: {
            uint64_t now;
            uint64_t expect;
            uint64_t got;

            if (!m.valid)
                break;
            now = fz_u64(data, size, &off);
            expect = ref_next_vsync(m.refresh_ns, m.last_vsync_ns, now);
            got = ws_pacer_next_vsync(&p, now);
            FZ_REQUIRE(got == expect);
            FZ_REQUIRE(fz_same(&p, &m));
            break;
        }
        case 3: {
            uint64_t vsync_ns;
            uint64_t now;

            if (!m.valid)
                break;
            vsync_ns = fz_u64(data, size, &off);
            now = fz_u64(data, size, &off);
            ref_vsync_op(&m, vsync_ns, now);
            ws_pacer_vsync(&p, vsync_ns, now);
            FZ_REQUIRE(fz_same(&p, &m));
            break;
        }
        case 4: {
            uint64_t now;
            uint64_t expect;
            uint64_t got;

            if (!m.valid)
                break;
            now = fz_u64(data, size, &off);
            expect = ref_begin(m.refresh_ns, m.budget_ns, m.last_vsync_ns,
                               &m.composed_vsync, &m.target_vsync, now);
            got = ws_pacer_begin(&p, now);
            FZ_REQUIRE(got == expect);
            FZ_REQUIRE(fz_same(&p, &m));
            break;
        }
        case 5: {
            uint64_t expect;
            uint64_t got;

            if (!m.valid)
                break;
            expect = ref_wake(m.target_vsync, m.budget_ns);
            got = ws_pacer_wake_time(&p);
            FZ_REQUIRE(got == expect);
            break;
        }
        default: {
            uint32_t hz;
            uint32_t asked;

            hz = (uint32_t)fz_u64(data, size, &off);
            asked = (uint32_t)fz_u64(data, size, &off);
            FZ_REQUIRE(ws_pacer_divisor(hz, asked) == ref_divisor(hz, asked));
            break;
        }
        }
    }
}

#ifdef WS_PACER_FUZZ_STANDALONE
int main(void)
{
    uint8_t buf[256];
    uint64_t state = UINT64_C(0x123456789ABCDEF);
    unsigned long iter;

    for (iter = 0; iter < 2500000u; iter++) {
        unsigned int i;

        for (i = 0; i < sizeof(buf); i++) {
            state ^= state << 13;
            state ^= state >> 7;
            state ^= state << 17;
            buf[i] = (uint8_t)(state >> 32);
        }
        fz_bytes(buf, sizeof(buf));
    }
    return 0;
}
#else
int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size);

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
    fz_bytes(data, size);
    return 0;
}
#endif

#endif
