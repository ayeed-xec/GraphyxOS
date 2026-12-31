/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/* XPC activities, src/activity.c, with the runtime around them. */

#include "activity.h"
#include "check.h"
#include "fake_platform.h"
#include "manage.h"

#include <errno.h>
#include <signal.h>
#include <stdlib.h>
#include <string.h>

static struct fake_platform f;
static struct runtime rt;

struct answer {
    struct activity_waiter waiter; /* first */
    unsigned calls;
    int error;
    char name[ACTIVITY_NAME_MAX];
    enum activity_state state;
};

static void answered(struct activity_waiter *waiter, int error, const char *name,
                     enum activity_state state)
{
    struct answer *a = (void *)waiter;

    a->calls++;
    a->error = error;
    a->state = state;
    CHECK((error == 0) == (name != NULL));
    snprintf(a->name, sizeof(a->name), "%s", name != NULL ? name : "");
}

#define SECOND 1000u
#define MINUTE (60 * SECOND)
#define HOUR (60 * MINUTE)

static void open_world(void)
{
    fake_platform_init(&f);
    f.now_ms = 1000;
    CHECK_INT(runtime_init(&rt, &f.p, NULL, 0), 0);
    CHECK_INT(runtime_load(&rt), 0);
}

static void close_world(void)
{
    runtime_free(&rt);
    CHECK(rt.activities == NULL);
    CHECK_INT(f.nwatches, 0);
    CHECK_INT(f.live, 0);
    fake_platform_free(&f);
}

static void settle(void)
{
    for (int i = 0; i < 4; i++) {
        runtime_turn(&rt, 0);
    }
}

static void pass(uint64_t ms)
{
    f.now_ms += ms;
    settle();
}

static struct service *load(const char *label, const char *keys)
{
    struct service *svc = NULL;
    const char *why = NULL;
    char text[1024];

    snprintf(text, sizeof(text),
             "<plist><dict><key>Label</key><string>%s</string><key>ProgramArguments</key>"
             "<array><string>/bin/job</string></array>%s</dict></plist>",
             label, keys);
    CHECK_INT(
        manage_load(&rt, &rt.system, (const unsigned char *)text, strlen(text), false, &svc, &why),
        0);
    if (svc == NULL) {
        abort();
    }
    return svc;
}

static struct service *running(const char *label)
{
    struct service *svc = load(label, "<key>ThrottleInterval</key><integer>10</integer>");

    (void)runtime_event(&rt, svc, EV_START, NULL);
    settle();
    CHECK(svc->pid > 0);
    return svc;
}

static void end(struct service *svc)
{
    fake_exit_child(&f, svc->pid, 0);
    settle();
}

static struct activity_caller of(const struct service *svc)
{
    struct activity_caller caller = {svc->pid, 1, 0};

    return caller;
}

static struct activity_caller process(pid_t pid, uid_t uid)
{
    struct activity_caller caller = {pid, 1, uid};

    fake_client_start(&f, pid, 1);
    return caller;
}

static const struct activity_criteria once = {0, 0, 0, false};
static const struct activity_criteria hourly = {30 * MINUTE, 30 * MINUTE, HOUR, true};

static int set(struct activity_caller caller, const char *name, struct activity_criteria criteria)
{
    return activity_set(&rt, &caller, name, &criteria);
}

static int check_in(struct activity_caller caller, const char *name)
{
    return activity_set(&rt, &caller, name, NULL);
}

static int report(struct activity_caller caller, const char *name, enum activity_state state)
{
    if (state == ACTIVITY_DEFER || state == ACTIVITY_CONTINUE || state == ACTIVITY_DONE) {
        /* As libxpc does before it calls the handler. */
        (void)activity_report(&rt, &caller, name, ACTIVITY_RUN);
    }
    return activity_report(&rt, &caller, name, state);
}

static int wait_for(struct activity_caller caller, struct answer *a)
{
    memset(a, 0, sizeof(*a));
    a->waiter.done = answered;
    return activity_wait(&rt, &caller, &a->waiter);
}

static int state_of(struct activity_caller caller, const char *name)
{
    struct activity_criteria criteria;
    enum activity_state state;
    int error = activity_get(&rt, &caller, name, &criteria, &state);

    return error == 0 ? (int)state : -error;
}

#define GOT(a, what)                                                                               \
    do {                                                                                           \
        CHECK_INT((a).calls, 1);                                                                   \
        CHECK_INT((a).error, 0);                                                                   \
        CHECK_INT((a).state, ACTIVITY_RUN);                                                        \
        CHECK(strcmp((a).name, what) == 0);                                                        \
    } while (0)

static void test_once(void)
{
    struct activity_criteria later = {5 * SECOND, 0, 0, false};
    struct activity_caller c;
    struct answer a;
    struct answer b;

    open_world();
    c = process(50, 501);
    CHECK_INT(wait_for(c, &a), ENOENT);
    CHECK_INT(activity_set(&rt, &c, "a", NULL), ENOENT);
    CHECK(rt.activities == NULL);
    CHECK_INT(set(c, "a", later), 0);
    CHECK_INT(f.nwatches, 1);
    CHECK_INT(activity_set(&rt, &c, "a", NULL), 0);
    CHECK_INT(state_of(c, "a"), ACTIVITY_WAIT);
    CHECK_INT(report(c, "a", ACTIVITY_DONE), EINVAL);
    CHECK_INT(wait_for(c, &a), 0);
    CHECK_INT(wait_for(c, &b), EBUSY);
    pass(4999);
    CHECK_INT(a.calls, 0);
    pass(1);
    GOT(a, "a");
    CHECK_INT(state_of(c, "a"), ACTIVITY_RUN);
    CHECK_INT(report(c, "a", ACTIVITY_RUN), 0);
    /* Known to have arrived: the next answer is for something else. */
    CHECK_INT(wait_for(c, &b), 0);
    CHECK_INT(b.calls, 0);
    CHECK_INT(report(c, "a", ACTIVITY_CONTINUE), 0);
    CHECK_INT(report(c, "a", ACTIVITY_CONTINUE), 0);
    CHECK_INT(report(c, "a", ACTIVITY_RUN), EINVAL);
    CHECK_INT(report(c, "a", ACTIVITY_CHECK_IN), EINVAL);
    CHECK_INT(report(c, "a", ACTIVITY_WAIT), EINVAL);
    CHECK_INT(report(c, "b", ACTIVITY_DONE), ENOENT);
    CHECK_INT(report(c, "a", ACTIVITY_DONE), 0);
    /* The last one takes the request with it. */
    CHECK_INT(b.calls, 1);
    CHECK_INT(b.error, ENOENT);
    CHECK(rt.activities == NULL);
    CHECK_INT(f.nwatches, 0);
    CHECK(rt.timers.first == NULL);
    close_world();
}

/* An answer that nobody confirmed comes again. */
static void test_lost_answer(void)
{
    struct activity_caller c;
    struct answer a;

    open_world();
    c = process(50, 501);
    CHECK_INT(set(c, "a", once), 0);
    CHECK_INT(set(c, "b", once), 0);
    settle();
    CHECK_INT(wait_for(c, &a), 0);
    CHECK_INT(a.calls, 1);
    {
        char first[8];

        snprintf(first, sizeof(first), "%.7s", a.name);
        CHECK_INT(wait_for(c, &a), 0);
        GOT(a, first);
        /* A late report about an earlier run does not end this one. */
        CHECK_INT(activity_report(&rt, &c, first, ACTIVITY_DONE), EINVAL);
        CHECK_INT(activity_report(&rt, &c, first, ACTIVITY_DEFER), EINVAL);
        CHECK_INT(activity_report(&rt, &c, first, ACTIVITY_CONTINUE), EINVAL);
        CHECK_INT(state_of(c, first), ACTIVITY_RUN);
        CHECK_INT(report(c, first, ACTIVITY_RUN), 0);
        CHECK_INT(wait_for(c, &a), 0);
        CHECK(a.calls == 1 && strcmp(a.name, first) != 0);
    }
    close_world();
}

static void test_repeating(void)
{
    struct activity_criteria exact = {10 * SECOND, 0, MINUTE, true};
    struct activity_caller c;
    struct answer a;

    open_world();
    c = process(50, 501);
    CHECK_INT(set(c, "a", exact), 0);
    pass(10 * SECOND);
    CHECK_INT(wait_for(c, &a), 0);
    GOT(a, "a");
    pass(20 * SECOND);
    CHECK_INT(report(c, "a", ACTIVITY_DONE), 0);
    CHECK_INT(wait_for(c, &a), 0);
    /* The interval is that of the registration, not from the end of the work. */
    pass(39 * SECOND);
    CHECK_INT(a.calls, 0);
    pass(SECOND);
    GOT(a, "a");
    /* Work that takes longer than an interval, and sleep, leave some out. */
    pass(70 * SECOND);
    CHECK_INT(report(c, "a", ACTIVITY_DONE), 0);
    CHECK_INT(wait_for(c, &a), 0);
    pass(20 * SECOND);
    CHECK_INT(a.calls, 0);
    fake_sleep(&f, 29 * SECOND);
    settle();
    CHECK_INT(a.calls, 0);
    fake_sleep(&f, 90 * SECOND);
    settle();
    GOT(a, "a");
    CHECK_INT(report(c, "a", ACTIVITY_DONE), 0);
    CHECK_INT(wait_for(c, &a), 0);
    /* The registration was at 0, so these are at 10 s and every minute after it; now is 279. */
    pass(30 * SECOND);
    CHECK_INT(a.calls, 0);
    pass(SECOND);
    GOT(a, "a");
    close_world();
}

static void test_defer(void)
{
    struct activity_criteria day = {0, 0, 24 * HOUR, true};
    struct activity_criteria minute = {0, 0, MINUTE, true};
    struct activity_caller c;
    struct answer a;

    open_world();
    c = process(50, 501);
    CHECK_INT(set(c, "day", day), 0);
    CHECK_INT(wait_for(c, &a), 0);
    settle();
    GOT(a, "day");
    CHECK_INT(report(c, "day", ACTIVITY_DEFER), 0);
    CHECK_INT(state_of(c, "day"), ACTIVITY_WAIT);
    CHECK_INT(wait_for(c, &a), 0);
    pass(144 * MINUTE - 1);
    CHECK_INT(a.calls, 0);
    pass(1);
    GOT(a, "day");
    /* Also from CONTINUE. The time criteria stay: the next one is a day after the first. */
    CHECK_INT(report(c, "day", ACTIVITY_CONTINUE), 0);
    CHECK_INT(report(c, "day", ACTIVITY_DONE), 0);
    CHECK_INT(wait_for(c, &a), 0);
    pass(24 * HOUR - 144 * MINUTE - 1);
    CHECK_INT(a.calls, 0);
    pass(1);
    GOT(a, "day");
    CHECK_INT(activity_unset(&rt, &c, "day"), 0);

    /* At least a minute. */
    CHECK_INT(set(c, "minute", minute), 0);
    CHECK_INT(wait_for(c, &a), 0);
    settle();
    GOT(a, "minute");
    CHECK_INT(report(c, "minute", ACTIVITY_DEFER), 0);
    CHECK_INT(wait_for(c, &a), 0);
    pass(MINUTE - 1);
    CHECK_INT(a.calls, 0);
    pass(1);
    GOT(a, "minute");
    close_world();
}

/* Three that may wait share the wake of the first that may not. */
static void test_one_wake(void)
{
    struct activity_criteria a1 = {10 * SECOND, 100 * SECOND, 0, false};
    struct activity_criteria a2 = {40 * SECOND, 30 * SECOND, 0, false};
    struct activity_criteria a3 = {60 * SECOND, 100 * SECOND, 0, false};
    struct activity_criteria a4 = {80 * SECOND, 100 * SECOND, 0, false};
    struct activity_caller c[4];
    struct answer a[4];

    open_world();
    for (int i = 0; i < 4; i++) {
        c[i] = process(50 + i, 501);
    }
    CHECK_INT(set(c[0], "a", a1), 0);
    CHECK_INT(set(c[1], "a", a2), 0);
    CHECK_INT(set(c[2], "a", a3), 0);
    CHECK_INT(set(c[3], "a", a4), 0);
    for (int i = 0; i < 4; i++) {
        CHECK_INT(wait_for(c[i], &a[i]), 0);
    }
    CHECK_INT(rt.timers.first->deadline_ms, f.now_ms + 70 * SECOND);
    pass(70 * SECOND - 1);
    CHECK_INT(a[0].calls + a[1].calls + a[2].calls + a[3].calls, 0);
    pass(1);
    GOT(a[0], "a");
    GOT(a[1], "a");
    GOT(a[2], "a");
    CHECK_INT(a[3].calls, 0);
    CHECK_INT(rt.timers.first->deadline_ms, f.now_ms + 110 * SECOND);
    close_world();
}

static void test_job(void)
{
    struct service *svc;
    struct answer a;
    pid_t pid;

    open_world();
    svc = running("job");
    CHECK_INT(set(of(svc), "a", hourly), 0);
    CHECK_INT(f.nwatches, 0);
    CHECK_INT(wait_for(of(svc), &a), 0);
    end(svc);
    CHECK_INT(a.calls, 1);
    CHECK_INT(a.error, ECANCELED);
    CHECK_INT(svc->state, STATE_LOADED);
    /* It stays, and starts the job. */
    pass(HOUR - 1);
    CHECK_INT(svc->runs, 1);
    pass(1);
    CHECK_INT(svc->runs, 2);
    CHECK(strcmp(manage_because(svc), "event") == 0);
    CHECK_INT(check_in(of(svc), "a"), 0);
    /* The same criteria again change nothing. */
    CHECK_INT(set(of(svc), "a", hourly), 0);
    CHECK_INT(wait_for(of(svc), &a), 0);
    GOT(a, "a");
    CHECK_INT(report(of(svc), "a", ACTIVITY_RUN), 0);
    CHECK_INT(report(of(svc), "a", ACTIVITY_CONTINUE), 0);
    /* It ends in the middle of the work: again, under the throttle. */
    pass(3 * SECOND);
    end(svc);
    CHECK_INT(svc->runs, 2);
    pass(7 * SECOND - 1);
    CHECK_INT(svc->runs, 2);
    pass(1);
    CHECK_INT(svc->runs, 3);
    /* It gets nothing for which it has no handler yet. */
    CHECK_INT(wait_for(of(svc), &a), 0);
    CHECK_INT(a.calls, 0);
    CHECK_INT(check_in(of(svc), "a"), 0);
    GOT(a, "a");
    CHECK_INT(report(of(svc), "a", ACTIVITY_DONE), 0);
    end(svc);
    pass(29 * MINUTE);
    CHECK_INT(svc->runs, 3);
    pass(HOUR);
    CHECK_INT(svc->runs, 4);

    /* A start for it that does not register it is not repeated for a while. */
    end(svc);
    pass(5 * MINUTE);
    CHECK_INT(svc->runs, 4);
    pass(31 * MINUTE);
    CHECK_INT(svc->runs, 5);
    pid = svc->pid;
    CHECK_INT(check_in(of(svc), "a"), 0);
    CHECK_INT(wait_for(of(svc), &a), 0);
    CHECK_INT(a.calls, 1);
    (void)runtime_event(&rt, svc, EV_REMOVE, NULL);
    fake_exit_child(&f, pid, 0);
    settle();
    CHECK(rt.activities == NULL);
    close_world();
}

static void test_job_states(void)
{
    struct activity_criteria soon = {30 * SECOND, 0, 0, false};
    struct service *svc;
    struct answer a;

    open_world();
    /* Due while the job runs and does not ask: it waits for the end of the process. */
    svc = running("job");
    CHECK_INT(set(of(svc), "a", soon), 0);
    pass(MINUTE);
    CHECK_INT(svc->runs, 1);
    end(svc);
    CHECK_INT(svc->runs, 2);
    CHECK_INT(check_in(of(svc), "a"), 0);
    CHECK_INT(wait_for(of(svc), &a), 0);
    GOT(a, "a");
    /* Disabled in the middle: as soon as it may run again. */
    (void)runtime_event(&rt, svc, EV_JOB_DISABLE, NULL);
    end(svc);
    pass(MINUTE);
    CHECK_INT(svc->runs, 2);
    (void)runtime_event(&rt, svc, EV_JOB_ENABLE, NULL);
    settle();
    CHECK_INT(svc->runs, 3);
    end(svc);
    pass(MINUTE - 1);
    CHECK_INT(svc->runs, 3);
    /* A spawn that fails is tried again, but not in every turn. */
    f.spawn_error = ENOENT;
    pass(1);
    CHECK_INT(svc->runs, 3);
    {
        int calls = f.spawn_calls;

        settle();
        CHECK_INT(f.spawn_calls, calls);
        pass(10 * SECOND);
        CHECK_INT(f.spawn_calls, calls + 1);
    }
    f.spawn_error = 0;
    pass(10 * SECOND);
    CHECK_INT(svc->runs, 4);
    CHECK_INT(check_in(of(svc), "a"), 0);
    CHECK_INT(wait_for(of(svc), &a), 0);
    GOT(a, "a");
    CHECK_INT(report(of(svc), "a", ACTIVITY_DONE), 0);
    CHECK(svc->activities == NULL);
    end(svc);
    pass(HOUR);
    CHECK_INT(svc->runs, 4);
    close_world();
}

static void test_process(void)
{
    struct activity_caller c;
    struct activity_caller other;
    struct answer a;

    open_world();
    c = process(50, 501);
    other = process(51, 501);
    CHECK_INT(set(c, "a", hourly), 0);
    CHECK_INT(wait_for(c, &a), 0);
    CHECK_INT(state_of(other, "a"), -ENOENT);
    CHECK_INT(activity_unset(&rt, &other, "a"), ENOENT);
    CHECK_INT(f.nwatches, 1);
    activity_process_gone(&rt, 51);
    CHECK_INT(a.calls, 0);
    activity_process_gone(&rt, 50);
    CHECK_INT(a.calls, 1);
    CHECK_INT(a.error, ECANCELED);
    CHECK(rt.activities == NULL);

    /* The pid is another program now, before launchd heard of the end of the first. */
    CHECK_INT(set(c, "a", hourly), 0);
    CHECK_INT(wait_for(c, &a), 0);
    fake_client_exec(&f, 50, 2);
    c.pid_version = 2;
    CHECK_INT(state_of(c, "a"), -ENOENT);
    CHECK_INT(a.error, ECANCELED);
    CHECK_INT(set(c, "a", hourly), 0);
    /* One that has ended already registers nothing. */
    c.pid = 60;
    CHECK_INT(set(c, "a", hourly), ESRCH);
    CHECK_INT(f.nwatches, 1);
    close_world();
}

static void test_criteria(void)
{
    static const struct activity_criteria wrong[] = {
        {MAX_SECONDS * 1000 + 1, 0, 0, false},
        {0, UINT64_MAX, 0, false},
        {0, 0, MAX_SECONDS * 1000 + 1, true},
        {0, 0, 0, true},
    };
    struct activity_criteria longest = {MAX_SECONDS * 1000, MAX_SECONDS * 1000, MAX_SECONDS * 1000,
                                        true};
    struct activity_criteria got;
    enum activity_state state;
    struct activity_caller c;
    struct answer a;
    char name[ACTIVITY_NAME_MAX + 1];

    open_world();
    c = process(50, 501);
    for (size_t i = 0; i < sizeof(wrong) / sizeof(wrong[0]); i++) {
        CHECK_INT(set(c, "a", wrong[i]), EINVAL);
    }
    CHECK_INT(set(c, "", once), EINVAL);
    CHECK_INT(set(c, "a\nb", once), EINVAL);
    memset(name, 'n', sizeof(name));
    name[ACTIVITY_NAME_MAX] = '\0';
    CHECK_INT(set(c, name, once), EINVAL);
    CHECK(rt.activities == NULL);
    name[ACTIVITY_NAME_MAX - 1] = '\0';
    CHECK_INT(set(c, name, longest), 0);
    CHECK_INT(activity_get(&rt, &c, name, &got, &state), 0);
    CHECK(got.delay_ms == longest.delay_ms && got.interval_ms == longest.interval_ms &&
          got.grace_ms == longest.grace_ms && got.repeating);
    CHECK_INT(activity_unset(&rt, &c, name), 0);

    /* Other criteria start the time again, also while it runs. */
    CHECK_INT(set(c, "a", hourly), 0);
    pass(29 * MINUTE);
    CHECK_INT(set(c, "a", (struct activity_criteria){10 * SECOND, 0, 0, false}), 0);
    CHECK_INT(wait_for(c, &a), 0);
    pass(10 * SECOND);
    GOT(a, "a");
    CHECK_INT(set(c, "a", (struct activity_criteria){20 * SECOND, 0, 0, false}), 0);
    CHECK_INT(state_of(c, "a"), ACTIVITY_RUN);
    CHECK_INT(report(c, "a", ACTIVITY_DONE), 0);
    CHECK_INT(state_of(c, "a"), ACTIVITY_WAIT);
    CHECK_INT(wait_for(c, &a), 0);
    pass(20 * SECOND - 1);
    CHECK_INT(a.calls, 0);
    pass(1);
    GOT(a, "a");
    /* One that runs once and registers itself again, with the same words. */
    CHECK_INT(set(c, "a", (struct activity_criteria){20 * SECOND, 0, 0, false}), 0);
    CHECK_INT(report(c, "a", ACTIVITY_RUN), 0);
    CHECK_INT(set(c, "a", (struct activity_criteria){20 * SECOND, 0, 0, false}), 0);
    CHECK_INT(report(c, "a", ACTIVITY_DONE), 0);
    CHECK_INT(wait_for(c, &a), 0);
    pass(20 * SECOND);
    GOT(a, "a");
    /* A registration that was sent twice is not that. */
    CHECK_INT(set(c, "a", (struct activity_criteria){20 * SECOND, 0, 0, false}), 0);
    CHECK_INT(report(c, "a", ACTIVITY_DONE), 0);
    CHECK(rt.activities == NULL);
    close_world();
}

static void test_limits(void)
{
    struct activity_caller c[6];
    char name[16];

    open_world();
    for (int p = 0; p < 6; p++) {
        c[p] = process(50 + p, p < 5 ? 501 : 0);
    }
    for (int p = 0; p < 4; p++) {
        for (unsigned i = 0; i < OWNER_ACTIVITIES_MAX; i++) {
            snprintf(name, sizeof(name), "a%u", i);
            CHECK_INT(set(c[p], name, hourly), 0);
        }
        CHECK_INT(set(c[p], "more", hourly), ENOSPC);
    }
    /* The fifth process of the user gets none, and leaves nothing. */
    CHECK_INT(set(c[4], "a", hourly), ENOSPC);
    CHECK_INT(f.nwatches, 4);
    CHECK_INT(set(c[5], "a", hourly), 0);
    CHECK_INT(activity_unset(&rt, &c[0], "a7"), 0);
    CHECK_INT(set(c[4], "a", hourly), 0);
    CHECK_INT(set(c[0], "more", hourly), ENOSPC);
    activity_process_gone(&rt, 51);
    CHECK_INT(set(c[0], "more", hourly), 0);
    close_world();
}

/* One turn does a part; the loop does not sleep before the rest. */
static void test_many_due(void)
{
    static struct answer a[200];
    unsigned answers = 0;
    unsigned turns = 0;

    open_world();
    for (int i = 0; i < 200; i++) {
        struct activity_caller c = process(1000 + i, 600 + (uid_t)i);

        /* The others may wait, but share the wake of the first. */
        CHECK_INT(set(c, "a", (struct activity_criteria){SECOND, i == 0 ? 0 : HOUR, 0, false}), 0);
        CHECK_INT(wait_for(c, &a[i]), 0);
    }
    f.now_ms += SECOND;
    while (rt.timers.first != NULL && rt.timers.first->deadline_ms <= f.now_ms) {
        activity_timer(&rt, rt.timers.first, f.now_ms);
        turns++;
    }
    for (int i = 0; i < 200; i++) {
        answers += a[i].calls;
    }
    CHECK_INT(answers, 200);
    CHECK_INT(turns, 4);
    close_world();
}

static void test_no_memory(void)
{
    struct activity_caller c;
    struct service *svc;
    long live;
    int failed = 0;

    open_world();
    svc = running("job");
    c = process(50, 501);
    live = f.live;
    for (int who = 0; who < 2; who++) {
        struct activity_caller caller = who == 0 ? c : of(svc);

        for (long at = 1;; at++) {
            int error;

            f.fail_at = f.alloc_calls + at;
            error = set(caller, "a", hourly);
            f.fail_at = 0;
            if (error == 0) {
                break;
            }
            failed++;
            CHECK_INT(error, ENOMEM);
            CHECK(rt.activities == NULL && svc->activities == NULL);
            CHECK_INT(f.nwatches, 0);
            CHECK_INT(f.live, live);
        }
        /* The second keeps the first as it is. */
        f.fail_at = f.alloc_calls + 1;
        CHECK_INT(set(caller, "b", hourly), ENOMEM);
        f.fail_at = 0;
        CHECK_INT(state_of(caller, "a"), ACTIVITY_WAIT);
        CHECK_INT(activity_unset(&rt, &caller, "a"), 0);
        CHECK_INT(f.live, live);
    }
    CHECK_INT(failed, 8);
    f.watch_error = ENOMEM;
    CHECK_INT(set(c, "a", hourly), ENOMEM);
    CHECK(rt.activities == NULL);
    close_world();
}

static void test_shutdown(void)
{
    struct service *svc;
    struct activity_caller c;
    struct activity_caller ready;
    struct answer a;
    struct answer b;

    open_world();
    svc = running("job");
    CHECK_INT(set(of(svc), "a", (struct activity_criteria){SECOND, 0, 0, false}), 0);
    end(svc);
    c = process(50, 501);
    CHECK_INT(set(c, "a", (struct activity_criteria){SECOND, 0, 0, false}), 0);
    CHECK_INT(wait_for(c, &a), 0);
    ready = process(51, 501);
    CHECK_INT(set(ready, "a", once), 0);
    settle();
    fake_add_signal(&f, SIGTERM);
    pass(MINUTE);
    CHECK_INT(svc->runs, 1);
    CHECK_INT(a.calls, 0);
    CHECK_INT(wait_for(ready, &b), 0);
    CHECK_INT(b.calls, 0);
    close_world();
    CHECK_INT(b.error, ECANCELED);
    CHECK_INT(a.error, ECANCELED);
}

/*
 * Random requests of two jobs and four processes. A repeating activity runs at most once in
 * an interval, nothing runs before it is due, no answer comes to nobody, and all that is
 * due and asked for is given out.
 */
#define NAMES 3
#define OWNERS 6

static uint32_t random_state;

static unsigned below(unsigned n)
{
    random_state = random_state * 1103515245u + 12345u;
    return (random_state >> 12) % n;
}

struct known {
    bool set;
    struct activity_criteria criteria;
    uint64_t not_before_ms;
    uint64_t at_latest_ms;
    enum activity_state state;
};

static uint64_t continuous(void)
{
    return f.now_ms + rt.asleep_ms;
}

static void know(struct known *k, uint64_t due_ms)
{
    k->state = ACTIVITY_WAIT;
    k->not_before_ms = due_ms;
    k->at_latest_ms = due_ms + k->criteria.grace_ms;
}

static void random_run(unsigned seed, unsigned *runs)
{
    static struct answer answers[OWNERS];
    struct known known[OWNERS][NAMES];
    struct activity_caller callers[OWNERS];
    bool waits[OWNERS];
    static const char *const names[NAMES] = {"x", "y", "z"};
    int before = failures;

    memset(known, 0, sizeof(known));
    memset(waits, 0, sizeof(waits));
    memset(answers, 0, sizeof(answers));
    random_state = seed;
    open_world();
    for (int o = 0; o < OWNERS; o++) {
        callers[o] = o < 2 ? of(running(o == 0 ? "j0" : "j1")) : process(50 + o, 501);
    }
    for (int step = 0; step < 400 && failures == before; step++) {
        int o = (int)below(OWNERS);
        int n = (int)below(NAMES);
        struct known *k = &known[o][n];
        struct activity_caller c = callers[o];
        bool any = false;
        int error;

        for (int i = 0; i < NAMES; i++) {
            any |= known[o][i].set;
        }
        switch (below(8)) {
        case 0:
            if (!k->set || k->state == ACTIVITY_WAIT) {
                k->criteria.delay_ms = below(100) * SECOND;
                k->criteria.grace_ms = below(3) * below(60) * SECOND;
                k->criteria.interval_ms = (1 + below(200)) * SECOND;
                k->criteria.repeating = below(2) == 0;
                k->set = true;
                CHECK_INT(set(c, names[n], k->criteria), 0);
                know(k, continuous() + k->criteria.delay_ms);
            }
            break;
        case 1:
            CHECK_INT(activity_unset(&rt, &c, names[n]), k->set ? 0 : ENOENT);
            k->set = false;
            break;
        case 2:
        case 3:
            if (!waits[o]) {
                error = wait_for(c, &answers[o]);
                CHECK_INT(error, any ? 0 : ENOENT);
                waits[o] = error == 0;
            }
            break;
        case 4:
        case 5:
            if (k->set && k->state != ACTIVITY_WAIT) {
                bool defers = below(3) == 0;

                CHECK_INT(report(c, names[n], defers ? ACTIVITY_DEFER : ACTIVITY_DONE), 0);
                if (defers) {
                    know(k, continuous() + (k->criteria.interval_ms > 600 * SECOND
                                                ? k->criteria.interval_ms / 10
                                                : MINUTE));
                }
                else if (k->criteria.repeating) {
                    /* Within the next interval; the exact grid has its own test. */
                    know(k, continuous() + 1);
                    k->at_latest_ms += k->criteria.interval_ms;
                }
                else {
                    k->set = false;
                }
            }
            else {
                CHECK_INT(report(c, names[n], ACTIVITY_DONE), k->set ? EINVAL : ENOENT);
            }
            break;
        case 6:
            fake_sleep(&f, below(100) * SECOND);
            settle();
            break;
        default:
            pass(below(60) * SECOND);
            break;
        }
        any = false;
        for (int i = 0; i < NAMES; i++) {
            any |= known[o][i].set;
        }
        for (int i = 0; i < OWNERS; i++) {
            if (waits[i] && answers[i].calls != 0) {
                waits[i] = false;
                if (answers[i].error != 0) {
                    CHECK(i == o && !any && answers[i].error == ENOENT);
                    continue;
                }
                k = &known[i][answers[i].name[0] - 'x'];
                CHECK(k->set && k->state == ACTIVITY_WAIT);
                CHECK(continuous() >= k->not_before_ms);
                k->state = ACTIVITY_RUN;
                ++*runs;
                CHECK_INT(report(callers[i], answers[i].name, ACTIVITY_RUN), 0);
            }
            for (int j = 0; j < NAMES && waits[i]; j++) {
                k = &known[i][j];
                CHECK(!k->set || k->state != ACTIVITY_WAIT || continuous() <= k->at_latest_ms ||
                      step == 0);
            }
        }
    }
    if (failures != before) {
        printf("activity: seed %u\n", seed);
    }
    close_world();
}

static void test_random(void)
{
    int before = failures;
    unsigned runs = 0;

    for (unsigned seed = 1; seed <= 300 && failures == before; seed++) {
        random_run(seed, &runs);
    }
    CHECK(runs > 3000);
}

void run_activity_tests(void)
{
    test_once();
    test_lost_answer();
    test_repeating();
    test_defer();
    test_one_wake();
    test_job();
    test_job_states();
    test_process();
    test_criteria();
    test_limits();
    test_many_due();
    test_no_memory();
    test_shutdown();
    test_random();
}
