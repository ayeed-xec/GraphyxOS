/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/* coalition.c with a kernel of coalitions in memory and a clock that the test moves. */

#include "launchd.h"
#include "platform.h"
#include "suite.h"

#include <errno.h>
#include <stdlib.h>
#include <string.h>

#define MADE_MAX 20000u

enum made_state {
    NEVER,
    OPEN,
    CLOSED,
    GONE,
};

static struct kernel {
    unsigned char state[MADE_MAX];
    bool busy[MADE_MAX];
    uint64_t made;
    size_t left; /* neither never nor gone */
    unsigned creates;
    unsigned closes;
    unsigned reaps;
    int create_error;
    int close_error;
    int reap_error;
    long live;
    long calls;
    long fail_at;
    unsigned lines;
    uint64_t now_ms;
} k;

static int fake_create(void *ctx, uint64_t *id)
{
    (void)ctx;
    k.creates++;
    if (k.create_error != 0) {
        return k.create_error;
    }
    *id = ++k.made;
    k.state[*id] = OPEN;
    k.left++;
    return 0;
}

static int fake_close(void *ctx, uint64_t id)
{
    (void)ctx;
    k.closes++;
    if (k.close_error != 0) {
        return k.close_error;
    }
    if (id == 0 || id > k.made || k.state[id] == GONE) {
        return ESRCH;
    }
    if (k.state[id] == CLOSED) {
        return EALREADY;
    }
    k.state[id] = CLOSED;
    return 0;
}

static int fake_reap(void *ctx, uint64_t id)
{
    (void)ctx;
    k.reaps++;
    if (k.reap_error != 0) {
        return k.reap_error;
    }
    if (id == 0 || id > k.made || k.state[id] == GONE) {
        return ESRCH;
    }
    if (k.state[id] != CLOSED || k.busy[id]) {
        return EBUSY;
    }
    k.state[id] = GONE;
    k.left--;
    return 0;
}

static void *fake_alloc(void *ctx, size_t size)
{
    void *p = ++k.calls == k.fail_at ? NULL : malloc(size);

    (void)ctx;
    k.live += p != NULL;
    return p;
}

static void *fake_realloc(void *ctx, void *old, size_t size)
{
    void *p = ++k.calls == k.fail_at ? NULL : realloc(old, size);

    (void)ctx;
    k.live += p != NULL && old == NULL;
    return p;
}

static void fake_free(void *ctx, void *p)
{
    (void)ctx;
    k.live -= p != NULL;
    free(p);
}

static uint64_t fake_clock(void *ctx)
{
    (void)ctx;
    return k.now_ms;
}

static void fake_log(void *ctx, enum log_level level, const char *line, size_t length)
{
    (void)ctx;
    (void)level;
    (void)line;
    (void)length;
    k.lines++;
}

static struct platform platform;
static struct runtime rt;

static void begin(void)
{
    memset(&k, 0, sizeof(k));
    memset(&platform, 0, sizeof(platform));
    memset(&rt, 0, sizeof(rt));
    platform.clock_monotonic_ms = fake_clock;
    platform.log_write = fake_log;
    platform.coalition_create = fake_create;
    platform.coalition_close = fake_close;
    platform.coalition_reap = fake_reap;
    rt.platform = &platform;
    rt.mem = (struct alloc){NULL, fake_alloc, fake_realloc, fake_free};
    log_init(&rt.log, &platform);
}

static void end(void)
{
    coalition_free(&rt);
    CHECK_INT(k.live, 0);
    CHECK(rt.timers.first == NULL);
}

/* What runtime.c does in one turn. */
static void run_timers(void)
{
    while (rt.timers.first != NULL && rt.timers.first->deadline_ms <= k.now_ms) {
        struct timer *timer = rt.timers.first;

        CHECK_INT(timer->event, TIMER_COALITION);
        timer_disarm(&rt.timers, timer);
        coalition_timer(&rt, timer, k.now_ms);
    }
}

static struct service job(void)
{
    struct service svc;

    memset(&svc, 0, sizeof(svc));
    (void)strcpy(svc.def.label, "com.example.job");
    return svc;
}

static uint64_t run_once(bool leaves_one)
{
    struct service svc = job();
    uint64_t id;

    coalition_begin(&rt, &svc);
    id = svc.coalition;
    k.busy[id] = leaves_one;
    coalition_end(&rt, &svc, k.now_ms);
    CHECK_INT(svc.coalition, 0);
    return id;
}

static void test_empty_at_the_end(void)
{
    struct service svc = job();

    begin();
    coalition_begin(&rt, &svc);
    CHECK_INT(svc.coalition, 1);
    /* A start that was put off keeps the one it has. */
    coalition_begin(&rt, &svc);
    CHECK_INT(svc.coalition, 1);
    CHECK_INT(k.creates, 1);
    CHECK_INT(k.closes, 0);
    coalition_end(&rt, &svc, 0);
    CHECK_INT(svc.coalition, 0);
    CHECK_INT(k.left, 0);
    CHECK_INT(rt.coalitions.count, 0);
    CHECK(rt.timers.first == NULL);
    /* The end is told twice when a job is unloaded. */
    coalition_end(&rt, &svc, 0);
    CHECK_INT(k.closes, 1);
    CHECK_INT(k.lines, 0);
    end();
}

static void test_delays(void)
{
    static const uint64_t seconds[] = {1, 2, 4, 8, 16, 32, 60, 60, 60};
    uint64_t id;
    unsigned reaps;

    begin();
    k.now_ms = 500;
    id = run_once(true);
    CHECK_INT(k.state[id], CLOSED);
    CHECK_INT(rt.coalitions.count, 1);
    for (size_t i = 0; i < sizeof(seconds) / sizeof(seconds[0]); i++) {
        reaps = k.reaps;
        CHECK(rt.timers.first != NULL);
        CHECK_INT(rt.timers.first->deadline_ms - k.now_ms, seconds[i] * 1000);
        k.now_ms += seconds[i] * 1000 - 1;
        run_timers();
        CHECK_INT(k.reaps, reaps);
        k.now_ms++;
        run_timers();
        CHECK_INT(k.reaps, reaps + 1);
    }
    CHECK_INT(k.closes, 1);
    k.busy[id] = false;
    k.now_ms += 60000;
    run_timers();
    CHECK_INT(k.left, 0);
    CHECK_INT(rt.coalitions.count, 0);
    CHECK(rt.timers.first == NULL);
    CHECK_INT(k.lines, 0);
    end();
}

static void test_turn(void)
{
    unsigned reaps;
    unsigned turns = 0;

    begin();
    for (int i = 0; i < 100; i++) {
        (void)run_once(true);
    }
    memset(k.busy, 0, sizeof(k.busy));
    k.now_ms = 1000;
    while (rt.timers.first != NULL && turns < 100) {
        reaps = k.reaps;
        run_timers();
        CHECK(k.reaps - reaps <= 16);
        turns++;
        k.now_ms++;
    }
    CHECK_INT(turns, 7);
    CHECK_INT(k.left, 0);
    end();

    /* Those that end while others are overdue do not move the turn of these. */
    begin();
    for (int i = 0; i < 40; i++) {
        (void)run_once(true);
    }
    k.now_ms = 1000;
    run_timers();
    CHECK_INT(rt.timers.first->deadline_ms, 1001);
    (void)run_once(true);
    CHECK_INT(rt.timers.first->deadline_ms, 1001);
    end();
}

/* Many with different ends: each is looked at when it is due. */
static void test_order(void)
{
    uint64_t due[200];
    unsigned state = 12345;

    begin();
    for (unsigned i = 0; i < 200; i++) {
        uint64_t id;

        state = state * 1103515245u + 12345u;
        k.now_ms += (state >> 16) % 7;
        id = run_once(true);
        CHECK_INT(id, i + 1);
        due[i] = k.now_ms + 1000;
    }
    memset(k.busy, 0, sizeof(k.busy));
    k.now_ms = 1000;
    while (rt.timers.first != NULL && k.now_ms < 10000) {
        run_timers();
        for (unsigned i = 0; i < 200; i++) {
            if (due[i] > k.now_ms) {
                CHECK_INT(k.state[i + 1], CLOSED);
            }
            else if (due[i] + 20 < k.now_ms) {
                CHECK_INT(k.state[i + 1], GONE);
            }
        }
        k.now_ms++;
    }
    CHECK_INT(k.left, 0);
    end();
}

static void test_limit(void)
{
    struct service svc = job();
    struct service running = job();
    unsigned creates;

    begin();
    coalition_begin(&rt, &running);
    for (int i = 0; i < 1024; i++) {
        CHECK(run_once(true) != 0);
    }
    CHECK_INT(rt.coalitions.count, 1024);
    creates = k.creates;
    for (int i = 0; i < 5; i++) {
        coalition_begin(&rt, &svc);
        CHECK_INT(svc.coalition, 0);
        coalition_end(&rt, &svc, k.now_ms);
    }
    CHECK_INT(k.creates, creates);
    CHECK_INT(k.lines, 1);
    /* One that ran before the limit was reached is not lost. */
    k.busy[running.coalition] = true;
    coalition_end(&rt, &running, k.now_ms);
    CHECK_INT(rt.coalitions.count, 1025);
    /* When the others are gone a run has its own again. */
    memset(k.busy, 0, sizeof(k.busy));
    k.now_ms = 1000;
    while (rt.timers.first != NULL && k.now_ms < 10000) {
        run_timers();
        k.now_ms++;
    }
    CHECK_INT(k.left, 0);
    CHECK(run_once(false) != 0);
    end();
}

static void test_unsupported(void)
{
    static const int errors[] = {ENOTSUP, ENOSYS, EPERM};
    struct service svc = job();

    for (size_t i = 0; i < sizeof(errors) / sizeof(errors[0]); i++) {
        begin();
        k.create_error = errors[i];
        for (int n = 0; n < 5; n++) {
            coalition_begin(&rt, &svc);
            CHECK_INT(svc.coalition, 0);
            coalition_end(&rt, &svc, 0);
        }
        CHECK_INT(k.creates, 1);
        CHECK_INT(k.lines, 1);
        end();
    }
    for (int i = 0; i < 3; i++) {
        begin();
        platform.coalition_create = i == 0 ? NULL : fake_create;
        platform.coalition_close = i == 1 ? NULL : fake_close;
        platform.coalition_reap = i == 2 ? NULL : fake_reap;
        coalition_begin(&rt, &svc);
        coalition_begin(&rt, &svc);
        CHECK_INT(svc.coalition, 0);
        CHECK_INT(k.creates, 0);
        CHECK_INT(k.lines, 1);
        end();
    }
    /* No memory in the kernel now can be memory later. */
    begin();
    k.create_error = ENOMEM;
    coalition_begin(&rt, &svc);
    coalition_begin(&rt, &svc);
    CHECK_INT(svc.coalition, 0);
    CHECK_INT(k.creates, 2);
    CHECK_INT(k.lines, 1);
    k.create_error = 0;
    CHECK(run_once(false) != 0);
    end();
}

/* Every allocation fails in turn, and no end of a job needs one. */
static void test_no_memory(void)
{
    enum { JOBS = 100 };
    static struct service jobs[JOBS];
    size_t without = 1;
    long at;

    for (at = 1; without != 0 && at < 100; at++) {
        size_t with = 0;
        long calls;

        without = 0;
        begin();
        k.fail_at = at;
        for (int i = 0; i < JOBS; i++) {
            jobs[i] = job();
            coalition_begin(&rt, &jobs[i]);
            without += jobs[i].coalition == 0;
            with += jobs[i].coalition != 0;
        }
        CHECK(without <= 1);
        CHECK_INT(k.left, with);
        calls = k.calls;
        for (int i = 0; i < JOBS; i++) {
            k.busy[jobs[i].coalition] = true;
            coalition_end(&rt, &jobs[i], 0);
        }
        CHECK_INT(k.calls, calls);
        CHECK_INT(rt.coalitions.count, with);
        memset(k.busy, 0, sizeof(k.busy));
        end();
        CHECK_INT(k.left, 0);
    }
    CHECK_INT(at, 6); /* four times room, and once with nothing to fail */
}

static void test_errors(void)
{
    uint64_t id;

    begin();
    /* A close that fails is tried again, before the reap. */
    k.close_error = EPERM;
    id = run_once(false);
    CHECK_INT(k.state[id], OPEN);
    CHECK_INT(k.reaps, 0);
    CHECK_INT(rt.coalitions.count, 1);
    CHECK_INT(k.lines, 1);
    k.now_ms = 1000;
    run_timers();
    k.close_error = 0;
    k.now_ms = 3000;
    run_timers();
    CHECK_INT(k.state[id], GONE);
    CHECK_INT(rt.coalitions.count, 0);

    k.reap_error = EPERM;
    id = run_once(false);
    CHECK_INT(rt.coalitions.count, 1);
    k.reap_error = 0;
    k.now_ms += 1000;
    run_timers();
    CHECK_INT(k.state[id], GONE);

    /* Closed by another, or gone: there is nothing to wait for. */
    k.close_error = EALREADY;
    k.reap_error = ESRCH;
    (void)run_once(false);
    CHECK_INT(rt.coalitions.count, 0);
    k.close_error = ESRCH;
    (void)run_once(false);
    CHECK_INT(rt.coalitions.count, 0);
    end();
}

static void test_free(void)
{
    begin();
    for (int i = 0; i < 30; i++) {
        (void)run_once(true);
    }
    for (uint64_t id = 1; id <= 30; id += 2) {
        k.busy[id] = false;
    }
    end();
    CHECK_INT(k.left, 15);
}

static void test_many_runs(void)
{
    long live = 0;

    begin();
    for (unsigned i = 0; i < 10000; i++) {
        uint64_t id = run_once(i % 3 == 0);

        CHECK(id != 0);
        k.now_ms += 100;
        if (id > 50) {
            k.busy[id - 50] = false;
        }
        run_timers();
        if (i == 1000) {
            live = k.live;
        }
    }
    CHECK_INT(k.creates, 10000);
    CHECK_INT(k.live, live);
    CHECK(rt.coalitions.count < 100);
    memset(k.busy, 0, sizeof(k.busy));
    while (rt.timers.first != NULL && k.now_ms < 10000000) {
        k.now_ms = rt.timers.first->deadline_ms;
        run_timers();
    }
    CHECK_INT(k.left, 0);
    CHECK_INT(k.lines, 0);
    end();
}

void run_coalition_tests(void)
{
    test_empty_at_the_end();
    test_delays();
    test_turn();
    test_order();
    test_limit();
    test_unsupported();
    test_no_memory();
    test_errors();
    test_free();
    test_many_runs();
}
