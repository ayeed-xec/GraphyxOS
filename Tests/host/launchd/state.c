/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#include "check.h"
#include "fake_platform.h"
#include "launchd.h"
#include "platform.h"

#include <errno.h>
#include <string.h>

static void base_def(struct definition *def)
{
    memset(def, 0, sizeof(*def));
    strcpy(def->label, "com.example.state");
    def->throttle_ms = 10000;
    def->exit_timeout_ms = 20000;
    def->process_type = PROC_STANDARD;
}

static const char *const state_order[8] = {
    "loaded", "waiting", "spawning", "running", "exiting", "throttled", "disabled", "removed",
};

static void setup_state(struct service *svc, struct definition *def, enum state state,
                        uint64_t now_ms)
{
    if (def->label[0] == '\0') {
        base_def(def);
    }
    service_init(svc, def);
    svc->state = state;
    svc->started = state == STATE_RUNNING || state == STATE_EXITING || state == STATE_THROTTLED;
    switch (state) {
    case STATE_RUNNING:
        svc->pid = 200;
        svc->pgid = 200;
        svc->runs = 1;
        svc->last_start_ms = now_ms > 20000 ? now_ms - 20000 : 0;
        svc->run_started_ms = now_ms > 20000 ? now_ms - 20000 : 0;
        break;
    case STATE_EXITING:
        svc->pid = 200;
        svc->pgid = 200;
        svc->runs = 1;
        svc->stop_requested = true;
        svc->last_start_ms = now_ms > 20000 ? now_ms - 20000 : 0;
        svc->run_started_ms = now_ms > 20000 ? now_ms - 20000 : 0;
        svc->exit_deadline_ms = now_ms + 20000;
        break;
    case STATE_THROTTLED:
        svc->last_start_ms = now_ms > 20000 ? now_ms - 20000 : 0;
        svc->throttle_deadline_ms = now_ms + 5000;
        break;
    case STATE_DISABLED:
        svc->disabled_flag = true;
        svc->def.disabled = true;
        break;
    default:
        break;
    }
}

/*
 * Docs/spec/launchd.md "Service state machine", one row per event and one
 * column per state in state_order. Defaults: KeepAlive false, RunAtLoad false,
 * ExitTimeOut 20 s, ThrottleInterval 10 s, the job last started 20 s ago, and
 * an argument with no pending start.
 */
static const enum state expected[EV_COUNT][8] = {
    [EV_LOAD] =
        {
            STATE_LOADED,
            STATE_WAITING,
            STATE_SPAWNING,
            STATE_RUNNING,
            STATE_EXITING,
            STATE_THROTTLED,
            STATE_DISABLED,
            STATE_REMOVED,
        },
    [EV_START] =
        {
            STATE_WAITING,
            STATE_WAITING,
            STATE_WAITING,
            STATE_RUNNING,
            STATE_EXITING,
            STATE_WAITING,
            STATE_DISABLED,
            STATE_REMOVED,
        },
    [EV_SPAWN_OK] =
        {
            STATE_LOADED,
            STATE_RUNNING,
            STATE_RUNNING,
            STATE_RUNNING,
            STATE_EXITING,
            STATE_THROTTLED,
            STATE_DISABLED,
            STATE_REMOVED,
        },
    [EV_SPAWN_FAIL] =
        {
            STATE_LOADED,
            STATE_LOADED,
            STATE_LOADED,
            STATE_LOADED,
            STATE_LOADED,
            STATE_THROTTLED,
            STATE_DISABLED,
            STATE_REMOVED,
        },
    [EV_EXIT] =
        {
            STATE_LOADED,
            STATE_WAITING,
            STATE_SPAWNING,
            STATE_LOADED,
            STATE_LOADED,
            STATE_THROTTLED,
            STATE_DISABLED,
            STATE_REMOVED,
        },
    [EV_STOP] =
        {
            STATE_LOADED,
            STATE_LOADED,
            STATE_LOADED,
            STATE_EXITING,
            STATE_EXITING,
            STATE_LOADED,
            STATE_DISABLED,
            STATE_REMOVED,
        },
    [EV_SIGTERM_TIMEOUT] =
        {
            STATE_LOADED,
            STATE_WAITING,
            STATE_SPAWNING,
            STATE_RUNNING,
            STATE_EXITING,
            STATE_THROTTLED,
            STATE_DISABLED,
            STATE_REMOVED,
        },
    [EV_THROTTLE_EXPIRED] =
        {
            STATE_LOADED,
            STATE_WAITING,
            STATE_SPAWNING,
            STATE_RUNNING,
            STATE_EXITING,
            STATE_LOADED,
            STATE_DISABLED,
            STATE_REMOVED,
        },
    [EV_CHECK_IN] =
        {
            STATE_LOADED,
            STATE_WAITING,
            STATE_SPAWNING,
            STATE_RUNNING,
            STATE_EXITING,
            STATE_THROTTLED,
            STATE_DISABLED,
            STATE_REMOVED,
        },
    [EV_MESSAGE] =
        {
            STATE_WAITING,
            STATE_WAITING,
            STATE_SPAWNING,
            STATE_RUNNING,
            STATE_EXITING,
            STATE_THROTTLED,
            STATE_DISABLED,
            STATE_REMOVED,
        },
    [EV_SOCKET] =
        {
            STATE_WAITING,
            STATE_WAITING,
            STATE_SPAWNING,
            STATE_RUNNING,
            STATE_EXITING,
            STATE_THROTTLED,
            STATE_DISABLED,
            STATE_REMOVED,
        },
    [EV_TIMER] =
        {
            STATE_WAITING,
            STATE_WAITING,
            STATE_SPAWNING,
            STATE_RUNNING,
            STATE_EXITING,
            STATE_THROTTLED,
            STATE_DISABLED,
            STATE_REMOVED,
        },
    [EV_PATH] =
        {
            STATE_WAITING,
            STATE_WAITING,
            STATE_SPAWNING,
            STATE_RUNNING,
            STATE_EXITING,
            STATE_THROTTLED,
            STATE_DISABLED,
            STATE_REMOVED,
        },
    [EV_STREAM] =
        {
            STATE_WAITING,
            STATE_WAITING,
            STATE_SPAWNING,
            STATE_RUNNING,
            STATE_EXITING,
            STATE_THROTTLED,
            STATE_DISABLED,
            STATE_REMOVED,
        },
    [EV_KEEPALIVE] =
        {
            STATE_LOADED,
            STATE_LOADED,
            STATE_SPAWNING,
            STATE_RUNNING,
            STATE_EXITING,
            STATE_LOADED,
            STATE_DISABLED,
            STATE_REMOVED,
        },
    [EV_JOB_ENABLE] =
        {
            STATE_LOADED,
            STATE_WAITING,
            STATE_SPAWNING,
            STATE_RUNNING,
            STATE_EXITING,
            STATE_THROTTLED,
            STATE_LOADED,
            STATE_REMOVED,
        },
    [EV_JOB_DISABLE] =
        {
            STATE_DISABLED,
            STATE_DISABLED,
            STATE_SPAWNING,
            STATE_RUNNING,
            STATE_EXITING,
            STATE_DISABLED,
            STATE_DISABLED,
            STATE_REMOVED,
        },
    [EV_REMOVE] =
        {
            STATE_REMOVED,
            STATE_REMOVED,
            STATE_SPAWNING,
            STATE_EXITING,
            STATE_EXITING,
            STATE_REMOVED,
            STATE_REMOVED,
            STATE_REMOVED,
        },
    [EV_SHUTDOWN] =
        {
            STATE_LOADED,
            STATE_LOADED,
            STATE_LOADED,
            STATE_EXITING,
            STATE_EXITING,
            STATE_LOADED,
            STATE_DISABLED,
            STATE_REMOVED,
        },
    [EV_UNKNOWN] =
        {
            STATE_LOADED,
            STATE_WAITING,
            STATE_SPAWNING,
            STATE_RUNNING,
            STATE_EXITING,
            STATE_THROTTLED,
            STATE_DISABLED,
            STATE_REMOVED,
        },
};

static void test_matrix(void)
{
    struct fake_platform f;
    struct log log;
    int event;
    int state;

    fake_platform_init(&f);
    log_init(&log, &f.p);
    for (event = 0; event < EV_COUNT; event++) {
        for (state = 0; state < 8; state++) {
            struct definition def;
            struct service svc;
            struct event_arg arg;

            base_def(&def);
            setup_state(&svc, &def, (enum state)state, 100000);
            memset(&arg, 0, sizeof(arg));
            arg.now_ms = 100000;
            arg.pid = 300;
            arg.status = 1;
            arg.error = 5;
            if (event == EV_KEEPALIVE) {
                svc.because = REASON_KEEP_ALIVE; /* the condition was the only reason */
            }
            if (event == EV_EXIT && state == STATE_EXITING) {
                arg.status = 0;
            }
            (void)service_event(&svc, (enum event)event, &arg, &log);
            if (svc.state != expected[event][state]) {
                printf("state table %s/%s: got %s want %s\n", event_name((enum event)event),
                       state_order[state], state_name(svc.state),
                       state_name(expected[event][state]));
                failures++;
            }
            checks++;
        }
    }
    fake_platform_free(&f);
}

static void test_lifecycle(void)
{
    struct fake_platform f;
    struct log log;
    struct definition def;
    struct service svc;
    struct event_arg arg;
    uint32_t actions;

    fake_platform_init(&f);
    log_init(&log, &f.p);
    base_def(&def);

    /* loaded -> waiting (spawn) -> spawning -> running -> loaded */
    setup_state(&svc, &def, STATE_LOADED, 0);
    memset(&arg, 0, sizeof(arg));
    actions = service_event(&svc, EV_START, &arg, &log);
    CHECK((actions & (ACT_SPAWN | ACT_CANCEL_TIMERS)) == (ACT_SPAWN | ACT_CANCEL_TIMERS));
    CHECK(svc.state == STATE_WAITING);
    arg.now_ms = 0;
    arg.pid = 500;
    svc.state = STATE_SPAWNING;
    actions = service_event(&svc, EV_SPAWN_OK, &arg, &log);
    CHECK((actions & ACT_CANCEL_TIMERS) != 0);
    CHECK(svc.state == STATE_RUNNING);
    CHECK_INT(svc.pid, 500);
    CHECK_INT(svc.pgid, 500);
    CHECK_INT(svc.runs, 1);
    CHECK_INT(svc.last_start_ms, 0);
    arg.now_ms = 3000;
    arg.status = 0;
    actions = service_event(&svc, EV_EXIT, &arg, &log);
    CHECK((actions & ACT_KILL_GROUP) != 0);
    CHECK_INT(svc.dead_pgid, 500);
    CHECK(svc.state == STATE_LOADED);
    CHECK_INT(svc.pid, 0);
    CHECK_INT(svc.crashes, 0);

    /* Start pending while running: throttled at last_start + interval. */
    setup_state(&svc, &def, STATE_LOADED, 0);
    memset(&arg, 0, sizeof(arg));
    (void)service_event(&svc, EV_START, &arg, &log);
    arg.pid = 500;
    svc.state = STATE_SPAWNING;
    (void)service_event(&svc, EV_SPAWN_OK, &arg, &log);
    actions = service_event(&svc, EV_START, &arg, &log);
    CHECK(actions == ACT_NONE);
    CHECK(svc.pending_start);
    arg.now_ms = 3000;
    arg.status = 1;
    actions = service_event(&svc, EV_EXIT, &arg, &log);
    CHECK((actions & ACT_ARM_THROTTLE) != 0);
    CHECK((actions & ACT_KILL_GROUP) != 0);
    CHECK(svc.state == STATE_THROTTLED);
    CHECK_INT(svc.throttle_deadline_ms, 10000);
    CHECK_INT(svc.crashes, 0);
    CHECK_INT(svc.exits.count, 1);
    CHECK_INT(exits_get(&svc.exits, 0)->status, 1);
    CHECK_INT(exits_get(&svc.exits, 0)->pid, 500);
    CHECK_INT(service_next_deadline(&svc), 10000);
    arg.now_ms = 10000;
    actions = service_event(&svc, EV_THROTTLE_EXPIRED, &arg, &log);
    CHECK((actions & ACT_SPAWN) != 0);
    CHECK(svc.state == STATE_WAITING);
    CHECK(!svc.pending_start);
    arg.pid = 501;
    svc.state = STATE_SPAWNING;
    (void)service_event(&svc, EV_SPAWN_OK, &arg, &log);
    CHECK_INT(svc.runs, 2);

    /* A run longer than ThrottleInterval restarts without throttling. */
    setup_state(&svc, &def, STATE_RUNNING, 0);
    (void)service_event(&svc, EV_START, &arg, &log);
    arg.now_ms = 90000;
    arg.status = 0;
    actions = service_event(&svc, EV_EXIT, &arg, &log);
    CHECK((actions & ACT_SPAWN) != 0);
    CHECK((actions & ACT_ARM_THROTTLE) == 0);
    CHECK(svc.state == STATE_WAITING);

    /* KeepAlive keeps restarting through the throttle. */
    base_def(&def);
    def.keep_alive = true;
    setup_state(&svc, &def, STATE_RUNNING, 0);
    memset(&arg, 0, sizeof(arg));
    arg.now_ms = 3000;
    arg.status = 0;
    actions = service_event(&svc, EV_EXIT, &arg, &log);
    CHECK((actions & ACT_ARM_THROTTLE) != 0);
    CHECK(svc.state == STATE_THROTTLED);
    arg.now_ms = 10000;
    actions = service_event(&svc, EV_THROTTLE_EXPIRED, &arg, &log);
    CHECK((actions & ACT_SPAWN) != 0);
    CHECK(svc.state == STATE_WAITING);

    /* A KeepAlive condition that becomes true does not shorten a throttle. */
    setup_state(&svc, &def, STATE_THROTTLED, 100000);
    memset(&arg, 0, sizeof(arg));
    arg.now_ms = 100000;
    arg.holds = true;
    actions = service_event(&svc, EV_KEEPALIVE, &arg, &log);
    CHECK((actions & ACT_SPAWN) == 0);
    CHECK(svc.state == STATE_THROTTLED);
    CHECK_INT(service_next_deadline(&svc), 105000);

    /*
     * A condition of paths is known as it was before the job ended, and the job may have
     * changed it: it is no reason for a start until the engine says so again. Other
     * conditions stay what they are.
     */
    for (int asked = 0; asked < 2; asked++) {
        setup_state(&svc, &def, STATE_RUNNING, 1000);
        svc.condition_holds = true;
        svc.condition_asked = asked != 0;
        memset(&arg, 0, sizeof(arg));
        arg.now_ms = 100000;
        actions = service_event(&svc, EV_EXIT, &arg, &log);
        CHECK_INT((actions & ACT_SPAWN) != 0, !asked);
        CHECK_INT(svc.state, asked ? STATE_LOADED : STATE_WAITING);
        CHECK_INT(svc.condition_holds, !asked);
        arg.holds = true;
        actions = service_event(&svc, EV_KEEPALIVE, &arg, &log);
        CHECK_INT((actions & ACT_SPAWN) != 0, asked);
        CHECK_INT(svc.state, STATE_WAITING);
    }

    /* Spawn fail: retried when wanted, otherwise back to loaded. */
    base_def(&def);
    setup_state(&svc, &def, STATE_WAITING, 1000);
    memset(&arg, 0, sizeof(arg));
    arg.now_ms = 1000;
    arg.error = 2;
    actions = service_event(&svc, EV_SPAWN_FAIL, &arg, &log);
    CHECK(actions == ACT_CANCEL_TIMERS);
    CHECK(svc.state == STATE_LOADED);
    CHECK_INT(svc.throttle_deadline_ms, 0);
    svc.pending_start = true;
    svc.state = STATE_WAITING;
    actions = service_event(&svc, EV_SPAWN_FAIL, &arg, &log);
    CHECK((actions & ACT_ARM_THROTTLE) != 0);
    CHECK(svc.state == STATE_THROTTLED);
    CHECK_INT(svc.throttle_deadline_ms, 11000);

    /* xpcproxy setup failure after spawn: the job never ran. */
    setup_state(&svc, &def, STATE_RUNNING, 1000);
    memset(&arg, 0, sizeof(arg));
    arg.now_ms = 1000;
    arg.error = 13;
    arg.spawn_step = "root";
    {
        int exited_before = fake_log_count_with(&f, "exited with status");

        actions = service_event(&svc, EV_SPAWN_FAIL, &arg, &log);
        CHECK_INT(fake_log_count_with(&f, "exited with status"), exited_before);
    }
    CHECK(actions == ACT_CANCEL_TIMERS);
    CHECK(svc.state == STATE_LOADED);
    CHECK_INT(svc.pid, 0);
    CHECK_INT(svc.pgid, 0);
    CHECK_INT(svc.runs, 0);
    CHECK_INT(fake_log_count_with(&f, "setup failed at root: 13"), 1);

    /* Setup failure while stopping by remove: the job is removed. */
    setup_state(&svc, &def, STATE_EXITING, 1000);
    svc.remove_requested = true;
    actions = service_event(&svc, EV_SPAWN_FAIL, &arg, &log);
    CHECK((actions & ACT_FREE) != 0);
    CHECK(svc.state == STATE_REMOVED);

    fake_platform_free(&f);
}

static void test_stop_exit_remove(void)
{
    struct fake_platform f;
    struct log log;
    struct definition def;
    struct service svc;
    struct event_arg arg;
    uint32_t actions;

    fake_platform_init(&f);
    log_init(&log, &f.p);
    base_def(&def);

    /* Stop: SIGTERM, exit timeout, SIGKILL, clean exit is not a crash. */
    setup_state(&svc, &def, STATE_RUNNING, 1000);
    memset(&arg, 0, sizeof(arg));
    arg.now_ms = 1000;
    actions = service_event(&svc, EV_STOP, &arg, &log);
    CHECK((actions & ACT_SIGTERM) != 0);
    CHECK((actions & ACT_ARM_EXIT_TIMEOUT) != 0);
    CHECK(svc.state == STATE_EXITING);
    CHECK(svc.stop_requested);
    CHECK_INT(svc.exit_deadline_ms, 21000);
    arg.now_ms = 21000;
    actions = service_event(&svc, EV_SIGTERM_TIMEOUT, &arg, &log);
    CHECK((actions & ACT_SIGKILL) != 0);
    CHECK(svc.killed_by_us);
    CHECK(svc.state == STATE_EXITING);
    arg.signal = 9;
    arg.status = 0;
    actions = service_event(&svc, EV_EXIT, &arg, &log);
    CHECK(svc.state == STATE_LOADED);
    CHECK_INT(svc.crashes, 0);
    CHECK(!svc.killed_by_us);
    CHECK(!svc.stop_requested);
    CHECK((actions & ACT_KILL_GROUP) != 0);

    /* ExitTimeOut 0: no deadline, no timer. */
    base_def(&def);
    def.exit_timeout_ms = 0;
    setup_state(&svc, &def, STATE_RUNNING, 1000);
    actions = service_event(&svc, EV_STOP, &arg, &log);
    CHECK((actions & ACT_SIGTERM) != 0);
    CHECK((actions & ACT_ARM_EXIT_TIMEOUT) == 0);
    CHECK((actions & ACT_CANCEL_TIMERS) != 0);
    CHECK_INT(svc.exit_deadline_ms, 0);
    CHECK_INT(service_next_deadline(&svc), 0);

    /* Remove while running: stop, then free. */
    base_def(&def);
    setup_state(&svc, &def, STATE_RUNNING, 1000);
    actions = service_event(&svc, EV_REMOVE, &arg, &log);
    CHECK((actions & ACT_SIGTERM) != 0);
    CHECK(svc.state == STATE_EXITING);
    CHECK(svc.remove_requested && svc.stop_requested);
    arg.signal = 15;
    actions = service_event(&svc, EV_EXIT, &arg, &log);
    CHECK((actions & ACT_FREE) != 0);
    CHECK(svc.state == STATE_REMOVED);

    /* Remove while loaded frees immediately. */
    setup_state(&svc, &def, STATE_LOADED, 1000);
    actions = service_event(&svc, EV_REMOVE, &arg, &log);
    CHECK((actions & ACT_FREE) != 0);
    CHECK(svc.state == STATE_REMOVED);

    /* Remove while spawning: kill the job once spawn_ok arrives. */
    setup_state(&svc, &def, STATE_SPAWNING, 1000);
    actions = service_event(&svc, EV_REMOVE, &arg, &log);
    CHECK(actions == ACT_NONE);
    CHECK(svc.state == STATE_SPAWNING);
    CHECK(svc.remove_requested);
    memset(&arg, 0, sizeof(arg));
    arg.now_ms = 1000;
    arg.pid = 600;
    actions = service_event(&svc, EV_SPAWN_OK, &arg, &log);
    CHECK((actions & ACT_SIGKILL) != 0);
    CHECK(svc.state == STATE_EXITING);
    CHECK_INT(svc.pid, 600);
    arg.signal = 9;
    actions = service_event(&svc, EV_EXIT, &arg, &log);
    CHECK((actions & ACT_FREE) != 0);
    CHECK(svc.state == STATE_REMOVED);

    /* STOP while waiting cancels the start. */
    setup_state(&svc, &def, STATE_WAITING, 1000);
    actions = service_event(&svc, EV_STOP, &arg, &log);
    CHECK(svc.state == STATE_LOADED);
    CHECK(!svc.pending_start);
    CHECK((actions & ACT_CANCEL_TIMERS) != 0);

    /* LaunchOnlyOnce runs once and then refuses starts. */
    base_def(&def);
    def.launch_only_once = true;
    setup_state(&svc, &def, STATE_RUNNING, 0);
    memset(&arg, 0, sizeof(arg));
    arg.now_ms = 3000;
    arg.status = 0;
    actions = service_event(&svc, EV_EXIT, &arg, &log);
    CHECK((actions & ACT_SPAWN) == 0);
    CHECK(svc.state == STATE_LOADED);
    CHECK(svc.spent);
    actions = service_event(&svc, EV_START, &arg, &log);
    CHECK(actions == ACT_NONE);
    CHECK(svc.state == STATE_LOADED);

    /* RemoveAfterExit: gone after one process, whatever else would start it again. */
    base_def(&def);
    def.remove_after_exit = true;
    def.keep_alive = true;
    setup_state(&svc, &def, STATE_RUNNING, 0);
    svc.pending_start = true;
    memset(&arg, 0, sizeof(arg));
    arg.now_ms = 3000;
    actions = service_event(&svc, EV_EXIT, &arg, &log);
    CHECK((actions & ACT_SPAWN) == 0);
    CHECK((actions & ACT_FREE) != 0);
    CHECK((actions & ACT_KILL_GROUP) != 0);
    CHECK(svc.state == STATE_REMOVED);

    /* AbandonProcessGroup leaves the group alone on exit. */
    base_def(&def);
    def.abandon_process_group = true;
    setup_state(&svc, &def, STATE_RUNNING, 0);
    memset(&arg, 0, sizeof(arg));
    arg.now_ms = 3000;
    arg.status = 0;
    actions = service_event(&svc, EV_EXIT, &arg, &log);
    CHECK((actions & ACT_KILL_GROUP) == 0);
    CHECK_INT(svc.dead_pgid, 0);

    /* Disable while running: stays running, disabled after exit. */
    base_def(&def);
    setup_state(&svc, &def, STATE_RUNNING, 0);
    memset(&arg, 0, sizeof(arg));
    arg.now_ms = 1000;
    actions = service_event(&svc, EV_JOB_DISABLE, &arg, &log);
    CHECK(actions == ACT_NONE);
    CHECK(svc.state == STATE_RUNNING);
    CHECK(svc.disabled_flag);
    arg.now_ms = 3000;
    arg.status = 0;
    (void)service_event(&svc, EV_EXIT, &arg, &log);
    CHECK(svc.state == STATE_DISABLED);
    actions = service_event(&svc, EV_JOB_ENABLE, &arg, &log);
    CHECK(svc.state == STATE_LOADED);
    CHECK(!svc.disabled_flag);
    CHECK(!svc.def.disabled);

    fake_platform_free(&f);
}

static void test_ignore_once(void)
{
    struct fake_platform f;
    struct log log;
    struct definition def;
    struct service svc;
    struct event_arg arg;
    int i;

    fake_platform_init(&f);
    log_init(&log, &f.p);
    base_def(&def);
    setup_state(&svc, &def, STATE_LOADED, 1000);
    memset(&arg, 0, sizeof(arg));
    arg.now_ms = 1000;
    for (i = 0; i < 5; i++) {
        uint32_t actions = service_event(&svc, EV_LOAD, &arg, &log);

        CHECK(actions == ACT_NONE);
        CHECK(svc.state == STATE_LOADED);
    }
    CHECK_INT(fake_log_count_with(&f, "load ignored in state loaded"), 1);
    fake_platform_free(&f);
}

/* Demand obeys ThrottleInterval, LaunchOnlyOnce and Disabled, and is never lost. */
static void test_demand_rules(void)
{
    struct fake_platform f;
    struct log log;
    struct definition def;
    struct service svc;
    struct event_arg arg;
    uint32_t actions;

    fake_platform_init(&f);
    log_init(&log, &f.p);
    base_def(&def);

    /* The first start is immediate; one that follows an early death is not. */
    setup_state(&svc, &def, STATE_LOADED, 0);
    memset(&arg, 0, sizeof(arg));
    arg.now_ms = 1000;
    actions = service_event(&svc, EV_MESSAGE, &arg, &log);
    CHECK((actions & ACT_SPAWN) != 0);
    arg.pid = 500;
    (void)service_event(&svc, EV_SPAWN_OK, &arg, &log);
    arg.now_ms = 1200;
    arg.status = 1;
    (void)service_event(&svc, EV_EXIT, &arg, &log);
    CHECK(svc.state == STATE_LOADED);
    actions = service_event(&svc, EV_MESSAGE, &arg, &log);
    CHECK((actions & ACT_SPAWN) == 0);
    CHECK((actions & ACT_ARM_THROTTLE) != 0);
    CHECK(svc.state == STATE_THROTTLED);
    CHECK_INT(svc.throttle_deadline_ms, 11000);
    arg.now_ms = 11000;
    actions = service_event(&svc, EV_THROTTLE_EXPIRED, &arg, &log);
    CHECK((actions & ACT_SPAWN) != 0);

    /* A demand after the interval starts at once. */
    arg.pid = 501;
    arg.status = 0;
    (void)service_event(&svc, EV_SPAWN_OK, &arg, &log);
    (void)service_event(&svc, EV_EXIT, &arg, &log);
    arg.now_ms = 21000;
    actions = service_event(&svc, EV_MESSAGE, &arg, &log);
    CHECK((actions & ACT_SPAWN) != 0);

    /* A failed spawn keeps the demand and tries again under the throttle. */
    arg.error = 2;
    actions = service_event(&svc, EV_SPAWN_FAIL, &arg, &log);
    CHECK((actions & ACT_ARM_THROTTLE) != 0);
    CHECK(svc.state == STATE_THROTTLED);
    arg.now_ms = 31000;
    actions = service_event(&svc, EV_THROTTLE_EXPIRED, &arg, &log);
    CHECK((actions & ACT_SPAWN) != 0);

    /* LaunchOnlyOnce holds for a demand too. */
    base_def(&def);
    def.launch_only_once = true;
    setup_state(&svc, &def, STATE_RUNNING, 1000);
    arg.now_ms = 60000;
    (void)service_event(&svc, EV_EXIT, &arg, &log);
    CHECK(svc.spent);
    CHECK_INT(service_event(&svc, EV_MESSAGE, &arg, &log), ACT_NONE);
    CHECK(svc.state == STATE_LOADED);

    /* A message that comes while the job is throttled still waits after a stop. */
    base_def(&def);
    setup_state(&svc, &def, STATE_THROTTLED, 1000);
    svc.pending_start = false;
    CHECK_INT(service_event(&svc, EV_MESSAGE, &arg, &log), ACT_NONE);
    (void)service_event(&svc, EV_STOP, &arg, &log);
    CHECK(svc.state == STATE_THROTTLED);
    CHECK((service_event(&svc, EV_THROTTLE_EXPIRED, &arg, &log) & ACT_SPAWN) != 0);
    /* A timer that was due is over with the stop. */
    base_def(&def);
    setup_state(&svc, &def, STATE_THROTTLED, 1000);
    svc.pending_start = false;
    CHECK_INT(service_event(&svc, EV_TIMER, &arg, &log), ACT_NONE);
    (void)service_event(&svc, EV_STOP, &arg, &log);
    CHECK(svc.state == STATE_LOADED);

    /* A message for a disabled job starts it once it is enabled. */
    base_def(&def);
    setup_state(&svc, &def, STATE_DISABLED, 1000);
    CHECK_INT(service_event(&svc, EV_MESSAGE, &arg, &log), ACT_NONE);
    CHECK(svc.state == STATE_DISABLED);
    actions = service_event(&svc, EV_JOB_ENABLE, &arg, &log);
    CHECK((actions & ACT_SPAWN) != 0);
    CHECK(svc.state == STATE_WAITING);

    fake_platform_free(&f);
}

/*
 * Starts that end 100 ms later, wanted again at once by a message, until one is
 * throttled: how many there were before it.
 */
static unsigned starts_until_throttled(unsigned burst, struct service *svc, struct log *log,
                                       struct event_arg *arg)
{
    unsigned starts = 0;

    while (starts < 100) {
        if ((service_event(svc, EV_MESSAGE, arg, log) & ACT_SPAWN) == 0) {
            break;
        }
        arg->pid = 500;
        (void)service_event(svc, EV_SPAWN_OK, arg, log);
        arg->now_ms += 100;
        arg->signal = 11;
        (void)service_event(svc, EV_EXIT, arg, log);
        CHECK(svc->state == STATE_LOADED);
        starts++;
    }
    CHECK(svc->state == STATE_THROTTLED);
    CHECK_INT(svc->throttle_deadline_ms, arg->now_ms - 100ull * burst + svc->def.throttle_ms);
    return starts;
}

/* start_burst (ADR-260): so many starts in one ThrottleInterval. */
static void test_start_burst(void)
{
    static const unsigned bursts[] = {0, 1, 2, 5};
    struct fake_platform f;
    struct log log;
    struct definition def;
    struct service svc;
    struct event_arg arg;

    fake_platform_init(&f);
    log_init(&log, &f.p);
    for (size_t i = 0; i < sizeof(bursts) / sizeof(bursts[0]); i++) {
        unsigned want = bursts[i] > 1 ? bursts[i] : 1;

        base_def(&def);
        def.start_burst = bursts[i];
        setup_state(&svc, &def, STATE_LOADED, 0);
        memset(&arg, 0, sizeof(arg));
        arg.now_ms = 1000;
        for (int round = 0; round < 3; round++) {
            CHECK_INT(starts_until_throttled(want, &svc, &log, &arg), want);
            /* The interval is over; the burst is whole again after this start. */
            arg.now_ms = svc.throttle_deadline_ms;
            CHECK((service_event(&svc, EV_THROTTLE_EXPIRED, &arg, &log) & ACT_SPAWN) != 0);
            (void)service_event(&svc, EV_SPAWN_OK, &arg, &log);
            (void)service_event(&svc, EV_EXIT, &arg, &log);
            arg.now_ms += 20000;
        }

        /* A spawn that failed waits for a whole interval, burst or not. */
        CHECK((service_event(&svc, EV_MESSAGE, &arg, &log) & ACT_SPAWN) != 0);
        arg.error = 12;
        CHECK((service_event(&svc, EV_SPAWN_FAIL, &arg, &log) & ACT_ARM_THROTTLE) != 0);
        CHECK_INT(svc.throttle_deadline_ms, arg.now_ms + svc.def.throttle_ms);
        arg.now_ms += 100;
        (void)service_event(&svc, EV_JOB_DISABLE, &arg, &log);
        CHECK((service_event(&svc, EV_JOB_ENABLE, &arg, &log) & ACT_SPAWN) == 0);
        CHECK(svc.state == STATE_THROTTLED);
        CHECK_INT(svc.throttle_deadline_ms, arg.now_ms - 100 + svc.def.throttle_ms);
    }
    fake_platform_free(&f);
}

/*
 * After a failed start the next one that nobody asked for by hand waits a second at
 * least, whatever made it, however the start failed and whatever ThrottleInterval says.
 */
static void test_failure_pause(void)
{
    static const enum event events[] = {EV_MESSAGE, EV_SOCKET, EV_PATH,
                                        EV_STREAM,  EV_TIMER,  EV_KEEPALIVE};
    struct fake_platform f;
    struct log log;
    struct definition def;
    struct service svc;
    struct event_arg arg;

    fake_platform_init(&f);
    log_init(&log, &f.p);
    for (size_t i = 0; i < sizeof(events) / sizeof(events[0]); i++) {
        for (int async = 0; async < 2; async++) {
            unsigned spawns = 0;

            base_def(&def);
            def.throttle_ms = 0;
            setup_state(&svc, &def, STATE_LOADED, 0);
            memset(&arg, 0, sizeof(arg));
            arg.now_ms = 5000;
            arg.pid = 500;
            arg.error = 2;
            for (int turn = 0; turn < 100; turn++) {
                arg.holds = events[i] == EV_KEEPALIVE;
                if ((service_event(&svc, events[i], &arg, &log) & ACT_SPAWN) == 0) {
                    continue;
                }
                spawns++;
                if (async != 0) {
                    arg.spawn_step = "exec";
                    (void)service_event(&svc, EV_SPAWN_OK, &arg, &log);
                }
                (void)service_event(&svc, EV_SPAWN_FAIL, &arg, &log);
            }
            CHECK_INT(spawns, 1);
            CHECK(svc.state == STATE_THROTTLED);
            CHECK_INT(svc.throttle_deadline_ms, 6000);
            arg.now_ms = 6000;
            CHECK((service_event(&svc, EV_THROTTLE_EXPIRED, &arg, &log) & ACT_SPAWN) != 0);
        }
    }
    /* By hand it starts at once. */
    base_def(&def);
    setup_state(&svc, &def, STATE_LOADED, 0);
    (void)service_event(&svc, EV_START, &arg, &log);
    (void)service_event(&svc, EV_SPAWN_FAIL, &arg, &log);
    CHECK(svc.state == STATE_LOADED);
    CHECK((service_event(&svc, EV_START, &arg, &log) & ACT_SPAWN) != 0);
    fake_platform_free(&f);
}

/* A start that launchd owes is not lost to a failure; one by hand was answered. */
static void test_shortage(void)
{
    static const enum start_reason reasons[] = {REASON_LOAD, REASON_EVENT, REASON_REQUEST};
    static const int errors[] = {ENOMEM, EAGAIN, ENOENT};
    struct fake_platform f;
    struct log log;
    struct definition def;
    struct service svc;
    struct event_arg arg;

    fake_platform_init(&f);
    log_init(&log, &f.p);
    for (size_t i = 0; i < sizeof(reasons) / sizeof(reasons[0]); i++) {
        for (size_t e = 0; e < sizeof(errors) / sizeof(errors[0]); e++) {
            for (int async = 0; async < 2; async++) {
                /* What an event said is not said again, so its start is owed after any failure. */
                bool again = reasons[i] == REASON_EVENT ||
                             (reasons[i] != REASON_REQUEST && errors[e] != ENOENT);

                base_def(&def);
                setup_state(&svc, &def, STATE_LOADED, 0);
                memset(&arg, 0, sizeof(arg));
                arg.now_ms = 1000;
                arg.pid = 500;
                arg.reason = reasons[i];
                CHECK((service_event(&svc, EV_START, &arg, &log) & ACT_SPAWN) != 0);
                if (async != 0) {
                    (void)service_event(&svc, EV_SPAWN_OK, &arg, &log);
                }
                arg.error = errors[e];
                (void)service_event(&svc, EV_SPAWN_FAIL, &arg, &log);
                CHECK(svc.state == (again ? STATE_THROTTLED : STATE_LOADED));
                arg.now_ms = 11000;
                CHECK((service_event(&svc, EV_THROTTLE_EXPIRED, &arg, &log) & ACT_SPAWN) ==
                      (again ? ACT_SPAWN : 0));
                CHECK(!again || svc.because == reasons[i]);
            }
        }
    }
    fake_platform_free(&f);
}

/* A setup failure ends an XPC service for good; no other job. */
static void test_refused(void)
{
    static const int errors[] = {1, 2, 12, 11, 24, 23};
    struct fake_platform f;
    struct log log;
    struct definition def;
    struct service svc;
    struct event_arg arg;
    char path[] = "/a.xpc";

    fake_platform_init(&f);
    log_init(&log, &f.p);
    for (size_t i = 0; i < 2 * sizeof(errors) / sizeof(errors[0]); i++) {
        bool bundle = i % 2 == 0;
        bool refused = bundle && i / 2 < 2;

        base_def(&def);
        def.bundle_path = bundle ? path : NULL;
        setup_state(&svc, &def, STATE_RUNNING, 1000);
        memset(&arg, 0, sizeof(arg));
        arg.now_ms = 30000;
        arg.spawn_step = "exec";
        arg.error = errors[i / 2];
        svc.pending_start = true;
        (void)service_event(&svc, EV_SPAWN_FAIL, &arg, &log);
        CHECK(svc.refused == refused);
        CHECK(svc.state == (refused ? STATE_DISABLED : STATE_THROTTLED));
        if (refused) {
            (void)service_event(&svc, EV_JOB_ENABLE, &arg, &log);
            CHECK_INT(service_event(&svc, EV_MESSAGE, &arg, &log), ACT_NONE);
            CHECK_INT(service_event(&svc, EV_START, &arg, &log), ACT_NONE);
            CHECK((service_event(&svc, EV_REMOVE, &arg, &log) & ACT_FREE) != 0);
        }
    }
    fake_platform_free(&f);
}

struct bench {
    struct fake_platform f;
    struct log log;
    struct service svc;
};

static uint32_t tell(struct bench *b, enum event event, uint64_t now_ms)
{
    struct event_arg arg;

    memset(&arg, 0, sizeof(arg));
    arg.now_ms = now_ms;
    arg.pid = 300;
    return service_event(&b->svc, event, &arg, &b->log);
}

/* A job that was started at 0 and runs. */
static void running_job(struct bench *b, bool keep_alive, bool once)
{
    struct definition def;

    base_def(&def);
    def.keep_alive = keep_alive;
    def.launch_only_once = once;
    service_init(&b->svc, &def);
    (void)tell(b, EV_START, 0);
    (void)tell(b, EV_SPAWN_OK, 0);
    CHECK(b->svc.state == STATE_RUNNING);
}

/* What launchctl's stop, kickstart, enable and disable ask of the table. */
static void test_requests(void)
{
    static struct bench b;

    fake_platform_init(&b.f);
    log_init(&b.log, &b.f.p);

    /* kickstart -k: the start waits for the old process, but not for the throttle. */
    running_job(&b, false, false);
    CHECK((tell(&b, EV_STOP, 1000) & ACT_SIGTERM) != 0);
    CHECK(tell(&b, EV_START, 1000) == ACT_NONE);
    CHECK((tell(&b, EV_EXIT, 1500) & ACT_SPAWN) != 0);
    CHECK(b.svc.state == STATE_WAITING);
    (void)tell(&b, EV_SPAWN_OK, 1500);
    CHECK((tell(&b, EV_EXIT, 1600) & ACT_SPAWN) == 0);
    CHECK(b.svc.state == STATE_LOADED);

    /* The same when the setup of the old process fails meanwhile. */
    running_job(&b, false, false);
    (void)tell(&b, EV_STOP, 1000);
    (void)tell(&b, EV_START, 1000);
    CHECK((tell(&b, EV_SPAWN_FAIL, 1500) & ACT_SPAWN) != 0);

    /* The later of stop and start counts, and a disabled job does not start. */
    running_job(&b, false, false);
    (void)tell(&b, EV_STOP, 1000);
    (void)tell(&b, EV_START, 1000);
    (void)tell(&b, EV_STOP, 1100);
    CHECK((tell(&b, EV_EXIT, 1500) & ACT_SPAWN) == 0);
    CHECK(b.svc.state == STATE_LOADED);
    running_job(&b, false, false);
    (void)tell(&b, EV_STOP, 1000);
    (void)tell(&b, EV_START, 1000);
    (void)tell(&b, EV_JOB_DISABLE, 1100);
    CHECK((tell(&b, EV_EXIT, 1500) & ACT_SPAWN) == 0);
    CHECK(b.svc.state == STATE_DISABLED);

    /* A message that comes while the job ends starts it again under the throttle. */
    running_job(&b, false, false);
    (void)tell(&b, EV_STOP, 1000);
    (void)tell(&b, EV_MESSAGE, 1100);
    CHECK((tell(&b, EV_EXIT, 1500) & ACT_SPAWN) == 0);
    CHECK(b.svc.state == STATE_THROTTLED);
    CHECK_INT(service_next_deadline(&b.svc), 10000);

    /* stop does not end KeepAlive: the job comes back, under the throttle. */
    running_job(&b, true, false);
    (void)tell(&b, EV_STOP, 1000);
    (void)tell(&b, EV_EXIT, 1500);
    CHECK(b.svc.state == STATE_THROTTLED);
    CHECK_INT(service_next_deadline(&b.svc), 10000);
    (void)tell(&b, EV_STOP, 2000);
    CHECK(b.svc.state == STATE_THROTTLED);
    CHECK((tell(&b, EV_THROTTLE_EXPIRED, 10000) & ACT_SPAWN) != 0);

    /* A start by hand does not wait for the throttle. */
    running_job(&b, true, false);
    (void)tell(&b, EV_EXIT, 1500);
    CHECK(b.svc.state == STATE_THROTTLED);
    CHECK((tell(&b, EV_START, 1600) & ACT_SPAWN) != 0);

    /* Nothing comes back in a shutdown, whatever it asks for. */
    running_job(&b, true, false);
    CHECK((tell(&b, EV_SHUTDOWN, 1000) & ACT_SIGTERM) != 0);
    (void)tell(&b, EV_MESSAGE, 1100);
    (void)tell(&b, EV_START, 1100);
    CHECK((tell(&b, EV_EXIT, 20000) & ACT_SPAWN) == 0);
    CHECK(b.svc.state == STATE_LOADED);
    CHECK((tell(&b, EV_START, 30000) & ACT_SPAWN) == 0);
    CHECK((tell(&b, EV_MESSAGE, 30000) & ACT_SPAWN) == 0);
    CHECK(b.svc.state == STATE_LOADED);

    /* LaunchOnlyOnce holds for a job that was stopped too. */
    running_job(&b, false, true);
    (void)tell(&b, EV_STOP, 1000);
    (void)tell(&b, EV_START, 1000);
    CHECK((tell(&b, EV_EXIT, 1500) & ACT_SPAWN) == 0);
    CHECK((tell(&b, EV_START, 50000) & ACT_SPAWN) == 0);

    /* enable takes back a disable of a job that still runs, or still ends. */
    running_job(&b, true, false);
    (void)tell(&b, EV_JOB_DISABLE, 1000);
    CHECK(b.svc.state == STATE_RUNNING);
    (void)tell(&b, EV_JOB_ENABLE, 1100);
    (void)tell(&b, EV_EXIT, 20000);
    CHECK(b.svc.state == STATE_WAITING);
    running_job(&b, true, false);
    (void)tell(&b, EV_STOP, 1000);
    (void)tell(&b, EV_JOB_DISABLE, 1000);
    (void)tell(&b, EV_JOB_ENABLE, 1100);
    (void)tell(&b, EV_EXIT, 20000);
    CHECK(b.svc.state == STATE_WAITING);

    /* KeepAlive starts a job that is enabled, as it does one that is loaded. */
    running_job(&b, true, false);
    (void)tell(&b, EV_JOB_DISABLE, 1000);
    (void)tell(&b, EV_EXIT, 20000);
    CHECK(b.svc.state == STATE_DISABLED);
    CHECK((tell(&b, EV_JOB_ENABLE, 30000) & ACT_SPAWN) != 0);
    fake_platform_free(&b.f);
}

void run_state_tests(void)
{
    test_requests();
    test_matrix();
    test_lifecycle();
    test_stop_exit_remove();
    test_ignore_once();
    test_demand_rules();
    test_start_burst();
    test_refused();
    test_failure_pause();
    test_shortage();
}
