/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * The one serial event loop. It turns platform wakes (signals, children,
 * timers, sockets, messages), timer deadlines and control requests into
 * service events, carries out the actions the state machine returns, and
 * nothing else. There are no locks and no blocking wait calls on the loop.
 */

#include "activity.h"
#include "control.h"
#include "demand.h"
#include "endpoint.h"
#include "events.h"
#include "launchd.h"
#include "manage.h"
#include "platform.h"
#include "process.h"
#include "sockets.h"
#include "store.h"
#include "usage.h"
#include "watch.h"

#include <errno.h>
#include <limits.h>
#include <signal.h>
#include <string.h>
#include <sys/wait.h>

/* Moves the service to the end of a queue of starts that wait, or out of any. */
static void set_queue(struct service *svc, struct start_queue *queue)
{
    struct start_queue *old = svc->queue;

    if (queue == old) {
        return;
    }
    if (svc->usage != NULL && svc->usage->next == svc) {
        svc->usage->next = NULL;
    }
    if (old != NULL) {
        if (svc->queue_previous != NULL) {
            svc->queue_previous->queue_next = svc->queue_next;
        }
        else {
            old->first = svc->queue_next;
        }
        if (svc->queue_next != NULL) {
            svc->queue_next->queue_previous = svc->queue_previous;
        }
        else {
            old->last = svc->queue_previous;
        }
    }
    svc->queue = queue;
    svc->queue_next = NULL;
    svc->queue_previous = NULL;
    if (queue != NULL) {
        svc->queue_previous = queue->last;
        if (queue->last != NULL) {
            queue->last->queue_next = svc;
        }
        else {
            queue->first = svc;
        }
        queue->last = svc;
    }
}

/* Where a start waits for what the whole system lacks. */
static struct start_queue *start_queue_of(struct runtime *rt, const struct service *svc)
{
    return svc->usage == NULL || svc->usage->uid == 0 ? &rt->deferred : &rt->deferred_users;
}

/*
 * Lets the user's next start try again when there is room for it. It comes after every
 * change of a service of that user, so a start that never happened passes its turn on.
 */
static void wake_user(struct runtime *rt, struct usage *usage)
{
    struct service *next = usage->waiting.first;

    /* One at a time, so that they keep their order. */
    if (next != NULL && usage->next == NULL && usage_may_start(rt, usage)) {
        next->user_deferred = false;
        set_queue(next, start_queue_of(rt, next));
        usage->next = next;
    }
}

static void forget_pid(struct runtime *rt, struct service *svc)
{
    map_remove(&rt->services_by_pid, &svc->by_pid);
    rt->system_processes -= svc->domain == &rt->system;
}

/* Brings the indexes, the timer and the deferred queue in line with the state. */
static void sync_service(struct runtime *rt, struct service *svc)
{
    uint64_t deadline = service_next_deadline(svc);

    if (svc->indexed_pid != svc->pid) {
        if (svc->indexed_pid > 0) {
            forget_pid(rt, svc);
        }
        if (svc->pid > 0) {
            map_insert(&rt->services_by_pid, &rt->mem, &svc->by_pid, (uint64_t)svc->pid);
            rt->system_processes += svc->domain == &rt->system;
        }
        svc->indexed_pid = svc->pid;
    }
    if (deadline == 0) {
        timer_disarm(&rt->timers, &svc->timer);
    }
    else {
        svc->timer.event = svc->state == STATE_THROTTLED ? EV_THROTTLE_EXPIRED : EV_SIGTERM_TIMEOUT;
        timer_arm(&rt->timers, &svc->timer, deadline);
    }
    if (svc->state != STATE_WAITING || !svc->spawn_deferred) {
        set_queue(svc, NULL);
    }
    else {
        set_queue(svc, svc->sockets_deferred ? &rt->for_sockets
                       : svc->user_deferred  ? &svc->usage->waiting
                                             : start_queue_of(rt, svc));
    }
    if (svc->usage != NULL) {
        usage_update(svc);
        wake_user(rt, svc->usage);
    }
    sockets_service_changed(rt, svc);
    activity_service_changed(rt, svc);
    events_service_changed(rt, svc);
    demand_service_changed(rt, svc);
}

static void free_service(struct runtime *rt, struct service *svc)
{
    struct domain *domain = svc->domain;
    struct usage *usage = svc->usage;

    manage_service_gone(rt, svc);
    demand_unload(rt, svc);
    sockets_close(rt, svc);
    activity_service_gone(rt, svc);
    events_service_gone(rt, svc);
    coalition_end(rt, svc, rt->platform->clock_monotonic_ms(rt->platform->ctx));
    timer_disarm(&rt->timers, &svc->timer);
    set_queue(svc, NULL);
    if (usage != NULL) {
        bool last = usage->services == 1;

        usage_remove(rt, svc);
        if (!last) {
            wake_user(rt, usage);
        }
    }
    if (svc->indexed_pid > 0) {
        forget_pid(rt, svc);
    }
    if (svc->id != 0) {
        map_remove(&rt->services_by_id, &svc->by_id);
        if (rt->endpoints != NULL) {
            endpoint_remove_owner(rt->endpoints, svc->id);
        }
    }
    if (process_owns(svc)) {
        process_remove_service(rt, svc);
    }
    else {
        domain_remove(domain, &rt->mem, svc);
        if (domain->ended && domain->count == 0) {
            manage_domain_empty(rt, domain);
        }
    }
}

static struct service *find_pid(struct runtime *rt, pid_t pid)
{
    return pid > 0
               ? MAP_ENTRY(map_first(&rt->services_by_pid, (uint64_t)pid), struct service, by_pid)
               : NULL;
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

/* A clean job is killed at once, and what it left behind follows after its exit. */
static void ask_to_end(struct runtime *rt, struct service *svc)
{
    const struct platform *p = rt->platform;

    if (!svc->def.transactions.enabled || !svc->set_up) {
        signal_job(rt, svc, SIGTERM);
    }
    else if (transaction_end(rt, svc) == SIGTERM && svc->pgid > 0 &&
             !svc->def.abandon_process_group && p->kill_group != NULL) {
        (void)p->kill_group(p->ctx, svc->pgid, SIGTERM);
    }
}

struct service *runtime_service_of_pid(struct runtime *rt, pid_t pid)
{
    return find_pid(rt, pid);
}

static uint32_t runtime_apply(struct runtime *rt, struct service *svc, enum event event,
                              const struct event_arg *arg);

/* A name that a privileged look-up may find: no user's job has one. */
static bool service_privileged(const struct service *svc)
{
    return svc->domain->kind != DOMAIN_USER && svc->domain->kind != DOMAIN_GUI &&
           (!svc->def.user_set || svc->def.uid == 0);
}

/* Its program runs: xpcproxy did all that the job asks for. */
static void note_set_up(struct runtime *rt, struct service *svc)
{
    svc->set_up = true;
    sync_service(rt, svc);
    manage_service_changed(rt, svc, EV_SPAWN_OK, 0, svc->pid, svc->starts);
}

static void do_spawn(struct runtime *rt, struct service *svc, uint64_t now_ms)
{
    struct spawn_request req;
    struct event_arg a;
    pid_t pid = 0;
    int error;

    memset(&a, 0, sizeof(a));
    a.now_ms = now_ms;
    if (svc->state == STATE_WAITING && !sockets_ready(svc)) {
        svc->spawn_deferred = true;
        svc->sockets_deferred = true;
        return;
    }
    svc->sockets_deferred = false;
    if (svc->usage != NULL && svc->state == STATE_WAITING && !usage_turn(rt, svc)) {
        svc->spawn_deferred = true;
        svc->user_deferred = true;
        return;
    }
    coalition_begin(rt, svc);
    error = spawn_request_build(rt->platform, svc, &req);
    if (error != 0) {
        coalition_end(rt, svc, now_ms);
        a.error = error;
        (void)runtime_apply(rt, svc, EV_SPAWN_FAIL, &a);
        return;
    }
    if (process_owns(svc)) {
        process_spawn_request(rt, svc, &req);
    }
    manage_job_limits(rt, req.limits, req.for_user);
    error = rt->platform->spawn_job(rt->platform->ctx, &req, &pid);
    spawn_request_free(&rt->mem, &req);
    if (error == 0 && pid <= 0) {
        error = EINVAL;
    }
    if (error != 0) {
        coalition_end(rt, svc, now_ms);
    }
    if ((error == EMFILE || error == ENFILE || error == EAGAIN) && svc->state == STATE_WAITING) {
        svc->spawn_deferred = true;
        svc->user_deferred = false;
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
    if (rt->platform->next_set_up == NULL && svc->pid == pid) {
        note_set_up(rt, svc);
    }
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
        coalition_end(rt, svc, now_ms);
    }
}

static uint32_t apply_event(struct runtime *rt, struct service *svc, enum event event,
                            const struct event_arg *arg)
{
    pid_t pid = svc->pid;
    uint64_t starts = svc->starts;
    uint64_t exits = svc->exits.count;
    uint32_t actions = service_event(svc, event, arg, &rt->log);

    if (svc->exits.count != exits) {
        manage_service_ended(rt, svc);
    }
    if ((actions & ACT_KILL_GROUP) != 0) {
        if (svc->dead_pgid > 0 && !svc->group_ended && rt->platform->kill_group != NULL) {
            (void)rt->platform->kill_group(rt->platform->ctx, svc->dead_pgid, SIGKILL);
        }
        svc->dead_pgid = 0;
        svc->group_ended = false;
    }
    if ((actions & ACT_SIGTERM) != 0) {
        ask_to_end(rt, svc);
    }
    if ((actions & ACT_SIGKILL) != 0) {
        signal_job(rt, svc, SIGKILL);
    }
    if (svc->coalition != 0 && (event == EV_EXIT || event == EV_SPAWN_FAIL) && svc->pid <= 0) {
        coalition_end(rt, svc, arg->now_ms);
    }
    if ((actions & ACT_SPAWN) != 0) {
        do_spawn(rt, svc, arg->now_ms);
    }
    if ((actions & ACT_FREE) != 0) {
        if (event == EV_EXIT && !svc->remove_requested) {
            /* RemoveAfterExit: who started it hears that the program ran, however short. */
            manage_service_changed(rt, svc, event, arg->error, pid, starts);
        }
        free_service(rt, svc);
        return actions;
    }
    if (event == EV_SPAWN_FAIL && svc->refused) {
        /* Final: the clients' send rights die with the names. */
        endpoint_remove_owner(rt->endpoints, svc->id);
    }
    sync_service(rt, svc);
    manage_service_changed(rt, svc, event, arg->error, pid, starts);
    return actions;
}

static uint32_t runtime_apply(struct runtime *rt, struct service *svc, enum event event,
                              const struct event_arg *arg)
{
    uid_t before = log_about(&rt->log, usage_owner(svc));
    uint32_t actions = apply_event(rt, svc, event, arg);

    (void)log_about(&rt->log, before);
    return actions;
}

#define TIMER_TURN_BUDGET 256

static void process_timers(struct runtime *rt, uint64_t now_ms)
{
    for (unsigned n = 0; n < TIMER_TURN_BUDGET; n++) {
        struct timer *t = rt->timers.first;
        struct event_arg a;

        if (t == NULL || t->deadline_ms > now_ms) {
            return;
        }
        timer_disarm(&rt->timers, t);
        if (t->event == TIMER_WAITER) {
            manage_waiter_timeout(rt, t);
            continue;
        }
        if (t->event == TIMER_STORE) {
            store_timeout(rt);
            continue;
        }
        if (t->event == TIMER_DEMAND) {
            demand_timer(rt, t, now_ms);
            continue;
        }
        if (t->event == TIMER_WATCH) {
            watch_timer(rt, t, now_ms);
            continue;
        }
        if (t->event == TIMER_SOCKETS) {
            sockets_timer(rt, t, now_ms);
            continue;
        }
        if (t->event == TIMER_ACTIVITY) {
            activity_timer(rt, t, now_ms);
            continue;
        }
        if (t->event == TIMER_EVENTS) {
            events_timer(rt, t, now_ms);
            continue;
        }
        if (t->event == TIMER_SHUTDOWN) {
            shutdown_timer(rt, t, now_ms);
            continue;
        }
        if (t->event == TIMER_COALITION) {
            coalition_timer(rt, t, now_ms);
            continue;
        }
        memset(&a, 0, sizeof(a));
        a.now_ms = now_ms;
        (void)runtime_apply(rt, MAP_ENTRY(t, struct service, timer), (enum event)t->event, &a);
    }
}

static void reap_children(struct runtime *rt, uint64_t now_ms)
{
    const struct platform *p = rt->platform;
    pid_t ready = 0;
    unsigned guard;

    while (p->next_set_up != NULL && p->next_set_up(p->ctx, &ready) > 0) {
        struct service *svc = find_pid(rt, ready);

        if (svc != NULL) {
            note_set_up(rt, svc);
        }
    }

    for (guard = 0; guard < 4096; guard++) {
        pid_t pid = 0;
        int status = 0;
        int r;
        struct service *svc;
        struct event_arg a;

        if (rt->platform->ended != NULL && rt->platform->ended(rt->platform->ctx, &pid) > 0) {
            /*
             * The leader is gone and its number is still taken: what is left of its group is
             * ended now. After the reap the kernel may give the number to another group.
             */
            svc = find_pid(rt, pid);
            if (svc != NULL && svc->pgid > 0 && !svc->def.abandon_process_group &&
                rt->platform->kill_group != NULL) {
                (void)rt->platform->kill_group(rt->platform->ctx, svc->pgid, SIGKILL);
                svc->group_ended = true;
            }
            pid = 0;
        }
        r = rt->platform->reap(rt->platform->ctx, &pid, &status);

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
        if (watch_reaped(rt, pid, now_ms) || sockets_reaped(rt, pid, now_ms) ||
            shutdown_reaped(rt, pid, status, now_ms)) {
            continue;
        }
        memset(&a, 0, sizeof(a));
        a.now_ms = now_ms;
        if (rt->platform->spawn_failure != NULL) {
            struct spawn_failure failure = {"unknown", 0, ""};

            if (rt->platform->spawn_failure(rt->platform->ctx, pid, &failure) > 0) {
                svc = find_pid(rt, pid);
                if (svc == NULL) {
                    log_message_for(&rt->log, LOG_NOBODY, LOG_NOTE,
                                    "setup failed for pid %d (no job) at %s: %d", (int)pid,
                                    failure.step, failure.error);
                    continue;
                }
                a.error = failure.error;
                a.spawn_step = failure.step;
                a.spawn_reason = failure.reason;
                (void)runtime_apply(rt, svc, EV_SPAWN_FAIL, &a);
                continue;
            }
        }
        svc = find_pid(rt, pid);
        if (svc == NULL) {
            log_message_for(&rt->log, LOG_NOBODY, LOG_NOTE, "reaped pid %d (no job)", (int)pid);
            continue;
        }
        if (WIFEXITED(status)) {
            a.status = WEXITSTATUS(status);
        }
        else if (WIFSIGNALED(status)) {
            a.signal = WTERMSIG(status);
        }
        if (rt->platform->exit_reason != NULL &&
            rt->platform->exit_reason(rt->platform->ctx, pid, &a.exit) != 0) {
            memset(&a.exit, 0, sizeof(a.exit));
        }
        (void)runtime_apply(rt, svc, EV_EXIT, &a);
    }
}

static void stop_domain(struct runtime *rt, struct domain *domain, uint64_t now_ms)
{
    struct service *s = domain->services;

    while (s != NULL) {
        struct service *next = s->next;
        struct event_arg a;

        memset(&a, 0, sizeof(a));
        a.now_ms = now_ms;
        (void)runtime_apply(rt, s, EV_SHUTDOWN, &a);
        s = next;
    }
}

static bool in_scope(const struct runtime *rt, const struct service *svc, enum stop_scope scope)
{
    return (svc->domain == &rt->system) == (scope == STOP_SYSTEM);
}

static void each_running(struct runtime *rt, enum stop_scope scope, uint64_t deadline_ms,
                         void (*visit)(struct runtime *, struct service *, uint64_t))
{
    for (size_t i = 0; i < process_map_buckets(&rt->services_by_pid); i++) {
        struct map_node *node = process_map_bucket(&rt->services_by_pid, i);

        while (node != NULL) {
            struct service *svc = MAP_ENTRY(node, struct service, by_pid);

            node = node->next;
            if (in_scope(rt, svc, scope)) {
                visit(rt, svc, deadline_ms);
            }
        }
    }
}

/* One that is killed already has no deadline any more. */
static void cut_deadline(struct runtime *rt, struct service *svc, uint64_t deadline_ms)
{
    if (svc->state == STATE_EXITING && !svc->killed_by_us &&
        (svc->exit_deadline_ms == 0 || svc->exit_deadline_ms > deadline_ms)) {
        svc->exit_deadline_ms = deadline_ms;
        sync_service(rt, svc);
    }
}

/* From the SIGKILL of a job to the deadline of all of them. */
#define KILL_MARGIN_MS 2000u

void runtime_stop_jobs(struct runtime *rt, enum stop_scope scope, uint64_t deadline_ms,
                       uint64_t now_ms)
{
    if (deadline_ms > now_ms + 2 * KILL_MARGIN_MS) {
        deadline_ms -= KILL_MARGIN_MS;
    }
    if (scope == STOP_SYSTEM) {
        stop_domain(rt, &rt->system, now_ms);
    }
    else {
        process_close_all(rt, now_ms);
        for (size_t i = 0; i < process_map_buckets(&rt->domains_by_scope); i++) {
            struct map_node *node = process_map_bucket(&rt->domains_by_scope, i);

            while (node != NULL) {
                struct domain *domain = MAP_ENTRY(node, struct domain, by_scope);

                node = node->next;
                stop_domain(rt, domain, now_ms);
            }
        }
    }
    each_running(rt, scope, deadline_ms, cut_deadline);
}

size_t runtime_running_jobs(const struct runtime *rt, enum stop_scope scope)
{
    if (scope == STOP_USERS) {
        return rt->services_by_pid.count - rt->system_processes;
    }
    /* What launchd has still to write counts for the system. */
    return rt->system_processes + (store_busy(rt) ? 1 : 0);
}

static void kill_job(struct runtime *rt, struct service *svc, uint64_t deadline_ms)
{
    (void)deadline_ms;
    log_message(&rt->log, LOG_ERROR, "%s: pid %d is still there; sending SIGKILL", svc->def.label,
                (int)svc->pid);
    svc->killed_by_us = true;
    svc->exit_deadline_ms = 0;
    signal_job(rt, svc, SIGKILL);
    sync_service(rt, svc);
}

void runtime_kill_jobs(struct runtime *rt, enum stop_scope scope, uint64_t now_ms)
{
    (void)now_ms;
    each_running(rt, scope, 0, kill_job);
}

void runtime_stop_helpers(struct runtime *rt, uint64_t now_ms)
{
    struct service *next;

    rt->shutting_down = true;
    watch_stop(rt);
    sockets_stop(rt);
    /* The system's jobs run on until it is their turn, but none starts again. */
    for (struct service *svc = rt->system.services; svc != NULL; svc = next) {
        next = svc->next;
        if (svc->pid > 0) {
            svc->halted = true;
        }
        else {
            struct event_arg a;

            memset(&a, 0, sizeof(a));
            a.now_ms = now_ms;
            (void)runtime_apply(rt, svc, EV_SHUTDOWN, &a);
        }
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
            if (shutdown_begin(rt, SHUTDOWN_JOBS_ONLY, now_ms) == 0) {
                log_message(&rt->log, LOG_NOTE, "signal %d: stopping jobs", sig);
                /* Nobody waits for an answer, so nothing more is begun in this turn. */
                shutdown_turn(rt, now_ms);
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

static void control_request(void *handler, const struct control_request *request)
{
    control_handle(handler, request);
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
    if (platform->clock_continuous_ms != NULL) {
        rt->asleep_ms = platform->clock_continuous_ms(platform->ctx) -
                        platform->clock_monotonic_ms(platform->ctx);
    }
    rt->endpoints = endpoint_domain_create(platform);
    if (rt->endpoints == NULL || store_init(rt) != 0) {
        return ENOMEM;
    }
    if (platform->bootstrap_attach != NULL) {
        platform->bootstrap_attach(platform->ctx, rt->endpoints);
    }
    process_attach(rt);
    rt->control = control_create(rt);
    if (rt->control == NULL) {
        return ENOMEM;
    }
    if (platform->control_attach != NULL) {
        platform->control_attach(platform->ctx, control_request, rt->control);
    }
    {
        int r = endpoint_add_service(rt->endpoints, 0, "launchd", true, SYSTEM_DOMAIN_NAME, false,
                                     false);

        if (r != 0) {
            int error = r == BOOTSTRAP_NO_MEMORY ? ENOMEM : r;

            log_message(&rt->log, LOG_ERROR,
                        "cannot create bootstrap port " SYSTEM_DOMAIN_NAME ": %d", error);
            return error;
        }
    }
    return 0;
}

/* All but the system's, which its domain frees. */
static void free_user_services(struct runtime *rt)
{
    for (size_t i = 0; i < process_map_buckets(&rt->services_by_id); i++) {
        struct map_node *node = process_map_bucket(&rt->services_by_id, i);

        while (node != NULL) {
            struct service *svc = MAP_ENTRY(node, struct service, by_id);

            node = node->next;
            manage_cancel_waiters(rt, svc);
            if (svc->domain != &rt->system) {
                free_service(rt, svc);
            }
        }
    }
}

void runtime_free(struct runtime *rt)
{
    /* First: a client hears of launchd's end, not of each thing that ends with it. */
    if (rt->platform->control_attach != NULL) {
        rt->platform->control_attach(rt->platform->ctx, NULL, NULL);
    }
    control_destroy(rt->control);
    rt->control = NULL;
    free_user_services(rt);
    for (struct service *s = rt->system.services; s != NULL; s = s->next) {
        demand_unload(rt, s);
        sockets_close(rt, s);
        activity_service_gone(rt, s);
        events_service_gone(rt, s);
        coalition_end(rt, s, rt->platform->clock_monotonic_ms(rt->platform->ctx));
    }
    demand_free(rt);
    sockets_free(rt);
    watch_free(rt);
    activity_free(rt);
    events_free(rt);
    coalition_free(rt);
    manage_free(rt);
    store_free(rt);
    map_free(&rt->clients, &rt->mem);
    map_free(&rt->usages, &rt->mem);
    domain_free(&rt->mem, &rt->system);
    map_free(&rt->services_by_id, &rt->mem);
    map_free(&rt->services_by_pid, &rt->mem);
    rt->timers.first = NULL;
    memset(&rt->deferred, 0, sizeof(rt->deferred));
    memset(&rt->deferred_users, 0, sizeof(rt->deferred_users));
    if (rt->platform->bootstrap_attach != NULL) {
        rt->platform->bootstrap_attach(rt->platform->ctx, NULL);
    }
    endpoint_domain_destroy(rt->endpoints);
    rt->endpoints = NULL;
}

int runtime_register(struct runtime *rt, struct service *svc, const char **why)
{
    const struct definition *def = &svc->def;
    bool privileged = service_privileged(svc);
    int error = 0;
    int r = 0;

    svc->id = ++rt->next_service_id;
    map_insert(&rt->services_by_id, &rt->mem, &svc->by_id, svc->id);
    if (svc->domain->scope != 0) {
        /* Without it the names would be the system's. */
        r = endpoint_add_owner(rt->endpoints, svc->id, def->label, svc->domain->scope);
        if (r != 0) {
            log_message(&rt->log, LOG_ERROR, "%s: cannot register its names (%d)", def->label, r);
            *why = "out of memory";
            return ENOMEM;
        }
    }
    for (size_t k = 0; k < def->nmach_services; k++) {
        const struct mach_service_def *ms = &def->mach_services[k];

        r = endpoint_add_service(rt->endpoints, svc->id, def->label, privileged, ms->name,
                                 ms->hide_until_check_in, ms->reset_at_close);
        if (r == BOOTSTRAP_SERVICE_ACTIVE) {
            struct endpoint *existing =
                endpoint_find_in(rt->endpoints, svc->domain->scope, ms->name);

            log_message(&rt->log, LOG_ERROR, "%s: service %s already registered by %s", def->label,
                        ms->name, existing != NULL ? existing->owner->label : "another job");
        }
        else if (r != 0) {
            log_message(&rt->log, LOG_ERROR, "%s: MachServices %s: cannot register (%d)",
                        def->label, ms->name, r);
            if (r == BOOTSTRAP_NO_MEMORY) {
                *why = "out of memory";
                error = ENOMEM;
            }
        }
    }
    if (error == 0) {
        error = demand_load(rt, svc, why);
        if (error != 0) {
            log_message(&rt->log, LOG_ERROR, "%s: cannot wait for what starts it: %s", def->label,
                        *why);
        }
    }
    if (error == 0) {
        error = events_service_loaded(rt, svc);
        if (error != 0) {
            *why = error == EEXIST   ? "another job publishes one of its event streams"
                   : error == ENOSPC ? "too many event subscriptions"
                                     : "out of memory";
            log_message(&rt->log, LOG_ERROR, "%s: cannot take its event streams: %s", def->label,
                        *why);
        }
    }
    return error;
}

void runtime_watch_mounts(struct runtime *rt, bool on)
{
    const struct platform *p = rt->platform;
    unsigned before = rt->mount_watchers;

    rt->mount_watchers += on ? 1 : (unsigned)-1;
    if (p->mounts_watch != NULL && (before == 0 || rt->mount_watchers == 0)) {
        p->mounts_watch(p->ctx, on);
    }
}

void runtime_sockets_ready(struct runtime *rt, struct service *svc)
{
    if (svc->sockets_deferred) {
        svc->sockets_deferred = false;
        sync_service(rt, svc); /* retry_deferred starts it */
    }
    manage_service_ready(rt, svc);
}

void runtime_start_loaded(struct runtime *rt, struct service *svc)
{
    if (svc->state == STATE_LOADED && (svc->def.run_at_load || svc->def.keep_alive) &&
        svc->runs == 0 && !svc->spent) {
        struct event_arg a;

        memset(&a, 0, sizeof(a));
        a.reason = svc->def.run_at_load ? REASON_LOAD : REASON_KEEP_ALIVE;
        (void)runtime_event(rt, svc, EV_START, &a);
    }
}

int runtime_load(struct runtime *rt)
{
    size_t i;
    int total = 0;

    if (!rt->store.system->loaded) {
        store_load_system(rt);
    }
    for (i = 0; i < rt->nload_paths; i++) {
        total += domain_load_dir(rt->platform, &rt->log, &rt->system, rt->load_paths[i]);
    }
    /* All names are there before the first job runs. */
    for (struct service *s = rt->system.services; s != NULL; s = s->next) {
        if (s->id == 0) {
            manage_apply_override(rt, s);
            const char *why = NULL;

            (void)runtime_register(rt, s, &why);
        }
    }
    for (struct service *s = rt->system.services; s != NULL; s = s->next) {
        runtime_start_loaded(rt, s);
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

/* In the order they were deferred, until the system refuses one again. */
static void retry_deferred(struct runtime *rt, uint64_t now_ms)
{
    struct service *svc;

    while ((svc = rt->deferred.first != NULL ? rt->deferred.first : rt->deferred_users.first) !=
           NULL) {
        svc->spawn_deferred = false;
        do_spawn(rt, svc, now_ms);
        if (svc->state == STATE_WAITING && svc->spawn_deferred && !svc->user_deferred &&
            !svc->sockets_deferred) {
            return;
        }
        sync_service(rt, svc);
    }
}

#define BOOTSTRAP_TURN_BUDGET 64

static struct service *find_service_by_id(struct runtime *rt, uint64_t id)
{
    return MAP_ENTRY(map_first(&rt->services_by_id, id), struct service, by_id);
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
        if (svc == NULL || rt->shutting_down) {
            continue;
        }
        memset(&a, 0, sizeof(a));
        a.now_ms = now_ms;
        (void)runtime_apply(rt, svc, EV_MESSAGE, &a);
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

#define HELPER_TURN_BUDGET 64

/* What the helpers say, sockets with something to read, mounts and the clock. */
static bool process_demand(struct runtime *rt, uint64_t now_ms)
{
    const struct platform *p = rt->platform;
    bool more = false;
    unsigned n;

    if (rt->shutting_down) {
        for (n = 0; p->next_helper_ready != NULL && n < HELPER_TURN_BUDGET; n++) {
            int channel = -1;

            if (p->next_helper_ready(p->ctx, &channel) <= 0) {
                return false;
            }
            (void)shutdown_helper_ready(rt, channel, now_ms);
        }
        return n == HELPER_TURN_BUDGET;
    }
    if (p->clock_changed != NULL && p->clock_changed(p->ctx)) {
        if (p->clock_continuous_ms != NULL) {
            uint64_t asleep = p->clock_continuous_ms(p->ctx) - p->clock_monotonic_ms(p->ctx);

            /* Read one after the other, the two differ by a little without any sleep. */
            if (asleep > rt->asleep_ms + 1) {
                rt->asleep_ms = asleep;
                activity_clock_changed(rt);
            }
        }
        demand_clock_changed(rt, now_ms);
    }
    if (p->mounted != NULL && p->mounted(p->ctx)) {
        sockets_mounted(rt);
        demand_mounted(rt, now_ms);
    }
    for (n = 0; p->next_helper_ready != NULL && n < HELPER_TURN_BUDGET; n++) {
        int channel = -1;

        if (p->next_helper_ready(p->ctx, &channel) <= 0) {
            break;
        }
        if (!watch_ready(rt, channel, now_ms)) {
            (void)sockets_helper_ready(rt, channel, now_ms);
        }
    }
    more = n == HELPER_TURN_BUDGET;
    for (n = 0; p->next_socket_ready != NULL && n < HELPER_TURN_BUDGET; n++) {
        struct service *svc;
        struct event_arg a;
        uint64_t id = 0;

        if (p->next_socket_ready(p->ctx, &id) <= 0) {
            break;
        }
        svc = find_service_by_id(rt, id);
        if (svc != NULL) {
            memset(&a, 0, sizeof(a));
            a.now_ms = now_ms;
            (void)runtime_apply(rt, svc, EV_SOCKET, &a);
        }
    }
    more = more || n == HELPER_TURN_BUDGET;
    return demand_turn(rt, now_ms) || more;
}

/* Nothing is left to do: the kernel ends the machine, or refused to. */
static bool runtime_over(const struct runtime *rt)
{
    return rt->shutdown.state == SHUTDOWN_STAYED;
}

void runtime_turn(struct runtime *rt, int timeout_ms)
{
    const struct platform *p = rt->platform;
    uint64_t now_ms = p->clock_monotonic_ms(p->ctx);
    uint64_t deadline;
    uint32_t woken = 0;
    int wait_ms = timeout_ms;
    bool more_ends;
    bool more;

    handle_signals(rt, now_ms);
    more_ends =
        (rt->clients.count != 0 || rt->activities != NULL) && process_client_ends(rt, now_ms);
    reap_children(rt, now_ms);
    process_timers(rt, now_ms);
    more_ends = process_demand(rt, now_ms) || more_ends;
    retry_deferred(rt, now_ms);
    more = process_bootstrap_events(rt, now_ms);
    store_turn(rt);
    shutdown_turn(rt, now_ms);

    deadline = rt->timers.first != NULL ? rt->timers.first->deadline_ms : 0;
    if (runtime_over(rt)) {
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
    if ((wait_ms < 0 || wait_ms > DEFERRED_RETRY_MS) &&
        (rt->deferred.first != NULL || rt->deferred_users.first != NULL)) {
        wait_ms = DEFERRED_RETRY_MS;
    }
    if (more || more_ends) {
        wait_ms = 0;
    }
    p->wait_events(p->ctx,
                   WAKE_SIGNAL | WAKE_CHILD | WAKE_TIMER | WAKE_SOCKET | WAKE_MESSAGE |
                       WAKE_CLIENT | WAKE_HELPER | WAKE_DEMAND,
                   wait_ms, &woken);
    now_ms = p->clock_monotonic_ms(p->ctx);
    if ((woken & WAKE_SIGNAL) != 0) {
        handle_signals(rt, now_ms);
    }
    if ((woken & WAKE_CLIENT) != 0) {
        (void)process_client_ends(rt, now_ms);
    }
    if ((woken & WAKE_CHILD) != 0) {
        reap_children(rt, now_ms);
    }
    if ((woken & WAKE_MESSAGE) != 0 || more) {
        (void)process_bootstrap_events(rt, now_ms);
    }
    process_timers(rt, now_ms);
    retry_deferred(rt, now_ms);
    shutdown_turn(rt, now_ms);
    rt->loop_turns++;
}

void runtime_run(struct runtime *rt, unsigned long max_turns)
{
    while (max_turns == 0 || rt->loop_turns < max_turns) {
        if (runtime_over(rt)) {
            break;
        }
        runtime_turn(rt, -1);
    }
}
