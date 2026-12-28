/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * The one serial event loop. It turns platform wakes (signals, children,
 * timers, sockets, messages), timer deadlines and control requests into
 * service events, carries out the actions the state machine returns, and
 * nothing else. There are no locks and no blocking wait calls on the loop.
 */

#include "launchd.h"
#include "platform.h"

#include <errno.h>
#include <signal.h>
#include <string.h>
#include <sys/wait.h>

static struct ld_timer *timer_for(struct ld_runtime *rt,
    struct ld_service *svc, bool create)
{
    struct ld_timer *t;

    for (t = rt->timers; t != NULL; t = t->next) {
        if (t->service == svc) {
            return t;
        }
    }
    if (!create) {
        return NULL;
    }
    t = rt->mem.alloc(rt->mem.ctx, sizeof(*t));
    if (t == NULL) {
        ld_logf(&rt->log, LD_LOG_ERROR, "%s: out of memory for timer",
            svc->def.label);
        return NULL;
    }
    memset(t, 0, sizeof(*t));
    t->service = svc;
    t->next = rt->timers;
    rt->timers = t;
    return t;
}

static void free_service_timers(struct ld_runtime *rt, struct ld_service *svc)
{
    struct ld_timer **link = &rt->timers;

    while (*link != NULL) {
        struct ld_timer *t = *link;

        if (t->service == svc) {
            *link = t->next;
            rt->mem.free(rt->mem.ctx, t);
        }
        else {
            link = &t->next;
        }
    }
}

void ld_runtime_sync_timers(struct ld_runtime *rt, struct ld_service *svc)
{
    struct ld_timer *t = timer_for(rt, svc, false);
    uint64_t deadline = ld_service_next_deadline(svc);

    if (deadline == 0) {
        if (t != NULL) {
            t->armed = false;
        }
        return;
    }
    if (t == NULL) {
        t = timer_for(rt, svc, true);
    }
    if (t == NULL) {
        return;
    }
    t->event = svc->state == LD_STATE_THROTTLED ? LD_EV_THROTTLE_EXPIRED
        : LD_EV_SIGTERM_TIMEOUT;
    t->deadline_ms = deadline;
    t->armed = true;
}

static struct ld_service *find_pid(struct ld_runtime *rt, pid_t pid)
{
    struct ld_service *s;

    for (s = rt->system.services; s != NULL; s = s->next) {
        if (s->pid == pid && pid > 0) {
            return s;
        }
    }
    return NULL;
}

static void signal_job(struct ld_runtime *rt, struct ld_service *svc, int sig)
{
    const struct ld_platform *p = rt->platform;

    if (svc->pid > 0 && p->kill_pid != NULL) {
        (void)p->kill_pid(p->ctx, svc->pid, sig);
    }
    if (svc->pgid > 0 && !svc->def.abandon_process_group
        && p->kill_group != NULL) {
        (void)p->kill_group(p->ctx, svc->pgid, sig);
    }
}

static uint32_t runtime_apply(struct ld_runtime *rt, struct ld_service *svc,
    enum ld_event event, const struct ld_event_arg *arg);

static void do_spawn(struct ld_runtime *rt, struct ld_service *svc,
    uint64_t now_ms)
{
    struct ld_spawn_request req;
    struct ld_event_arg a;
    pid_t pid = 0;
    int error;

    memset(&a, 0, sizeof(a));
    a.now_ms = now_ms;
    error = ld_spawn_request_build(rt->platform, &svc->def, &req);
    if (error != 0) {
        a.error = error;
        (void)runtime_apply(rt, svc, LD_EV_SPAWN_FAIL, &a);
        return;
    }
    error = rt->platform->spawn_job(rt->platform->ctx, &req, &pid);
    ld_spawn_request_free(&rt->mem, &req);
    if (error == 0 && pid <= 0) {
        error = EINVAL;
    }
    if (error != 0) {
        a.error = error;
        (void)runtime_apply(rt, svc, LD_EV_SPAWN_FAIL, &a);
        return;
    }
    if (svc->state == LD_STATE_WAITING) {
        svc->state = LD_STATE_SPAWNING;
    }
    a.pid = pid;
    (void)runtime_apply(rt, svc, LD_EV_SPAWN_OK, &a);
    if (svc->state != LD_STATE_RUNNING && svc->state != LD_STATE_EXITING) {
        /* Stopped or removed while spawning: do not leak the new process. */
        (void)rt->platform->kill_pid(rt->platform->ctx, pid, SIGKILL);
        (void)rt->platform->kill_group(rt->platform->ctx, pid, SIGKILL);
    }
}

static uint32_t runtime_apply(struct ld_runtime *rt, struct ld_service *svc,
    enum ld_event event, const struct ld_event_arg *arg)
{
    uint32_t actions = ld_service_event(svc, event, arg, &rt->log);

    if ((actions & LD_ACT_KILL_GROUP) != 0) {
        if (svc->dead_pgid > 0 && rt->platform->kill_group != NULL) {
            (void)rt->platform->kill_group(rt->platform->ctx, svc->dead_pgid,
                SIGKILL);
        }
        svc->dead_pgid = 0;
    }
    if ((actions & LD_ACT_SIGTERM) != 0) {
        signal_job(rt, svc, SIGTERM);
    }
    if ((actions & LD_ACT_SIGKILL) != 0) {
        signal_job(rt, svc, SIGKILL);
    }
    if ((actions & LD_ACT_SPAWN) != 0) {
        do_spawn(rt, svc, arg->now_ms);
    }
    if ((actions & LD_ACT_FREE) != 0) {
        free_service_timers(rt, svc);
        ld_domain_remove(&rt->system, &rt->mem, svc);
        return actions;
    }
    ld_runtime_sync_timers(rt, svc);
    return actions;
}

static void process_timers(struct ld_runtime *rt, uint64_t now_ms)
{
    unsigned guard;

    for (guard = 0; guard < LD_MAX_PLIST_FILES * 2; guard++) {
        struct ld_timer *t;
        struct ld_service *svc;
        enum ld_event event;
        struct ld_event_arg a;

        for (t = rt->timers; t != NULL; t = t->next) {
            if (t->armed && t->deadline_ms <= now_ms) {
                break;
            }
        }
        if (t == NULL) {
            return;
        }
        t->armed = false;
        svc = t->service;
        event = t->event;
        memset(&a, 0, sizeof(a));
        a.now_ms = now_ms;
        (void)runtime_apply(rt, svc, event, &a);
    }
}

static void reap_children(struct ld_runtime *rt, uint64_t now_ms)
{
    unsigned guard;

    for (guard = 0; guard < 4096; guard++) {
        pid_t pid = 0;
        int status = 0;
        int r = rt->platform->reap(rt->platform->ctx, &pid, &status);
        struct ld_service *svc;
        struct ld_event_arg a;

        if (r == 0) {
            return;
        }
        if (r < 0) {
            ld_logf(&rt->log, LD_LOG_NOTE, "reap failed");
            return;
        }
        svc = find_pid(rt, pid);
        if (svc == NULL) {
            ld_logf(&rt->log, LD_LOG_NOTE, "reaped pid %d (no job)", (int)pid);
            continue;
        }
        memset(&a, 0, sizeof(a));
        a.now_ms = now_ms;
        if (WIFEXITED(status)) {
            a.status = WEXITSTATUS(status);
        }
        else if (WIFSIGNALED(status)) {
            a.signal = WTERMSIG(status);
        }
        (void)runtime_apply(rt, svc, LD_EV_EXIT, &a);
    }
}

static void stop_all(struct ld_runtime *rt, uint64_t now_ms)
{
    struct ld_service *s = rt->system.services;

    while (s != NULL) {
        struct ld_service *next = s->next;

        if (s->state == LD_STATE_RUNNING || s->state == LD_STATE_WAITING
            || s->state == LD_STATE_SPAWNING || s->state == LD_STATE_THROTTLED) {
            struct ld_event_arg a;

            memset(&a, 0, sizeof(a));
            a.now_ms = now_ms;
            (void)runtime_apply(rt, s, LD_EV_STOP, &a);
        }
        s = next;
    }
}

static void handle_signals(struct ld_runtime *rt, uint64_t now_ms)
{
    unsigned guard;

    for (guard = 0; guard < 1024; guard++) {
        int sig = rt->platform->next_signal(rt->platform->ctx);

        if (sig == 0) {
            return;
        }
        if (sig == SIGTERM || sig == SIGINT) {
            if (!rt->shutting_down) {
                rt->shutting_down = true;
                ld_logf(&rt->log, LD_LOG_NOTE, "signal %d: stopping jobs", sig);
                stop_all(rt, now_ms);
            }
        }
        else if (sig == SIGCHLD) {
            /* Reaped by reap_children. */
        }
        else if (sig == SIGHUP) {
            ld_logf(&rt->log, LD_LOG_NOTE, "SIGHUP ignored");
        }
        else {
            ld_logf(&rt->log, LD_LOG_NOTE, "signal %d ignored", sig);
        }
    }
}

static bool any_active(const struct ld_runtime *rt)
{
    const struct ld_service *s;

    for (s = rt->system.services; s != NULL; s = s->next) {
        if (s->state == LD_STATE_WAITING || s->state == LD_STATE_SPAWNING
            || s->state == LD_STATE_RUNNING || s->state == LD_STATE_EXITING) {
            return true;
        }
    }
    return false;
}

static uint64_t next_deadline(const struct ld_runtime *rt)
{
    const struct ld_timer *t;
    uint64_t best = 0;

    for (t = rt->timers; t != NULL; t = t->next) {
        if (t->armed && (best == 0 || t->deadline_ms < best)) {
            best = t->deadline_ms;
        }
    }
    return best;
}

int ld_runtime_init(struct ld_runtime *rt, const struct ld_platform *platform,
    const char *const *load_paths, size_t nload_paths)
{
    memset(rt, 0, sizeof(*rt));
    rt->platform = platform;
    rt->mem = ld_platform_alloc(platform);
    ld_log_init(&rt->log, platform);
    ld_domain_init_system(&rt->system);
    rt->load_paths = load_paths;
    rt->nload_paths = nload_paths;
    return 0;
}

void ld_runtime_free(struct ld_runtime *rt)
{
    while (rt->timers != NULL) {
        struct ld_timer *t = rt->timers;

        rt->timers = t->next;
        rt->mem.free(rt->mem.ctx, t);
    }
    ld_domain_free(&rt->mem, &rt->system);
}

int ld_runtime_load(struct ld_runtime *rt)
{
    size_t i;
    int total = 0;
    uint64_t now_ms = rt->platform->clock_monotonic_ms(rt->platform->ctx);

    for (i = 0; i < rt->nload_paths; i++) {
        total += ld_domain_load_dir(rt->platform, &rt->log, &rt->system,
            rt->load_paths[i], now_ms);
    }
    {
        struct ld_service *s = rt->system.services;

        while (s != NULL) {
            struct ld_service *next = s->next;

            if (s->state == LD_STATE_LOADED && s->def.run_at_load
                && s->runs == 0 && !s->spent) {
                struct ld_event_arg a;

                memset(&a, 0, sizeof(a));
                a.now_ms = now_ms;
                (void)runtime_apply(rt, s, LD_EV_START, &a);
            }
            s = next;
        }
    }
    return total;
}

uint32_t ld_runtime_event(struct ld_runtime *rt, struct ld_service *svc,
    enum ld_event event, const struct ld_event_arg *arg)
{
    struct ld_event_arg a;

    if (arg != NULL) {
        a = *arg;
    }
    else {
        memset(&a, 0, sizeof(a));
    }
    if (a.now_ms == 0) {
        a.now_ms = rt->platform->clock_monotonic_ms(rt->platform->ctx);
    }
    return runtime_apply(rt, svc, event, &a);
}

void ld_runtime_turn(struct ld_runtime *rt, int timeout_ms)
{
    const struct ld_platform *p = rt->platform;
    uint64_t now_ms = p->clock_monotonic_ms(p->ctx);
    uint64_t deadline;
    uint32_t woken = 0;
    int wait_ms = timeout_ms < 0 ? 0 : timeout_ms;

    handle_signals(rt, now_ms);
    reap_children(rt, now_ms);
    process_timers(rt, now_ms);

    deadline = next_deadline(rt);
    if (rt->shutting_down && !any_active(rt)) {
        rt->loop_turns++;
        return;
    }
    if (deadline != 0) {
        if (deadline <= now_ms) {
            wait_ms = 0;
        }
        else if ((uint64_t)wait_ms > deadline - now_ms) {
            wait_ms = (int)(deadline - now_ms);
        }
    }
    p->wait_events(p->ctx,
        LD_WAKE_SIGNAL | LD_WAKE_CHILD | LD_WAKE_TIMER | LD_WAKE_SOCKET
            | LD_WAKE_MESSAGE,
        wait_ms, &woken);
    now_ms = p->clock_monotonic_ms(p->ctx);
    if ((woken & LD_WAKE_SIGNAL) != 0) {
        handle_signals(rt, now_ms);
    }
    if ((woken & LD_WAKE_CHILD) != 0) {
        reap_children(rt, now_ms);
    }
    process_timers(rt, now_ms);
    rt->loop_turns++;
}

void ld_runtime_run(struct ld_runtime *rt, unsigned long max_turns)
{
    while (max_turns == 0 || rt->loop_turns < max_turns) {
        if (rt->shutting_down && !any_active(rt)) {
            break;
        }
        ld_runtime_turn(rt, 1000);
    }
}
