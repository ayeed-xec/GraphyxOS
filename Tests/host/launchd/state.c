/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#include "check.h"
#include "fake_platform.h"
#include "launchd.h"
#include "platform.h"

#include <string.h>

static void base_def(struct definition *def)
{
    memset(def, 0, sizeof(*def));
    strcpy(def->label, "com.example.state");
    def->throttle_ms = 10000;
    def->exit_timeout_ms = 20000;
    def->process_type = LD_PROC_STANDARD;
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
    switch (state) {
    case LD_STATE_RUNNING:
        svc->pid = 200;
        svc->pgid = 200;
        svc->runs = 1;
        svc->last_start_ms = now_ms > 20000 ? now_ms - 20000 : 0;
        svc->run_started_ms = now_ms > 20000 ? now_ms - 20000 : 0;
        break;
    case LD_STATE_EXITING:
        svc->pid = 200;
        svc->pgid = 200;
        svc->runs = 1;
        svc->stop_requested = true;
        svc->last_start_ms = now_ms > 20000 ? now_ms - 20000 : 0;
        svc->run_started_ms = now_ms > 20000 ? now_ms - 20000 : 0;
        svc->exit_deadline_ms = now_ms + 20000;
        break;
    case LD_STATE_THROTTLED:
        svc->last_start_ms = now_ms > 20000 ? now_ms - 20000 : 0;
        svc->throttle_deadline_ms = now_ms + 5000;
        break;
    case LD_STATE_DISABLED:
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
static const enum state expected[LD_EV_COUNT][8] = {
    [LD_EV_LOAD] =
        {
            LD_STATE_LOADED,
            LD_STATE_WAITING,
            LD_STATE_SPAWNING,
            LD_STATE_RUNNING,
            LD_STATE_EXITING,
            LD_STATE_THROTTLED,
            LD_STATE_DISABLED,
            LD_STATE_REMOVED,
        },
    [LD_EV_START] =
        {
            LD_STATE_WAITING,
            LD_STATE_WAITING,
            LD_STATE_WAITING,
            LD_STATE_RUNNING,
            LD_STATE_EXITING,
            LD_STATE_THROTTLED,
            LD_STATE_DISABLED,
            LD_STATE_REMOVED,
        },
    [LD_EV_SPAWN_OK] =
        {
            LD_STATE_LOADED,
            LD_STATE_RUNNING,
            LD_STATE_RUNNING,
            LD_STATE_RUNNING,
            LD_STATE_EXITING,
            LD_STATE_THROTTLED,
            LD_STATE_DISABLED,
            LD_STATE_REMOVED,
        },
    [LD_EV_SPAWN_FAIL] =
        {
            LD_STATE_LOADED,
            LD_STATE_LOADED,
            LD_STATE_LOADED,
            LD_STATE_LOADED,
            LD_STATE_LOADED,
            LD_STATE_THROTTLED,
            LD_STATE_DISABLED,
            LD_STATE_REMOVED,
        },
    [LD_EV_EXIT] =
        {
            LD_STATE_LOADED,
            LD_STATE_WAITING,
            LD_STATE_SPAWNING,
            LD_STATE_LOADED,
            LD_STATE_LOADED,
            LD_STATE_THROTTLED,
            LD_STATE_DISABLED,
            LD_STATE_REMOVED,
        },
    [LD_EV_STOP] =
        {
            LD_STATE_LOADED,
            LD_STATE_LOADED,
            LD_STATE_LOADED,
            LD_STATE_EXITING,
            LD_STATE_EXITING,
            LD_STATE_LOADED,
            LD_STATE_DISABLED,
            LD_STATE_REMOVED,
        },
    [LD_EV_SIGTERM_TIMEOUT] =
        {
            LD_STATE_LOADED,
            LD_STATE_WAITING,
            LD_STATE_SPAWNING,
            LD_STATE_RUNNING,
            LD_STATE_EXITING,
            LD_STATE_THROTTLED,
            LD_STATE_DISABLED,
            LD_STATE_REMOVED,
        },
    [LD_EV_THROTTLE_EXPIRED] =
        {
            LD_STATE_LOADED,
            LD_STATE_WAITING,
            LD_STATE_SPAWNING,
            LD_STATE_RUNNING,
            LD_STATE_EXITING,
            LD_STATE_LOADED,
            LD_STATE_DISABLED,
            LD_STATE_REMOVED,
        },
    [LD_EV_CHECK_IN] =
        {
            LD_STATE_LOADED,
            LD_STATE_WAITING,
            LD_STATE_SPAWNING,
            LD_STATE_RUNNING,
            LD_STATE_EXITING,
            LD_STATE_THROTTLED,
            LD_STATE_DISABLED,
            LD_STATE_REMOVED,
        },
    [LD_EV_MESSAGE] =
        {
            LD_STATE_WAITING,
            LD_STATE_WAITING,
            LD_STATE_SPAWNING,
            LD_STATE_RUNNING,
            LD_STATE_EXITING,
            LD_STATE_THROTTLED,
            LD_STATE_DISABLED,
            LD_STATE_REMOVED,
        },
    [LD_EV_SOCKET] =
        {
            LD_STATE_WAITING,
            LD_STATE_WAITING,
            LD_STATE_SPAWNING,
            LD_STATE_RUNNING,
            LD_STATE_EXITING,
            LD_STATE_THROTTLED,
            LD_STATE_DISABLED,
            LD_STATE_REMOVED,
        },
    [LD_EV_TIMER] =
        {
            LD_STATE_WAITING,
            LD_STATE_WAITING,
            LD_STATE_SPAWNING,
            LD_STATE_RUNNING,
            LD_STATE_EXITING,
            LD_STATE_THROTTLED,
            LD_STATE_DISABLED,
            LD_STATE_REMOVED,
        },
    [LD_EV_PATH] =
        {
            LD_STATE_WAITING,
            LD_STATE_WAITING,
            LD_STATE_SPAWNING,
            LD_STATE_RUNNING,
            LD_STATE_EXITING,
            LD_STATE_THROTTLED,
            LD_STATE_DISABLED,
            LD_STATE_REMOVED,
        },
    [LD_EV_KEEPALIVE] =
        {
            LD_STATE_LOADED,
            LD_STATE_LOADED,
            LD_STATE_SPAWNING,
            LD_STATE_RUNNING,
            LD_STATE_EXITING,
            LD_STATE_LOADED,
            LD_STATE_DISABLED,
            LD_STATE_REMOVED,
        },
    [LD_EV_ENABLE] =
        {
            LD_STATE_LOADED,
            LD_STATE_WAITING,
            LD_STATE_SPAWNING,
            LD_STATE_RUNNING,
            LD_STATE_EXITING,
            LD_STATE_THROTTLED,
            LD_STATE_LOADED,
            LD_STATE_REMOVED,
        },
    [LD_EV_DISABLE] =
        {
            LD_STATE_DISABLED,
            LD_STATE_DISABLED,
            LD_STATE_SPAWNING,
            LD_STATE_RUNNING,
            LD_STATE_EXITING,
            LD_STATE_DISABLED,
            LD_STATE_DISABLED,
            LD_STATE_REMOVED,
        },
    [LD_EV_REMOVE] =
        {
            LD_STATE_REMOVED,
            LD_STATE_REMOVED,
            LD_STATE_SPAWNING,
            LD_STATE_EXITING,
            LD_STATE_EXITING,
            LD_STATE_REMOVED,
            LD_STATE_REMOVED,
            LD_STATE_REMOVED,
        },
    [LD_EV_SHUTDOWN] =
        {
            LD_STATE_LOADED,
            LD_STATE_WAITING,
            LD_STATE_SPAWNING,
            LD_STATE_RUNNING,
            LD_STATE_EXITING,
            LD_STATE_THROTTLED,
            LD_STATE_DISABLED,
            LD_STATE_REMOVED,
        },
    [LD_EV_UNKNOWN] =
        {
            LD_STATE_LOADED,
            LD_STATE_WAITING,
            LD_STATE_SPAWNING,
            LD_STATE_RUNNING,
            LD_STATE_EXITING,
            LD_STATE_THROTTLED,
            LD_STATE_DISABLED,
            LD_STATE_REMOVED,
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
    for (event = 0; event < LD_EV_COUNT; event++) {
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
            arg.retry = false;
            if (event == LD_EV_EXIT && state == LD_STATE_EXITING) {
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
    setup_state(&svc, &def, LD_STATE_LOADED, 0);
    memset(&arg, 0, sizeof(arg));
    actions = service_event(&svc, LD_EV_START, &arg, &log);
    CHECK((actions & (LD_ACT_SPAWN | LD_ACT_CANCEL_TIMERS)) ==
          (LD_ACT_SPAWN | LD_ACT_CANCEL_TIMERS));
    CHECK(svc.state == LD_STATE_WAITING);
    arg.now_ms = 0;
    arg.pid = 500;
    svc.state = LD_STATE_SPAWNING;
    actions = service_event(&svc, LD_EV_SPAWN_OK, &arg, &log);
    CHECK((actions & LD_ACT_CANCEL_TIMERS) != 0);
    CHECK(svc.state == LD_STATE_RUNNING);
    CHECK_INT(svc.pid, 500);
    CHECK_INT(svc.pgid, 500);
    CHECK_INT(svc.runs, 1);
    CHECK_INT(svc.last_start_ms, 0);
    arg.now_ms = 3000;
    arg.status = 0;
    actions = service_event(&svc, LD_EV_EXIT, &arg, &log);
    CHECK((actions & LD_ACT_KILL_GROUP) != 0);
    CHECK_INT(svc.dead_pgid, 500);
    CHECK(svc.state == LD_STATE_LOADED);
    CHECK_INT(svc.pid, 0);
    CHECK_INT(svc.crashes, 0);

    /* Start pending while running: throttled at last_start + interval. */
    setup_state(&svc, &def, LD_STATE_LOADED, 0);
    memset(&arg, 0, sizeof(arg));
    (void)service_event(&svc, LD_EV_START, &arg, &log);
    arg.pid = 500;
    svc.state = LD_STATE_SPAWNING;
    (void)service_event(&svc, LD_EV_SPAWN_OK, &arg, &log);
    actions = service_event(&svc, LD_EV_START, &arg, &log);
    CHECK(actions == LD_ACT_NONE);
    CHECK(svc.pending_start);
    arg.now_ms = 3000;
    arg.status = 1;
    actions = service_event(&svc, LD_EV_EXIT, &arg, &log);
    CHECK((actions & LD_ACT_ARM_THROTTLE) != 0);
    CHECK((actions & LD_ACT_KILL_GROUP) != 0);
    CHECK(svc.state == LD_STATE_THROTTLED);
    CHECK_INT(svc.throttle_deadline_ms, 10000);
    CHECK_INT(svc.crashes, 1);
    CHECK_INT(service_next_deadline(&svc), 10000);
    arg.now_ms = 10000;
    actions = service_event(&svc, LD_EV_THROTTLE_EXPIRED, &arg, &log);
    CHECK((actions & LD_ACT_SPAWN) != 0);
    CHECK(svc.state == LD_STATE_WAITING);
    CHECK(!svc.pending_start);
    arg.pid = 501;
    svc.state = LD_STATE_SPAWNING;
    (void)service_event(&svc, LD_EV_SPAWN_OK, &arg, &log);
    CHECK_INT(svc.runs, 2);

    /* A run longer than ThrottleInterval restarts without throttling. */
    setup_state(&svc, &def, LD_STATE_RUNNING, 0);
    (void)service_event(&svc, LD_EV_START, &arg, &log);
    arg.now_ms = 90000;
    arg.status = 0;
    actions = service_event(&svc, LD_EV_EXIT, &arg, &log);
    CHECK((actions & LD_ACT_SPAWN) != 0);
    CHECK((actions & LD_ACT_ARM_THROTTLE) == 0);
    CHECK(svc.state == LD_STATE_WAITING);

    /* KeepAlive keeps restarting through the throttle. */
    base_def(&def);
    def.keep_alive = true;
    setup_state(&svc, &def, LD_STATE_RUNNING, 0);
    memset(&arg, 0, sizeof(arg));
    arg.now_ms = 3000;
    arg.status = 0;
    actions = service_event(&svc, LD_EV_EXIT, &arg, &log);
    CHECK((actions & LD_ACT_ARM_THROTTLE) != 0);
    CHECK(svc.state == LD_STATE_THROTTLED);
    arg.now_ms = 10000;
    actions = service_event(&svc, LD_EV_THROTTLE_EXPIRED, &arg, &log);
    CHECK((actions & LD_ACT_SPAWN) != 0);
    CHECK(svc.state == LD_STATE_WAITING);

    /* KEEPALIVE true skips the rest of a throttle. */
    setup_state(&svc, &def, LD_STATE_THROTTLED, 100000);
    memset(&arg, 0, sizeof(arg));
    arg.now_ms = 100000;
    arg.retry = true;
    actions = service_event(&svc, LD_EV_KEEPALIVE, &arg, &log);
    CHECK((actions & LD_ACT_SPAWN) != 0);
    CHECK(svc.state == LD_STATE_WAITING);

    /* Spawn fail: retried when wanted, otherwise back to loaded. */
    base_def(&def);
    setup_state(&svc, &def, LD_STATE_WAITING, 1000);
    memset(&arg, 0, sizeof(arg));
    arg.now_ms = 1000;
    arg.error = 12;
    actions = service_event(&svc, LD_EV_SPAWN_FAIL, &arg, &log);
    CHECK(actions == LD_ACT_CANCEL_TIMERS);
    CHECK(svc.state == LD_STATE_LOADED);
    CHECK_INT(svc.throttle_deadline_ms, 0);
    svc.pending_start = true;
    svc.state = LD_STATE_WAITING;
    actions = service_event(&svc, LD_EV_SPAWN_FAIL, &arg, &log);
    CHECK((actions & LD_ACT_ARM_THROTTLE) != 0);
    CHECK(svc.state == LD_STATE_THROTTLED);
    CHECK_INT(svc.throttle_deadline_ms, 11000);

    /* xpcproxy setup failure after spawn: the job never ran. */
    setup_state(&svc, &def, LD_STATE_RUNNING, 1000);
    memset(&arg, 0, sizeof(arg));
    arg.now_ms = 1000;
    arg.error = 13;
    arg.spawn_step = "root";
    {
        int exited_before = fake_log_count_with(&f, "exited with status");

        actions = service_event(&svc, LD_EV_SPAWN_FAIL, &arg, &log);
        CHECK_INT(fake_log_count_with(&f, "exited with status"), exited_before);
    }
    CHECK(actions == LD_ACT_CANCEL_TIMERS);
    CHECK(svc.state == LD_STATE_LOADED);
    CHECK_INT(svc.pid, 0);
    CHECK_INT(svc.pgid, 0);
    CHECK_INT(svc.runs, 0);
    CHECK_INT(fake_log_count_with(&f, "setup failed at root: 13"), 1);

    /* Setup failure while stopping by remove: the job is removed. */
    setup_state(&svc, &def, LD_STATE_EXITING, 1000);
    svc.remove_requested = true;
    actions = service_event(&svc, LD_EV_SPAWN_FAIL, &arg, &log);
    CHECK((actions & LD_ACT_FREE) != 0);
    CHECK(svc.state == LD_STATE_REMOVED);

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
    setup_state(&svc, &def, LD_STATE_RUNNING, 1000);
    memset(&arg, 0, sizeof(arg));
    arg.now_ms = 1000;
    actions = service_event(&svc, LD_EV_STOP, &arg, &log);
    CHECK((actions & LD_ACT_SIGTERM) != 0);
    CHECK((actions & LD_ACT_ARM_EXIT_TIMEOUT) != 0);
    CHECK(svc.state == LD_STATE_EXITING);
    CHECK(svc.stop_requested);
    CHECK_INT(svc.exit_deadline_ms, 21000);
    arg.now_ms = 21000;
    actions = service_event(&svc, LD_EV_SIGTERM_TIMEOUT, &arg, &log);
    CHECK((actions & LD_ACT_SIGKILL) != 0);
    CHECK(svc.killed_by_us);
    CHECK(svc.state == LD_STATE_EXITING);
    arg.signal = 9;
    arg.status = 0;
    actions = service_event(&svc, LD_EV_EXIT, &arg, &log);
    CHECK(svc.state == LD_STATE_LOADED);
    CHECK_INT(svc.crashes, 0);
    CHECK(!svc.killed_by_us);
    CHECK(!svc.stop_requested);
    CHECK((actions & LD_ACT_KILL_GROUP) != 0);

    /* ExitTimeOut 0: no deadline, no timer. */
    base_def(&def);
    def.exit_timeout_ms = 0;
    setup_state(&svc, &def, LD_STATE_RUNNING, 1000);
    actions = service_event(&svc, LD_EV_STOP, &arg, &log);
    CHECK((actions & LD_ACT_SIGTERM) != 0);
    CHECK((actions & LD_ACT_ARM_EXIT_TIMEOUT) == 0);
    CHECK((actions & LD_ACT_CANCEL_TIMERS) != 0);
    CHECK_INT(svc.exit_deadline_ms, 0);
    CHECK_INT(service_next_deadline(&svc), 0);

    /* Remove while running: stop, then free. */
    base_def(&def);
    setup_state(&svc, &def, LD_STATE_RUNNING, 1000);
    actions = service_event(&svc, LD_EV_REMOVE, &arg, &log);
    CHECK((actions & LD_ACT_SIGTERM) != 0);
    CHECK(svc.state == LD_STATE_EXITING);
    CHECK(svc.remove_requested && svc.stop_requested);
    arg.signal = 15;
    actions = service_event(&svc, LD_EV_EXIT, &arg, &log);
    CHECK((actions & LD_ACT_FREE) != 0);
    CHECK(svc.state == LD_STATE_REMOVED);

    /* Remove while loaded frees immediately. */
    setup_state(&svc, &def, LD_STATE_LOADED, 1000);
    actions = service_event(&svc, LD_EV_REMOVE, &arg, &log);
    CHECK((actions & LD_ACT_FREE) != 0);
    CHECK(svc.state == LD_STATE_REMOVED);

    /* Remove while spawning: kill the job once spawn_ok arrives. */
    setup_state(&svc, &def, LD_STATE_SPAWNING, 1000);
    actions = service_event(&svc, LD_EV_REMOVE, &arg, &log);
    CHECK(actions == LD_ACT_NONE);
    CHECK(svc.state == LD_STATE_SPAWNING);
    CHECK(svc.remove_requested);
    memset(&arg, 0, sizeof(arg));
    arg.now_ms = 1000;
    arg.pid = 600;
    actions = service_event(&svc, LD_EV_SPAWN_OK, &arg, &log);
    CHECK((actions & LD_ACT_SIGKILL) != 0);
    CHECK(svc.state == LD_STATE_EXITING);
    CHECK_INT(svc.pid, 600);
    arg.signal = 9;
    actions = service_event(&svc, LD_EV_EXIT, &arg, &log);
    CHECK((actions & LD_ACT_FREE) != 0);
    CHECK(svc.state == LD_STATE_REMOVED);

    /* STOP while waiting cancels the start. */
    setup_state(&svc, &def, LD_STATE_WAITING, 1000);
    actions = service_event(&svc, LD_EV_STOP, &arg, &log);
    CHECK(svc.state == LD_STATE_LOADED);
    CHECK(!svc.pending_start);
    CHECK((actions & LD_ACT_CANCEL_TIMERS) != 0);

    /* LaunchOnlyOnce runs once and then refuses starts. */
    base_def(&def);
    def.launch_only_once = true;
    setup_state(&svc, &def, LD_STATE_RUNNING, 0);
    memset(&arg, 0, sizeof(arg));
    arg.now_ms = 3000;
    arg.status = 0;
    actions = service_event(&svc, LD_EV_EXIT, &arg, &log);
    CHECK((actions & LD_ACT_SPAWN) == 0);
    CHECK(svc.state == LD_STATE_LOADED);
    CHECK(svc.spent);
    actions = service_event(&svc, LD_EV_START, &arg, &log);
    CHECK(actions == LD_ACT_NONE);
    CHECK(svc.state == LD_STATE_LOADED);

    /* AbandonProcessGroup leaves the group alone on exit. */
    base_def(&def);
    def.abandon_process_group = true;
    setup_state(&svc, &def, LD_STATE_RUNNING, 0);
    memset(&arg, 0, sizeof(arg));
    arg.now_ms = 3000;
    arg.status = 0;
    actions = service_event(&svc, LD_EV_EXIT, &arg, &log);
    CHECK((actions & LD_ACT_KILL_GROUP) == 0);
    CHECK_INT(svc.dead_pgid, 0);

    /* Disable while running: stays running, disabled after exit. */
    base_def(&def);
    setup_state(&svc, &def, LD_STATE_RUNNING, 0);
    memset(&arg, 0, sizeof(arg));
    arg.now_ms = 1000;
    actions = service_event(&svc, LD_EV_DISABLE, &arg, &log);
    CHECK(actions == LD_ACT_NONE);
    CHECK(svc.state == LD_STATE_RUNNING);
    CHECK(svc.disabled_flag);
    arg.now_ms = 3000;
    arg.status = 0;
    (void)service_event(&svc, LD_EV_EXIT, &arg, &log);
    CHECK(svc.state == LD_STATE_DISABLED);
    actions = service_event(&svc, LD_EV_ENABLE, &arg, &log);
    CHECK(svc.state == LD_STATE_LOADED);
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
    setup_state(&svc, &def, LD_STATE_LOADED, 1000);
    memset(&arg, 0, sizeof(arg));
    arg.now_ms = 1000;
    for (i = 0; i < 5; i++) {
        uint32_t actions = service_event(&svc, LD_EV_LOAD, &arg, &log);

        CHECK(actions == LD_ACT_NONE);
        CHECK(svc.state == LD_STATE_LOADED);
    }
    CHECK_INT(fake_log_count_with(&f, "load ignored in state loaded"), 1);
    fake_platform_free(&f);
}

void run_state_tests(void)
{
    test_matrix();
    test_lifecycle();
    test_stop_exit_remove();
    test_ignore_once();
}
