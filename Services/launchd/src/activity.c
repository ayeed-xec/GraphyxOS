/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * All times here are on the continuous clock, which goes on in sleep. One timer of the
 * runtime waits for the moment at which the first activity can wait no longer; then all
 * that are due run, and so those with a grace period share a wake.
 */

#include "activity.h"

#include "map.h"
#include "platform.h"
#include "process.h"

#include <errno.h>
#include <string.h>

#define SWEEP_BUDGET 64
#define DEFER_MIN_MS 60000u
#define DEFER_PART 10u /* of the interval */
#define START_AGAIN_MIN_MS 1000u

struct user_activities {
    struct map_node by_uid;
    uid_t uid;
    size_t owners; /* it goes with the last */
    size_t count;
};

/* What a job, or a process that is no job's, has registered. It goes with the last of them. */
struct service_activities {
    struct map_node by_pid; /* only without svc */
    struct service *svc;
    pid_t pid; /* the process of now, or 0 */
    uint32_t pid_version;
    uint64_t starts; /* of the service, for that process */
    struct user_activities *user;
    struct activity *first;
    size_t count;
    size_t ready;
    struct activity_waiter *waiter;
    bool started_for; /* something was ready when it was started */
    struct timer start;
    bool tried;
    uint64_t tried_ms; /* uptime of the last event that was to start the job */
};

struct activity {
    struct activity *next;
    struct activity **link;
    struct service_activities *owner;
    struct activity_criteria criteria;
    enum activity_state state; /* WAIT, RUN or CONTINUE */
    bool ready;                /* WAIT, and due: for the next that asks */
    bool claimed;              /* the process of now registered it, too, and so has a handler */
    bool told;                 /* RUN was the answer to a request, but may be lost */
    bool renewed;              /* it got other criteria while it ran */
    uint64_t base_ms;
    uint64_t due_ms;
    struct timer due;
    struct timer latest;
    char name[];
};

struct activity_engine {
    struct map processes; /* struct service_activities, by pid */
    struct map users;
    size_t owners;
    struct timer_heap due; /* these two on the continuous clock */
    struct timer_heap latest;
    struct timer timer;
    bool sweeping; /* the budget ended before the due ones did */
};

static uint64_t uptime(const struct runtime *rt)
{
    return rt->platform->clock_monotonic_ms(rt->platform->ctx);
}

static uint64_t continuous(const struct runtime *rt)
{
    return uptime(rt) + rt->asleep_ms;
}

static uint64_t later(uint64_t a, uint64_t b)
{
    return a > b ? a : b;
}

static void arm(struct runtime *rt, struct timer *timer, uint64_t deadline_ms)
{
    timer->event = TIMER_ACTIVITY;
    timer_arm(&rt->timers, timer, later(deadline_ms, 1));
}

static void arm_engine(struct runtime *rt)
{
    struct activity_engine *engine = rt->activities;

    if (engine->sweeping) {
        arm(rt, &engine->timer, uptime(rt));
    }
    else if (engine->latest.first != NULL) {
        uint64_t latest_ms = engine->latest.first->deadline_ms;

        arm(rt, &engine->timer, later(latest_ms, rt->asleep_ms) - rt->asleep_ms);
    }
    else {
        timer_disarm(&rt->timers, &engine->timer);
    }
}

/* ---- the time of one activity ---- */

static void set_ready(struct activity *a, bool ready)
{
    if (a->ready != ready) {
        a->ready = ready;
        a->owner->ready += ready ? 1 : (size_t)-1;
    }
}

static void unschedule(struct runtime *rt, struct activity *a)
{
    timer_disarm(&rt->activities->due, &a->due);
    timer_disarm(&rt->activities->latest, &a->latest);
    set_ready(a, false);
    a->told = false;
}

static void schedule(struct runtime *rt, struct activity *a, uint64_t due_ms)
{
    unschedule(rt, a);
    a->state = ACTIVITY_WAIT;
    a->due_ms = due_ms;
    timer_arm(&rt->activities->due, &a->due, due_ms);
    timer_arm(&rt->activities->latest, &a->latest, due_ms + a->criteria.grace_ms);
    arm_engine(rt);
}

static void make_ready(struct runtime *rt, struct activity *a)
{
    unschedule(rt, a);
    a->state = ACTIVITY_WAIT;
    set_ready(a, true);
}

/* The first time after now. The intervals keep to those of the registration. */
static uint64_t next_due(const struct activity *a, uint64_t now_ms)
{
    uint64_t due_ms = a->base_ms + a->criteria.delay_ms;

    if (due_ms <= now_ms) {
        due_ms += ((now_ms - due_ms) / a->criteria.interval_ms + 1) * a->criteria.interval_ms;
    }
    return due_ms;
}

static void defer(struct runtime *rt, struct activity *a)
{
    schedule(rt, a, continuous(rt) + later(DEFER_MIN_MS, a->criteria.interval_ms / DEFER_PART));
}

/* ---- owners ---- */

static struct user_activities *user_of(struct runtime *rt, uid_t uid)
{
    struct activity_engine *engine = rt->activities;
    struct user_activities *user =
        MAP_ENTRY(map_first(&engine->users, uid), struct user_activities, by_uid);

    if (user == NULL) {
        user = rt->mem.alloc(rt->mem.ctx, sizeof(*user));
        if (user != NULL) {
            memset(user, 0, sizeof(*user));
            user->uid = uid;
            map_insert(&engine->users, &rt->mem, &user->by_uid, uid);
        }
    }
    return user;
}

static void leave_user(struct runtime *rt, struct user_activities *user)
{
    if (--user->owners == 0) {
        map_remove(&rt->activities->users, &user->by_uid);
        rt->mem.free(rt->mem.ctx, user);
    }
}

static void end_waiter(struct service_activities *owner, int error)
{
    struct activity_waiter *waiter = owner->waiter;

    if (waiter != NULL) {
        owner->waiter = NULL;
        waiter->done(waiter, error, NULL, ACTIVITY_WAIT);
    }
}

static void engine_stop(struct runtime *rt)
{
    struct activity_engine *engine = rt->activities;

    if (engine != NULL && engine->owners == 0) {
        timer_disarm(&rt->timers, &engine->timer);
        map_free(&engine->processes, &rt->mem);
        map_free(&engine->users, &rt->mem);
        rt->mem.free(rt->mem.ctx, engine);
        rt->activities = NULL;
    }
}

/* For an owner that has no activity any more. */
static void drop_owner(struct runtime *rt, struct service_activities *owner, int error)
{
    end_waiter(owner, error);
    timer_disarm(&rt->timers, &owner->start);
    if (owner->svc != NULL) {
        owner->svc->activities = NULL;
    }
    else {
        map_remove(&rt->activities->processes, &owner->by_pid);
        /* A private domain of the process needs the same watch (process.c). */
        if (map_first(&rt->clients, (uint64_t)owner->pid) == NULL) {
            rt->platform->client_unwatch(rt->platform->ctx, owner->pid);
        }
    }
    leave_user(rt, owner->user);
    rt->mem.free(rt->mem.ctx, owner);
    rt->activities->owners--;
    engine_stop(rt);
}

static void free_activity(struct runtime *rt, struct activity *a)
{
    unschedule(rt, a);
    *a->link = a->next;
    if (a->next != NULL) {
        a->next->link = a->link;
    }
    a->owner->count--;
    a->owner->user->count--;
    rt->mem.free(rt->mem.ctx, a);
}

/* The activity, and its owner if it was the last one. */
static void remove_activity(struct runtime *rt, struct activity *a)
{
    struct service_activities *owner = a->owner;

    free_activity(rt, a);
    if (owner->count == 0) {
        drop_owner(rt, owner, ENOENT);
    }
    else {
        arm_engine(rt);
    }
}

static void remove_owner(struct runtime *rt, struct service_activities *owner)
{
    while (owner->first != NULL) {
        free_activity(rt, owner->first);
    }
    arm_engine(rt);
    drop_owner(rt, owner, ECANCELED);
}

static struct service_activities *find_owner(struct runtime *rt,
                                             const struct activity_caller *caller)
{
    struct service *svc = runtime_service_of_pid(rt, caller->pid);
    struct service_activities *owner;

    if (svc != NULL) {
        return svc->activities;
    }
    if (rt->activities == NULL) {
        return NULL;
    }
    owner = MAP_ENTRY(map_first(&rt->activities->processes, (uint64_t)caller->pid),
                      struct service_activities, by_pid);
    if (owner != NULL && owner->pid_version != caller->pid_version) {
        /* The pid is another process now, or another program. */
        process_gone(rt, caller->pid, rt->platform->clock_monotonic_ms(rt->platform->ctx));
        return NULL;
    }
    return owner;
}

static int watch_process(struct runtime *rt, const struct activity_caller *caller)
{
    struct client client;

    memset(&client, 0, sizeof(client));
    client.pid = caller->pid;
    client.pid_version = caller->pid_version;
    client.uid = caller->uid;
    return rt->platform->client_watch(rt->platform->ctx, &client);
}

static int make_owner(struct runtime *rt, const struct activity_caller *caller,
                      struct service_activities **out)
{
    struct activity_engine *engine = rt->activities;
    struct service_activities *owner;
    struct service *svc = runtime_service_of_pid(rt, caller->pid);
    int error = 0;

    if (engine == NULL) {
        engine = rt->mem.alloc(rt->mem.ctx, sizeof(*engine));
        if (engine == NULL) {
            return ENOMEM;
        }
        memset(engine, 0, sizeof(*engine));
        rt->activities = engine;
    }
    owner = rt->mem.alloc(rt->mem.ctx, sizeof(*owner));
    if (owner == NULL) {
        engine_stop(rt);
        return ENOMEM;
    }
    memset(owner, 0, sizeof(*owner));
    owner->user = user_of(rt, caller->uid);
    if (owner->user == NULL) {
        error = ENOMEM;
    }
    else {
        owner->user->owners++;
        error = svc == NULL ? watch_process(rt, caller) : 0;
    }
    if (error != 0) {
        if (owner->user != NULL) {
            leave_user(rt, owner->user);
        }
        rt->mem.free(rt->mem.ctx, owner);
        engine_stop(rt);
        if (error == ESRCH) {
            /* The watch is gone, and a private domain of the process needed it, too. */
            process_gone(rt, caller->pid, rt->platform->clock_monotonic_ms(rt->platform->ctx));
        }
        return error;
    }
    owner->pid = caller->pid;
    owner->pid_version = caller->pid_version;
    owner->svc = svc;
    if (svc != NULL) {
        owner->starts = svc->starts;
        svc->activities = owner;
    }
    else {
        map_insert(&engine->processes, &rt->mem, &owner->by_pid, (uint64_t)owner->pid);
    }
    engine->owners++;
    *out = owner;
    return 0;
}

/* ---- giving out work ---- */

/* One whose answer may be lost comes first, then the one that is due longest. */
static struct activity *next_ready(const struct service_activities *owner)
{
    struct activity *best = NULL;

    for (struct activity *a = owner->first; a != NULL; a = a->next) {
        if (a->told) {
            return a;
        }
        if (a->ready && a->claimed && (best == NULL || a->due_ms < best->due_ms)) {
            best = a;
        }
    }
    return best;
}

static void deliver(struct runtime *rt, struct service_activities *owner)
{
    struct activity_waiter *waiter = owner->waiter;
    struct activity *a;

    if (waiter == NULL || rt->shutting_down) {
        return;
    }
    a = next_ready(owner);
    if (a != NULL) {
        unschedule(rt, a);
        a->state = ACTIVITY_RUN;
        a->told = true;
        owner->waiter = NULL;
        waiter->done(waiter, 0, a->name, ACTIVITY_RUN);
    }
}

/*
 * The job is started by a timer and not here, where its state may be just changing. A
 * start that came to nothing is not tried again at once.
 */
static void want_start(struct runtime *rt, struct service_activities *owner)
{
    const struct service *svc = owner->svc;
    uint64_t now_ms = uptime(rt);

    if (svc == NULL || owner->pid != 0 || owner->ready == 0 || owner->start.armed ||
        rt->shutting_down || svc->state != STATE_LOADED || svc->spent || svc->halted) {
        return;
    }
    if (owner->tried) {
        now_ms = later(now_ms, owner->tried_ms + later(svc->def.throttle_ms, START_AGAIN_MIN_MS));
    }
    arm(rt, &owner->start, now_ms);
}

static void start_job(struct runtime *rt, struct service_activities *owner, uint64_t now_ms)
{
    struct service *svc = owner->svc;
    struct event_arg arg;

    if (owner->pid != 0 || owner->ready == 0 || svc->state != STATE_LOADED) {
        return; /* activity_service_changed sees to the rest */
    }
    owner->tried = true;
    owner->tried_ms = now_ms;
    memset(&arg, 0, sizeof(arg));
    arg.now_ms = now_ms;
    /* It may be freed by this, and the owner with it. */
    (void)runtime_event(rt, svc, EV_TIMER, &arg);
}

static void sweep(struct runtime *rt)
{
    struct activity_engine *engine = rt->activities;
    uint64_t now_ms = continuous(rt);

    for (unsigned n = 0; n < SWEEP_BUDGET; n++) {
        struct timer *timer = engine->due.first;
        struct activity *a;

        if (timer == NULL || timer->deadline_ms > now_ms) {
            break;
        }
        a = (struct activity *)(void *)((char *)timer - offsetof(struct activity, due));
        make_ready(rt, a);
        deliver(rt, a->owner);
        want_start(rt, a->owner);
    }
    engine->sweeping = engine->due.first != NULL && engine->due.first->deadline_ms <= now_ms;
    arm_engine(rt);
}

/* ---- requests ---- */

static bool name_valid(const char *name)
{
    size_t length = 0;

    for (; name[length] != '\0'; length++) {
        if (length == ACTIVITY_NAME_MAX - 1 || (unsigned char)name[length] < 0x20 ||
            name[length] == 0x7f) {
            return false;
        }
    }
    return length != 0;
}

static bool criteria_valid(const struct activity_criteria *criteria)
{
    return criteria->delay_ms <= MAX_SECONDS * 1000u && criteria->grace_ms <= MAX_SECONDS * 1000u &&
           criteria->interval_ms <= MAX_SECONDS * 1000u &&
           (!criteria->repeating || criteria->interval_ms != 0);
}

static bool criteria_equal(const struct activity_criteria *a, const struct activity_criteria *b)
{
    return a->delay_ms == b->delay_ms && a->grace_ms == b->grace_ms &&
           a->interval_ms == b->interval_ms && a->repeating == b->repeating;
}

static struct activity *find_activity(const struct service_activities *owner, const char *name)
{
    struct activity *a = owner != NULL ? owner->first : NULL;

    while (a != NULL && strcmp(a->name, name) != 0) {
        a = a->next;
    }
    return a;
}

static int add_activity(struct runtime *rt, struct service_activities *owner, const char *name,
                        const struct activity_criteria *criteria)
{
    size_t size = strlen(name) + 1;
    struct activity *a;

    if (owner->count >= OWNER_ACTIVITIES_MAX ||
        (owner->user->uid != 0 && owner->user->count >= USER_ACTIVITIES_MAX)) {
        return ENOSPC;
    }
    a = rt->mem.alloc(rt->mem.ctx, sizeof(*a) + size);
    if (a == NULL) {
        return ENOMEM;
    }
    memset(a, 0, sizeof(*a));
    memcpy(a->name, name, size);
    a->owner = owner;
    a->claimed = true;
    a->criteria = *criteria;
    a->next = owner->first;
    a->link = &owner->first;
    if (a->next != NULL) {
        a->next->link = &a->next;
    }
    owner->first = a;
    owner->count++;
    owner->user->count++;
    a->base_ms = continuous(rt);
    schedule(rt, a, a->base_ms + criteria->delay_ms);
    return 0;
}

int activity_set(struct runtime *rt, const struct activity_caller *caller, const char *name,
                 const struct activity_criteria *criteria)
{
    struct service_activities *owner;
    struct activity *a;
    int error = 0;

    if (!name_valid(name) || (criteria != NULL && !criteria_valid(criteria))) {
        return EINVAL;
    }
    owner = find_owner(rt, caller);
    a = find_activity(owner, name);
    if (a == NULL && criteria == NULL) {
        return ENOENT;
    }
    if (a != NULL) {
        a->claimed = true;
        if (criteria != NULL && a->state != ACTIVITY_WAIT && !a->told && !criteria->repeating) {
            /* Its own handler wants it once more. */
            a->criteria = *criteria;
            a->base_ms = continuous(rt);
            a->renewed = true;
        }
        /* A job says the same again each time it is started. */
        if (criteria != NULL && !criteria_equal(&a->criteria, criteria)) {
            a->criteria = *criteria;
            a->base_ms = continuous(rt);
            if (a->state == ACTIVITY_WAIT) {
                schedule(rt, a, a->base_ms + criteria->delay_ms);
            }
            else {
                a->renewed = true;
            }
        }
        deliver(rt, owner);
        return 0;
    }
    if (owner == NULL) {
        error = make_owner(rt, caller, &owner);
        if (error != 0) {
            return error;
        }
    }
    error = add_activity(rt, owner, name, criteria);
    if (error != 0 && owner->count == 0) {
        drop_owner(rt, owner, ENOENT);
    }
    return error;
}

int activity_unset(struct runtime *rt, const struct activity_caller *caller, const char *name)
{
    struct activity *a = find_activity(find_owner(rt, caller), name);

    if (a == NULL) {
        return ENOENT;
    }
    remove_activity(rt, a);
    return 0;
}

static void finish(struct runtime *rt, struct activity *a)
{
    uint64_t now_ms = continuous(rt);

    if (a->renewed) {
        a->renewed = false;
        /* It may have been due while the old one ran. */
        schedule(rt, a, a->base_ms + a->criteria.delay_ms);
    }
    else if (a->criteria.repeating) {
        schedule(rt, a, next_due(a, now_ms));
    }
    else {
        remove_activity(rt, a);
    }
}

int activity_report(struct runtime *rt, const struct activity_caller *caller, const char *name,
                    enum activity_state state)
{
    struct activity *a = find_activity(find_owner(rt, caller), name);

    if (a == NULL) {
        return ENOENT;
    }
    /*
     * Before the client has confirmed that it runs, this is about the run before: a report
     * that was sent again because its answer was lost.
     */
    if (a->state == ACTIVITY_WAIT || (a->told && state != ACTIVITY_RUN)) {
        return EINVAL;
    }
    switch (state) {
    case ACTIVITY_RUN:
        /* The answer arrived. */
        if (a->state != ACTIVITY_RUN) {
            return EINVAL;
        }
        a->told = false;
        return 0;
    case ACTIVITY_CONTINUE:
        a->state = ACTIVITY_CONTINUE;
        return 0;
    case ACTIVITY_DEFER:
        defer(rt, a);
        return 0;
    case ACTIVITY_DONE:
        finish(rt, a);
        return 0;
    case ACTIVITY_CHECK_IN:
    case ACTIVITY_WAIT:
        break;
    }
    return EINVAL;
}

int activity_get(struct runtime *rt, const struct activity_caller *caller, const char *name,
                 struct activity_criteria *criteria, enum activity_state *state)
{
    const struct activity *a = find_activity(find_owner(rt, caller), name);

    if (a == NULL) {
        return ENOENT;
    }
    *criteria = a->criteria;
    *state = a->state;
    return 0;
}

int activity_wait(struct runtime *rt, const struct activity_caller *caller,
                  struct activity_waiter *waiter)
{
    struct service_activities *owner = find_owner(rt, caller);

    if (owner == NULL) {
        return ENOENT;
    }
    if (owner->waiter != NULL) {
        return EBUSY;
    }
    waiter->pid = caller->pid;
    owner->waiter = waiter;
    deliver(rt, owner);
    return 0;
}

/* ---- what the others tell ---- */

void activity_timer(struct runtime *rt, struct timer *timer, uint64_t now_ms)
{
    if (rt->shutting_down || rt->activities == NULL) {
        return;
    }
    if (timer == &rt->activities->timer) {
        sweep(rt);
    }
    else {
        start_job(rt, (void *)((char *)timer - offsetof(struct service_activities, start)), now_ms);
    }
}

void activity_clock_changed(struct runtime *rt)
{
    if (rt->activities != NULL) {
        arm_engine(rt);
    }
}

static void process_ended(struct runtime *rt, struct service_activities *owner)
{
    end_waiter(owner, ECANCELED);
    for (struct activity *a = owner->first; a != NULL; a = a->next) {
        if (a->state != ACTIVITY_WAIT) {
            make_ready(rt, a);
            a->renewed = false;
        }
        else if (a->ready && !a->claimed && owner->started_for) {
            /* The job does not know it any more, perhaps: the next try is not at once. */
            defer(rt, a);
        }
        a->claimed = false;
    }
}

void activity_service_changed(struct runtime *rt, struct service *svc)
{
    struct service_activities *owner = svc->activities;
    pid_t pid = svc->pid > 0 ? svc->pid : 0;

    if (owner == NULL) {
        return;
    }
    if (pid != owner->pid || svc->starts != owner->starts) {
        if (owner->pid != 0) {
            process_ended(rt, owner);
        }
        owner->pid = pid;
        owner->starts = svc->starts;
        owner->started_for = pid != 0 && owner->ready != 0;
    }
    want_start(rt, owner);
}

void activity_service_gone(struct runtime *rt, struct service *svc)
{
    if (svc->activities != NULL) {
        remove_owner(rt, svc->activities);
    }
}

void activity_process_gone(struct runtime *rt, pid_t pid)
{
    struct service_activities *owner =
        rt->activities != NULL ? MAP_ENTRY(map_first(&rt->activities->processes, (uint64_t)pid),
                                           struct service_activities, by_pid)
                               : NULL;

    if (owner != NULL) {
        remove_owner(rt, owner);
    }
}

bool activity_watches(const struct runtime *rt, pid_t pid)
{
    return rt->activities != NULL && map_first(&rt->activities->processes, (uint64_t)pid) != NULL;
}

void activity_free(struct runtime *rt)
{
    while (rt->activities != NULL) {
        struct map_node *node = map_any(&rt->activities->processes);

        if (node == NULL) {
            /* Those of services go with the services. */
            return;
        }
        remove_owner(rt, MAP_ENTRY(node, struct service_activities, by_pid));
    }
}
