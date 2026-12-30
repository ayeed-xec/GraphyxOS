/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * The one serial event loop. It turns platform wakes (signals, children,
 * timers, sockets, messages), timer deadlines and control requests into
 * service events, carries out the actions the state machine returns, and
 * nothing else. There are no locks and no blocking wait calls on the loop.
 */

#include "endpoint.h"
#include "launchd.h"
#include "platform.h"

#include <errno.h>
#include <limits.h>
#include <signal.h>
#include <string.h>
#include <sys/wait.h>

static struct timer *timer_for(struct runtime *rt, struct service *svc, bool create)
{
    struct timer *t;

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
        log_message(&rt->log, LOG_ERROR, "%s: out of memory for timer", svc->def.label);
        return NULL;
    }
    memset(t, 0, sizeof(*t));
    t->service = svc;
    t->next = rt->timers;
    rt->timers = t;
    return t;
}

static void free_service_timers(struct runtime *rt, struct service *svc)
{
    struct timer **link = &rt->timers;

    while (*link != NULL) {
        struct timer *t = *link;

        if (t->service == svc) {
            *link = t->next;
            rt->mem.free(rt->mem.ctx, t);
        }
        else {
            link = &t->next;
        }
    }
}

void runtime_sync_timers(struct runtime *rt, struct service *svc)
{
    struct timer *t = timer_for(rt, svc, false);
    uint64_t deadline = service_next_deadline(svc);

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
    t->event = svc->state == STATE_THROTTLED ? EV_THROTTLE_EXPIRED : EV_SIGTERM_TIMEOUT;
    t->deadline_ms = deadline;
    t->armed = true;
}

static struct service *find_pid(struct runtime *rt, pid_t pid)
{
    struct service *s;

    for (s = rt->system.services; s != NULL; s = s->next) {
        if (s->pid == pid && pid > 0) {
            return s;
        }
    }
    return NULL;
}

static void signal_job(struct runtime *rt, struct service *svc, int sig)
{
    const struct platform *p = rt->platform;

    if (svc->pid > 0 && p->kill_pid != NULL) {
        (void)p->kill_pid(p->ctx, svc->pid, sig);
    }
    if (svc->pgid > 0 && !svc->def.abandon_process_group && p->kill_group != NULL) {
        (void)p->kill_group(p->ctx, svc->pgid, sig);
    }
}

static uint32_t runtime_apply(struct runtime *rt, struct service *svc, enum event event,
                              const struct event_arg *arg);

static bool service_privileged(const struct service *svc)
{
    return !svc->def.user_set || svc->def.uid == 0;
}

static void do_spawn(struct runtime *rt, struct service *svc, uint64_t now_ms)
{
    struct spawn_request req;
    struct event_arg a;
    pid_t pid = 0;
    int error;

    memset(&a, 0, sizeof(a));
    a.now_ms = now_ms;
    error = spawn_request_build(rt->platform, &svc->def, &req);
    if (error != 0) {
        a.error = error;
        (void)runtime_apply(rt, svc, EV_SPAWN_FAIL, &a);
        return;
    }
    error = rt->platform->spawn_job(rt->platform->ctx, &req, &pid);
    spawn_request_free(&rt->mem, &req);
    if (error == 0 && pid <= 0) {
        error = EINVAL;
    }
    if ((error == EMFILE || error == ENFILE || error == EAGAIN) && svc->state == STATE_WAITING) {
        svc->spawn_deferred = true;
        return;
    }
    if (error != 0) {
        a.error = error;
        (void)runtime_apply(rt, svc, EV_SPAWN_FAIL, &a);
        return;
    }
    if (svc->state == STATE_WAITING) {
        svc->state = STATE_SPAWNING;
    }
    a.pid = pid;
    (void)runtime_apply(rt, svc, EV_SPAWN_OK, &a);
    if (svc->id != 0 && rt->endpoints != NULL && svc->pid == pid &&
        (svc->state == STATE_RUNNING || svc->state == STATE_EXITING)) {
        int r = endpoint_add_child(rt->endpoints, svc->id, pid, service_privileged(svc));

        if (r != 0) {
            log_message(&rt->log, LOG_ERROR, "%s: cannot track pid %d: %d", svc->def.label,
                        (int)pid, r);
        }
    }
    if (svc->state != STATE_RUNNING && svc->state != STATE_EXITING) {
        /* Stopped or removed while spawning: do not leak the new process. */
        (void)rt->platform->kill_pid(rt->platform->ctx, pid, SIGKILL);
        (void)rt->platform->kill_group(rt->platform->ctx, pid, SIGKILL);
    }
}

static uint32_t runtime_apply(struct runtime *rt, struct service *svc, enum event event,
                              const struct event_arg *arg)
{
    uint32_t actions = service_event(svc, event, arg, &rt->log);

    if ((actions & ACT_KILL_GROUP) != 0) {
        if (svc->dead_pgid > 0 && rt->platform->kill_group != NULL) {
            (void)rt->platform->kill_group(rt->platform->ctx, svc->dead_pgid, SIGKILL);
        }
        svc->dead_pgid = 0;
    }
    if ((actions & ACT_SIGTERM) != 0) {
        signal_job(rt, svc, SIGTERM);
    }
    if ((actions & ACT_SIGKILL) != 0) {
        signal_job(rt, svc, SIGKILL);
    }
    if ((actions & ACT_SPAWN) != 0) {
        do_spawn(rt, svc, arg->now_ms);
    }
    if ((actions & ACT_FREE) != 0) {
        free_service_timers(rt, svc);
        if (svc->id != 0 && rt->endpoints != NULL) {
            endpoint_remove_owner(rt->endpoints, svc->id);
        }
        domain_remove(&rt->system, &rt->mem, svc);
        return actions;
    }
    runtime_sync_timers(rt, svc);
    return actions;
}

static void process_timers(struct runtime *rt, uint64_t now_ms)
{
    unsigned guard;

    for (guard = 0; guard < MAX_PLIST_FILES * 2; guard++) {
        struct timer *t;
        struct service *svc;
        enum event event;
        struct event_arg a;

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

static void reap_children(struct runtime *rt, uint64_t now_ms)
{
    unsigned guard;

    for (guard = 0; guard < 4096; guard++) {
        pid_t pid = 0;
        int status = 0;
        int r = rt->platform->reap(rt->platform->ctx, &pid, &status);
        struct service *svc;
        struct event_arg a;

        if (r == 0) {
            return;
        }
        if (r < 0) {
            log_message(&rt->log, LOG_NOTE, "reap failed");
            return;
        }
        if (rt->endpoints != NULL) {
            endpoint_drop_child(rt->endpoints, pid);
        }
        memset(&a, 0, sizeof(a));
        a.now_ms = now_ms;
        if (rt->platform->spawn_failure != NULL) {
            const char *step = NULL;
            int setup_error = 0;

            if (rt->platform->spawn_failure(rt->platform->ctx, pid, &step, &setup_error) > 0) {
                svc = find_pid(rt, pid);
                if (svc == NULL) {
                    log_message(&rt->log, LOG_NOTE, "setup failed for pid %d (no job) at %s: %d",
                                (int)pid, step != NULL ? step : "unknown", setup_error);
                    continue;
                }
                a.error = setup_error;
                a.spawn_step = step;
                (void)runtime_apply(rt, svc, EV_SPAWN_FAIL, &a);
                continue;
            }
        }
        svc = find_pid(rt, pid);
        if (svc == NULL) {
            log_message(&rt->log, LOG_NOTE, "reaped pid %d (no job)", (int)pid);
            continue;
        }
        if (WIFEXITED(status)) {
            a.status = WEXITSTATUS(status);
        }
        else if (WIFSIGNALED(status)) {
            a.signal = WTERMSIG(status);
        }
        (void)runtime_apply(rt, svc, EV_EXIT, &a);
    }
}

static void stop_all(struct runtime *rt, uint64_t now_ms)
{
    struct service *s = rt->system.services;

    while (s != NULL) {
        struct service *next = s->next;

        if (s->state == STATE_RUNNING || s->state == STATE_WAITING || s->state == STATE_SPAWNING ||
            s->state == STATE_THROTTLED) {
            struct event_arg a;

            memset(&a, 0, sizeof(a));
            a.now_ms = now_ms;
            (void)runtime_apply(rt, s, EV_STOP, &a);
        }
        s = next;
    }
}

static void handle_signals(struct runtime *rt, uint64_t now_ms)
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
                log_message(&rt->log, LOG_NOTE, "signal %d: stopping jobs", sig);
                stop_all(rt, now_ms);
            }
        }
        else if (sig == SIGCHLD) {
            /* Reaped by reap_children. */
        }
        else if (sig == SIGHUP) {
            log_message(&rt->log, LOG_NOTE, "SIGHUP ignored");
        }
        else {
            log_message(&rt->log, LOG_NOTE, "signal %d ignored", sig);
        }
    }
}

static bool any_active(const struct runtime *rt)
{
    const struct service *s;

    for (s = rt->system.services; s != NULL; s = s->next) {
        if (s->state == STATE_WAITING || s->state == STATE_SPAWNING || s->state == STATE_RUNNING ||
            s->state == STATE_EXITING) {
            return true;
        }
    }
    return false;
}

static uint64_t next_deadline(const struct runtime *rt)
{
    const struct timer *t;
    uint64_t best = 0;

    for (t = rt->timers; t != NULL; t = t->next) {
        if (t->armed && (best == 0 || t->deadline_ms < best)) {
            best = t->deadline_ms;
        }
    }
    return best;
}

int runtime_init(struct runtime *rt, const struct platform *platform, const char *const *load_paths,
                 size_t nload_paths)
{
    static const int ignored[] = {SIGHUP, SIGINT, SIGTERM};
    size_t i;

    memset(rt, 0, sizeof(*rt));
    rt->platform = platform;
    rt->mem = platform_alloc(platform);
    log_init(&rt->log, platform);
    if (platform->bootstrap_set_log != NULL) {
        platform->bootstrap_set_log(platform->ctx, &rt->log);
    }
    domain_init_system(&rt->system);
    rt->load_paths = load_paths;
    rt->nload_paths = nload_paths;
    if (platform->ignore_signal != NULL) {
        for (i = 0; i < sizeof(ignored) / sizeof(ignored[0]); i++) {
            int error = platform->ignore_signal(platform->ctx, ignored[i]);

            if (error != 0) {
                return error;
            }
        }
    }
    rt->endpoints = endpoint_domain_create(platform);
    if (rt->endpoints == NULL) {
        return ENOMEM;
    }
    if (platform->bootstrap_attach != NULL) {
        platform->bootstrap_attach(platform->ctx, rt->endpoints);
    }
    {
        int r = endpoint_add_service(rt->endpoints, 0, "launchd", true,
                                     "com.apple.xpc.launchd.domain.system", false, false);

        if (r != 0) {
            int error = r == BOOTSTRAP_NO_MEMORY ? ENOMEM : r;

            log_message(&rt->log, LOG_ERROR,
                        "cannot create bootstrap port com.apple.xpc.launchd.domain.system: %d",
                        error);
            return error;
        }
    }
    return 0;
}

void runtime_free(struct runtime *rt)
{
    while (rt->timers != NULL) {
        struct timer *t = rt->timers;

        rt->timers = t->next;
        rt->mem.free(rt->mem.ctx, t);
    }
    domain_free(&rt->mem, &rt->system);
    if (rt->platform->bootstrap_attach != NULL) {
        rt->platform->bootstrap_attach(rt->platform->ctx, NULL);
    }
    endpoint_domain_destroy(rt->endpoints);
    rt->endpoints = NULL;
}

static void load_endpoints(struct runtime *rt)
{
    struct service *s;

    for (s = rt->system.services; s != NULL; s = s->next) {
        const struct definition *def = &s->def;
        bool privileged = service_privileged(s);

        if (s->id != 0) {
            continue;
        }
        s->id = ++rt->next_service_id;
        for (size_t k = 0; k < def->nmach_services; k++) {
            const struct mach_service_def *ms = &def->mach_services[k];
            int r = endpoint_add_service(rt->endpoints, s->id, def->label, privileged, ms->name,
                                         ms->hide_until_check_in, ms->reset_at_close);

            if (r == BOOTSTRAP_SERVICE_ACTIVE) {
                struct endpoint *existing = endpoint_find(rt->endpoints, ms->name);

                log_message(&rt->log, LOG_ERROR, "%s: service %s already registered by %s",
                            def->label, ms->name,
                            existing != NULL ? existing->owner_label : "another job");
            }
            else if (r != 0) {
                log_message(&rt->log, LOG_ERROR, "%s: MachServices %s: cannot register (%d)",
                            def->label, ms->name, r);
            }
        }
    }
}

int runtime_load(struct runtime *rt)
{
    size_t i;
    int total = 0;
    uint64_t now_ms = rt->platform->clock_monotonic_ms(rt->platform->ctx);

    for (i = 0; i < rt->nload_paths; i++) {
        total += domain_load_dir(rt->platform, &rt->log, &rt->system, rt->load_paths[i]);
    }
    load_endpoints(rt);
    {
        struct service *s = rt->system.services;

        while (s != NULL) {
            struct service *next = s->next;

            if (s->state == STATE_LOADED && s->def.run_at_load && s->runs == 0 && !s->spent) {
                struct event_arg a;

                memset(&a, 0, sizeof(a));
                a.now_ms = now_ms;
                (void)runtime_apply(rt, s, EV_START, &a);
            }
            s = next;
        }
    }
    return total;
}

uint32_t runtime_event(struct runtime *rt, struct service *svc, enum event event,
                       const struct event_arg *arg)
{
    struct event_arg a;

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

/* What a deferred start waits for, a free descriptor or process, may be given back by a
 * process that is no child of launchd, which wakes nothing here. */
#define DEFERRED_RETRY_MS 1000

static bool any_deferred(const struct runtime *rt)
{
    const struct service *svc;

    for (svc = rt->system.services; svc != NULL; svc = svc->next) {
        if (svc->state == STATE_WAITING && svc->spawn_deferred) {
            return true;
        }
    }
    return false;
}

static void retry_deferred(struct runtime *rt, uint64_t now_ms)
{
    struct service *svc = rt->system.services;

    while (svc != NULL) {
        struct service *next = svc->next;

        if (svc->state == STATE_WAITING && svc->spawn_deferred) {
            svc->spawn_deferred = false;
            do_spawn(rt, svc, now_ms);
        }
        svc = next;
    }
}

#define BOOTSTRAP_TURN_BUDGET 64

static struct service *find_service_by_id(struct runtime *rt, uint64_t id)
{
    for (struct service *s = rt->system.services; s != NULL; s = s->next) {
        if (s->id == id) {
            return s;
        }
    }
    return NULL;
}

static bool drain_endpoint_actions(struct runtime *rt, uint64_t now_ms)
{
    struct endpoint_action act;

    for (unsigned n = 0; n < BOOTSTRAP_TURN_BUDGET; n++) {
        struct service *svc;
        struct event_arg a;

        if (!endpoint_next_action(rt->endpoints, &act)) {
            return false;
        }
        svc = find_service_by_id(rt, act.owner_id);
        if (svc == NULL) {
            continue;
        }
        memset(&a, 0, sizeof(a));
        a.now_ms = now_ms;
        (void)runtime_apply(rt, svc, act.kind == ENDPOINT_ACTION_STOP ? EV_STOP : EV_MESSAGE, &a);
    }
    return true;
}

static bool process_bootstrap_events(struct runtime *rt, uint64_t now_ms)
{
    const struct platform *p = rt->platform;

    if (p->next_bootstrap_event == NULL) {
        return false;
    }
    for (unsigned n = 0; n < BOOTSTRAP_TURN_BUDGET; n++) {
        struct bootstrap_event ev;
        int r = p->next_bootstrap_event(p->ctx, &ev);

        if (r <= 0) {
            return drain_endpoint_actions(rt, now_ms);
        }
        if (ev.kind == BOOTSTRAP_EVENT_MESSAGE) {
            endpoint_message_event(rt->endpoints, ev.port);
        }
        else {
            int nr = endpoint_notification(rt->endpoints, ev.port, ev.kind, ev.kernel);

            if (!ev.kernel) {
                log_message(&rt->log, LOG_NOTE, "bootstrap: notification not from the kernel");
            }
            else if (nr == BOOTSTRAP_UNKNOWN_SERVICE) {
                log_message(&rt->log, LOG_NOTE, "bootstrap: notification on an unknown port");
            }
            else if (nr != 0) {
                log_message(&rt->log, LOG_ERROR, "bootstrap: cannot renew a service port: %d", nr);
            }
        }
    }
    (void)drain_endpoint_actions(rt, now_ms);
    return true;
}

void runtime_turn(struct runtime *rt, int timeout_ms)
{
    const struct platform *p = rt->platform;
    uint64_t now_ms = p->clock_monotonic_ms(p->ctx);
    uint64_t deadline;
    uint32_t woken = 0;
    int wait_ms = timeout_ms;
    bool more;

    handle_signals(rt, now_ms);
    reap_children(rt, now_ms);
    process_timers(rt, now_ms);
    retry_deferred(rt, now_ms);
    more = process_bootstrap_events(rt, now_ms);

    deadline = next_deadline(rt);
    if (rt->shutting_down && !any_active(rt)) {
        rt->loop_turns++;
        return;
    }
    if (deadline != 0) {
        uint64_t delta = deadline > now_ms ? deadline - now_ms : 0;

        if (delta == 0) {
            wait_ms = 0;
        }
        else {
            int until_deadline = delta > (uint64_t)INT_MAX ? INT_MAX : (int)delta;

            if (wait_ms < 0 || until_deadline < wait_ms) {
                wait_ms = until_deadline;
            }
        }
    }
    if ((wait_ms < 0 || wait_ms > DEFERRED_RETRY_MS) && any_deferred(rt)) {
        wait_ms = DEFERRED_RETRY_MS;
    }
    if (more) {
        wait_ms = 0;
    }
    p->wait_events(p->ctx, WAKE_SIGNAL | WAKE_CHILD | WAKE_TIMER | WAKE_SOCKET | WAKE_MESSAGE,
                   wait_ms, &woken);
    now_ms = p->clock_monotonic_ms(p->ctx);
    if ((woken & WAKE_SIGNAL) != 0) {
        handle_signals(rt, now_ms);
    }
    if ((woken & WAKE_CHILD) != 0) {
        reap_children(rt, now_ms);
    }
    if ((woken & WAKE_MESSAGE) != 0 || more) {
        (void)process_bootstrap_events(rt, now_ms);
    }
    process_timers(rt, now_ms);
    retry_deferred(rt, now_ms);
    rt->loop_turns++;
}

void runtime_run(struct runtime *rt, unsigned long max_turns)
{
    while (max_turns == 0 || rt->loop_turns < max_turns) {
        if (rt->shutting_down && !any_active(rt)) {
            break;
        }
        runtime_turn(rt, -1);
    }
}
