/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * What happens outside is only noted here: a service gets on the list of those that
 * changed, and demand_turn sends the events. So conditions that become true together are
 * one start, and nothing is sent within a callback of watch.c or an event of a service.
 */

#include "demand.h"
#include "hash.h"

#include "manage.h"
#include "platform.h"

#include <errno.h>
#include <string.h>

#define DEMAND_TURN_BUDGET 64
#define LIST_MAX 512u /* entries of one key */
#define ZONE_FILE "/etc/localtime"
#define CALENDAR_LOOK_MS (60u * 60u * 1000u)
#define CLOCK_CORRECTION_MS (60 * 60 * 1000)
#define ZONE_RETRY_MS 1000u

/* ---- the property list ---- */

static bool bool_of(struct log *log, const struct plist *value, const char *label, const char *key,
                    bool *out)
{
    if (value->type != PLIST_BOOL) {
        log_message(log, LOG_NOTE, "%s: %s: key is not a boolean; ignored", label, key);
        return false;
    }
    *out = value->u.boolean;
    return true;
}

static char *copy_text(const struct alloc *mem, const char *text)
{
    size_t size = strlen(text) + 1;
    char *copy = mem->alloc(mem->ctx, size);

    if (copy != NULL) {
        memcpy(copy, text, size);
    }
    return copy;
}

static bool path_valid(const char *path)
{
    return path[0] == '/' && strlen(path) < WATCH_PATH_MAX;
}

/* One line for a key, however many entries are wrong: a user cannot use up the log. */
static void note_refused(struct log *log, const char *label, const char *key, size_t refused,
                         const char *why)
{
    if (refused != 0) {
        log_message(log, LOG_NOTE, "%s: %s: %zu entries ignored: %s", label, key, refused, why);
    }
}

static int parse_paths(const struct alloc *mem, struct log *log, const char *label, const char *key,
                       const struct plist *value, char ***paths, size_t *count)
{
    size_t entries;
    size_t refused = 0;

    if (value->type != PLIST_ARRAY) {
        log_message(log, LOG_NOTE, "%s: %s: key is not an array; ignored", label, key);
        return 0;
    }
    entries = value->u.array.count;
    if (entries == 0) {
        return 0;
    }
    *paths = mem->alloc(mem->ctx, (entries < LIST_MAX ? entries : LIST_MAX) * sizeof(**paths));
    if (*paths == NULL) {
        return ENOMEM;
    }
    for (size_t i = 0; i < entries; i++) {
        const struct plist *item = value->u.array.items[i];

        if (item->type != PLIST_STRING || strlen(item->u.string.bytes) != item->u.string.len ||
            !path_valid(item->u.string.bytes)) {
            refused++;
            continue;
        }
        if (*count == LIST_MAX) {
            log_message(log, LOG_NOTE, "%s: %s: more than %u paths; the rest is ignored", label,
                        key, LIST_MAX);
            break;
        }
        (*paths)[*count] = copy_text(mem, item->u.string.bytes);
        if ((*paths)[*count] == NULL) {
            return ENOMEM;
        }
        ++*count;
    }
    note_refused(log, label, key, refused, "not an absolute path of at most 1023 bytes");
    return 0;
}

/* PathState and OtherJobEnabled: a dictionary of booleans. */
static int parse_conditions(const struct alloc *mem, struct log *log, const char *label,
                            const char *key, bool (*valid)(const char *name), const char *what,
                            const struct plist *value, struct condition_def **conditions,
                            size_t *count)
{
    size_t entries;
    size_t refused = 0;

    if (value->type != PLIST_DICT) {
        log_message(log, LOG_NOTE, "%s: KeepAlive %s: not a dictionary; ignored", label, key);
        return 0;
    }
    entries = value->u.dict.count;
    if (entries == 0) {
        return 0;
    }
    *conditions =
        mem->alloc(mem->ctx, (entries < LIST_MAX ? entries : LIST_MAX) * sizeof(**conditions));
    if (*conditions == NULL) {
        return ENOMEM;
    }
    for (size_t i = 0; i < entries; i++) {
        const struct plist *item = value->u.dict.values[i];
        struct condition_def *condition = &(*conditions)[*count];

        if (item->type != PLIST_BOOL || !valid(value->u.dict.keys[i])) {
            refused++;
            continue;
        }
        if (*count == LIST_MAX) {
            log_message(log, LOG_NOTE,
                        "%s: KeepAlive %s: more than %u entries; the rest is "
                        "ignored",
                        label, key, LIST_MAX);
            break;
        }
        condition->name = copy_text(mem, value->u.dict.keys[i]);
        if (condition->name == NULL) {
            return ENOMEM;
        }
        condition->value = item->u.boolean;
        ++*count;
    }
    note_refused(log, label, key, refused, what);
    return 0;
}

static int parse_keep_alive(const struct alloc *mem, struct log *log, const struct plist *value,
                            struct definition *def, struct demand_def *demand)
{
    const char *label = def->label;
    int error = 0;

    if (value->type != PLIST_DICT) {
        (void)bool_of(log, value, label, "KeepAlive", &def->keep_alive);
        return 0;
    }
    for (size_t i = 0; i < value->u.dict.count && error == 0; i++) {
        const char *key = value->u.dict.keys[i];
        const struct plist *item = value->u.dict.values[i];

        if (strcmp(key, "SuccessfulExit") == 0) {
            def->keep_alive_after_exit =
                bool_of(log, item, label, key, &def->keep_alive_after_success);
        }
        else if (strcmp(key, "Crashed") == 0) {
            def->keep_alive_crash_set = bool_of(log, item, label, key, &def->keep_alive_crash);
        }
        else if (strcmp(key, "AfterInitialDemand") == 0) {
            (void)bool_of(log, item, label, key, &demand->after_initial_demand);
        }
        else if (strcmp(key, "PathState") == 0) {
            error = parse_conditions(mem, log, label, key, path_valid,
                                     "not an absolute path of at most 1023 bytes with a boolean",
                                     item, &demand->path_states, &demand->npath_states);
        }
        else if (strcmp(key, "OtherJobEnabled") == 0) {
            error = parse_conditions(mem, log, label, key, target_label_valid,
                                     "not a label with a boolean", item, &demand->other_jobs,
                                     &demand->nother_jobs);
        }
        else {
            log_message(log, LOG_NOTE, "%s: KeepAlive %s: not supported; ignored", label, key);
        }
    }
    /* There is no exit to look at before it ran once, unless it has to wait for a demand. */
    if (def->keep_alive_after_exit && !demand->after_initial_demand) {
        def->run_at_load = true;
    }
    return error;
}

static void parse_interval(struct log *log, const char *label, const struct plist *value,
                           struct demand_def *demand)
{
    if (value->type != PLIST_INTEGER) {
        log_message(log, LOG_NOTE, "%s: StartInterval: key is not an integer; ignored", label);
    }
    else if (value->u.integer <= 0 || (uint64_t)value->u.integer > MAX_SECONDS) {
        log_message(log, LOG_NOTE, "%s: StartInterval: value out of range; ignored", label);
    }
    else {
        demand->interval_ms = (uint64_t)value->u.integer * 1000u;
    }
}

/* What the pointers of a definition lead to. */
static void release_lists(const struct alloc *mem, struct demand_def *def)
{
    for (size_t i = 0; i < def->nwatch_paths; i++) {
        mem->free(mem->ctx, def->watch_paths[i]);
    }
    for (size_t i = 0; i < def->nqueue_directories; i++) {
        mem->free(mem->ctx, def->queue_directories[i]);
    }
    for (size_t i = 0; i < def->npath_states; i++) {
        mem->free(mem->ctx, def->path_states[i].name);
    }
    for (size_t i = 0; i < def->nother_jobs; i++) {
        mem->free(mem->ctx, def->other_jobs[i].name);
    }
    mem->free(mem->ctx, def->watch_paths);
    mem->free(mem->ctx, def->queue_directories);
    mem->free(mem->ctx, def->path_states);
    mem->free(mem->ctx, def->other_jobs);
    mem->free(mem->ctx, def->calendar);
    sockets_defs_free(mem, def->sockets, def->nsockets);
}

static bool starts_nothing(const struct demand_def *def)
{
    return def->interval_ms == 0 && def->ncalendar == 0 && def->nwatch_paths == 0 &&
           def->nqueue_directories == 0 && !def->start_on_mount && def->npath_states == 0 &&
           def->nother_jobs == 0 && def->nsockets == 0;
}

int demand_parse(const struct platform *platform, struct log *log, enum domain_kind kind,
                 const struct plist *plist, struct definition *def)
{
    static const char *const unsupported[] = {"LaunchEvents", "inetdCompatibility",
                                              "EnablePressuredExit"};
    const struct alloc mem = platform_alloc(platform);
    const char *label = def->label;
    const struct plist *value;
    struct demand_def demand;
    int error = 0;

    memset(&demand, 0, sizeof(demand));
    for (size_t i = 0; i < sizeof(unsupported) / sizeof(unsupported[0]); i++) {
        if (plist_dict_get(plist, unsupported[i]) != NULL) {
            log_message(log, LOG_NOTE, "%s: %s: not supported; ignored", label, unsupported[i]);
        }
    }
    value = plist_dict_get(plist, "KeepAlive");
    if (value != NULL) {
        error = parse_keep_alive(&mem, log, value, def, &demand);
    }
    value = plist_dict_get(plist, "StartInterval");
    if (value != NULL) {
        parse_interval(log, label, value, &demand);
    }
    value = plist_dict_get(plist, "StartOnMount");
    if (value != NULL) {
        (void)bool_of(log, value, label, "StartOnMount", &demand.start_on_mount);
    }
    value = plist_dict_get(plist, "StartCalendarInterval");
    if (error == 0 && value != NULL) {
        error = calendar_parse(&mem, log, label, value, &demand.calendar, &demand.ncalendar);
    }
    value = plist_dict_get(plist, "WatchPaths");
    if (error == 0 && value != NULL) {
        error = parse_paths(&mem, log, label, "WatchPaths", value, &demand.watch_paths,
                            &demand.nwatch_paths);
    }
    value = plist_dict_get(plist, "QueueDirectories");
    if (error == 0 && value != NULL) {
        error = parse_paths(&mem, log, label, "QueueDirectories", value, &demand.queue_directories,
                            &demand.nqueue_directories);
    }
    value = plist_dict_get(plist, "Sockets");
    if (error == 0 && value != NULL) {
        error = sockets_parse(&mem, log, label, kind == DOMAIN_SYSTEM, value, &demand.sockets,
                              &demand.nsockets);
    }
    if (error == 0 && !starts_nothing(&demand)) {
        def->demand = mem.alloc(mem.ctx, sizeof(*def->demand));
        if (def->demand != NULL) {
            *def->demand = demand;
            return 0;
        }
        error = ENOMEM;
    }
    release_lists(&mem, &demand);
    return error;
}

void demand_def_free(const struct alloc *mem, struct demand_def *def)
{
    if (def != NULL) {
        release_lists(mem, def);
        mem->free(mem->ctx, def);
    }
}

/* ---- the engine ---- */

/* What happened since the service was started last, or looked at. */
enum moment {
    MOMENT_PATH = 1u << 0, /* a path changed, or something was mounted */
    MOMENT_TIME = 1u << 1, /* of the calendar */
    MOMENT_INTERVAL = 1u << 2,
};

struct demand_clock {
    struct timer timer; /* first: demand_timer knows the clock by it */
    enum clock_kind {
        CLOCK_INTERVAL,
        CLOCK_CALENDAR,
        CLOCK_WAKE, /* wakes the loop, which then calls demand_turn */
        CLOCK_ZONE, /* asks for the zone again */
    } kind;
    struct demand *demand;
};

struct demand_link {
    struct demand_link *next;
    struct demand_link **link; /* NULL: in no list */
    struct demand *demand;
};

struct demand_path {
    struct watch watch;
    struct demand *demand;
    bool value;  /* of a PathState; true for a queue */
    bool is;     /* what the watcher said last is what value wants */
    bool unsure; /* the job has ended since: that was said of the time before */
    bool counts; /* it is one of the conditions that are true */
};

struct other_job {
    struct other_job *next; /* of the same label */
    struct other_job **link;
    struct named_job *job;
    struct demand *demand;
    bool value;
    bool counts;
};

/* A label that somebody's OtherJobEnabled names, whether there is such a job or not. */
struct named_job {
    struct map_node by_name;
    uint64_t scope;
    bool enabled;
    struct other_job *first;
    char label[];
};

struct demand {
    struct service *svc;
    const struct demand_def *def;
    struct demand_link changed; /* waits for demand_turn */
    struct demand_link timed;   /* has an interval or calendar times */
    struct demand_link mounts;
    unsigned moments;
    unsigned early;  /* those that the process being set up will see */
    bool ran;        /* it had a process when it was looked at */
    uint64_t starts; /* of the service, when it was looked at */

    struct demand_clock interval;
    uint64_t grid_ms; /* the load, and the next firing, on the continuous clock */
    uint64_t firing_ms;

    struct demand_clock calendar;
    bool in_calendar;
    bool due_known;
    int64_t due;   /* the next calendar time, in seconds since 1970 */
    int64_t since; /* the load: before the zone is known nothing is due */
    int64_t done;  /* when the last one that was due was handled */

    /* How many of each are true. */
    size_t queues;
    size_t paths;
    size_t jobs;

    struct demand_path *watched;
    size_t nwatched;
    size_t unseen; /* of them: the watcher has not said yet what they are */
    struct other_job *others;
    size_t nothers;
};

struct demand_engine {
    size_t services;
    struct demand_link *changed; /* in the order they came */
    struct demand_link **changed_end;
    struct demand_link *timed;
    struct demand_link *mounts;
    struct demand_clock wake;
    struct map names; /* struct named_job */

    size_t calendars;
    struct watch zone_watch;
    struct demand_clock zone_retry;
    struct zone *zone; /* NULL is UTC */
    bool zone_known;
    int64_t ahead_ms; /* the most that the wall clock was ahead of the continuous one */
};

size_t demand_def_bytes(const struct demand_def *def)
{
    size_t bytes;

    if (def == NULL) {
        return 0;
    }
    bytes = sizeof(*def) + sizeof(struct demand) + def->ncalendar * sizeof(*def->calendar) +
            (def->nwatch_paths + def->nqueue_directories) *
                (sizeof(char *) + sizeof(struct demand_path)) +
            def->npath_states * (sizeof(*def->path_states) + sizeof(struct demand_path)) +
            def->nother_jobs *
                (sizeof(*def->other_jobs) + sizeof(struct other_job) + sizeof(struct named_job)) +
            def->nsockets * sizeof(*def->sockets);
    for (size_t i = 0; i < def->nwatch_paths; i++) {
        bytes += strlen(def->watch_paths[i]) + 1;
    }
    for (size_t i = 0; i < def->nqueue_directories; i++) {
        bytes += strlen(def->queue_directories[i]) + 1;
    }
    for (size_t i = 0; i < def->npath_states; i++) {
        bytes += strlen(def->path_states[i].name) + 1;
    }
    for (size_t i = 0; i < def->nother_jobs; i++) {
        /* The label is there twice: a struct named_job has its own. */
        bytes += 2 * (strlen(def->other_jobs[i].name) + 1);
    }
    for (size_t i = 0; i < def->nsockets; i++) {
        const struct socket_def *socket = &def->sockets[i];

        bytes += socket->name != NULL ? strlen(socket->name) + 1 : 0;
        bytes += socket->node != NULL ? strlen(socket->node) + 1 : 0;
        bytes += socket->service != NULL ? strlen(socket->service) + 1 : 0;
        bytes += socket->path != NULL ? strlen(socket->path) + 1 : 0;
    }
    return bytes;
}

static void list_add(struct demand_link **list, struct demand_link *link)
{
    link->next = *list;
    link->link = list;
    if (link->next != NULL) {
        link->next->link = &link->next;
    }
    *list = link;
}

static void list_remove(struct demand_link *link)
{
    if (link->link != NULL) {
        *link->link = link->next;
        if (link->next != NULL) {
            link->next->link = link->link;
        }
        link->link = NULL;
        link->next = NULL;
    }
}

static uint64_t uptime(const struct runtime *rt)
{
    return rt->platform->clock_monotonic_ms(rt->platform->ctx);
}

/* The heap of the runtime has 0 for no deadline. */
static void arm(struct runtime *rt, struct demand_clock *clock, uint64_t deadline_ms)
{
    clock->timer.event = TIMER_DEMAND;
    timer_arm(&rt->timers, &clock->timer, deadline_ms != 0 ? deadline_ms : 1);
}

/*
 * The service is one for the next demand_turn. That can be after the loop has slept, so
 * the timer sees to it that it does not.
 */
static void mark(struct runtime *rt, struct demand *d, unsigned moments)
{
    struct demand_engine *engine = rt->demand;

    /* A program that does not run yet sees all that happened before it does, if it comes to run. */
    if (d->svc->pid <= 0 || d->svc->set_up) {
        d->moments |= moments;
    }
    else {
        d->early |= moments;
    }
    if (d->changed.link != NULL) {
        return;
    }
    d->changed.next = NULL;
    d->changed.link = engine->changed_end;
    *engine->changed_end = &d->changed;
    engine->changed_end = &d->changed.next;
    arm(rt, &engine->wake, uptime(rt));
}

static void unmark(struct runtime *rt, struct demand *d)
{
    struct demand_engine *engine = rt->demand;

    if (d->changed.link != NULL && engine->changed_end == &d->changed.next) {
        engine->changed_end = d->changed.link;
    }
    list_remove(&d->changed);
}

/* ---- levels ---- */

/*
 * QueueDirectories is no key of KeepAlive. What AfterInitialDemand keeps back starts
 * nothing, so any start was for another reason.
 */
static bool level(const struct demand *d)
{
    return d->queues != 0 || d->paths != 0 ||
           (d->jobs != 0 && (!d->def->after_initial_demand || d->svc->starts != 0));
}

static void count_condition(struct runtime *rt, struct demand *d, size_t *number, bool *counts,
                            bool now)
{
    if (*counts != now) {
        *counts = now;
        *number += now ? 1 : (size_t)-1;
        mark(rt, d, 0);
    }
}

static void path_changed(struct runtime *rt, struct watch *watch, const struct watch_state *state)
{
    struct demand_path *path = watch->owner;
    struct demand *d = path->demand;

    switch (watch->kind) {
    case WATCH_CHANGE:
        if (!state->first) {
            mark(rt, d, MOMENT_PATH);
        }
        break;
    case WATCH_NOT_EMPTY:
    case WATCH_EXISTS:
        path->is = state->holds == path->value;
        if (state->fresh) {
            path->unsure = false;
        }
        count_condition(rt, d, watch->kind == WATCH_EXISTS ? &d->paths : &d->queues, &path->counts,
                        path->is && !path->unsure);
        break;
    case WATCH_CONTENT:
        break;
    }
    if (state->first && --d->unseen == 0) {
        manage_service_ready(rt, d->svc);
    }
}

/*
 * The job has ended. It may have emptied its queue or made its path a moment ago, and the watcher
 * is another process: what it said last can be older than that. Until it has looked again, a
 * path is no reason to start the job.
 */
static void ask_paths(struct runtime *rt, struct demand *d)
{
    for (size_t i = 0; i < d->nwatched; i++) {
        struct demand_path *path = &d->watched[i];
        enum watch_kind kind = path->watch.kind;

        if (kind == WATCH_EXISTS || kind == WATCH_NOT_EMPTY) {
            path->unsure = true;
            count_condition(rt, d, kind == WATCH_EXISTS ? &d->paths : &d->queues, &path->counts,
                            false);
            watch_look(rt, &path->watch);
        }
    }
}

bool demand_ready(const struct service *svc)
{
    return svc->conditions == NULL || svc->conditions->unseen == 0;
}

static struct named_job *find_named(const struct demand_engine *engine, uint64_t scope,
                                    const char *label)
{
    struct map_node *node = map_first(&engine->names, hash_string(scope, label));

    while (node != NULL) {
        struct named_job *job = MAP_ENTRY(node, struct named_job, by_name);

        if (job->scope == scope && strcmp(job->label, label) == 0) {
            return job;
        }
        node = map_next(node);
    }
    return NULL;
}

static bool job_enabled(const struct service *svc)
{
    return svc != NULL && svc->id != 0 && !svc->remove_requested && !service_disabled(svc);
}

/* A job that may have been loaded, enabled or disabled, or is about to go. */
static void job_changed(struct runtime *rt, const struct service *svc, bool gone)
{
    struct demand_engine *engine = rt->demand;
    struct named_job *job;
    bool enabled = !gone && job_enabled(svc);

    if (engine == NULL || engine->names.count == 0) {
        return;
    }
    job = find_named(engine, svc->domain->scope, svc->def.label);
    if (job == NULL || job->enabled == enabled) {
        return;
    }
    job->enabled = enabled;
    for (struct other_job *other = job->first; other != NULL; other = other->next) {
        count_condition(rt, other->demand, &other->demand->jobs, &other->counts,
                        enabled == other->value);
    }
}

static int name_job(struct runtime *rt, struct demand *d, const struct condition_def *def)
{
    struct demand_engine *engine = rt->demand;
    struct domain *domain = d->svc->domain;
    struct named_job *job = find_named(engine, domain->scope, def->name);
    struct other_job *other = &d->others[d->nothers];

    if (job == NULL) {
        size_t size = strlen(def->name) + 1;

        job = rt->mem.alloc(rt->mem.ctx, sizeof(*job) + size);
        if (job == NULL) {
            return ENOMEM;
        }
        memset(job, 0, sizeof(*job));
        job->scope = domain->scope;
        memcpy(job->label, def->name, size);
        job->enabled = job_enabled(domain_find(domain, def->name));
        map_insert(&engine->names, &rt->mem, &job->by_name, hash_string(domain->scope, def->name));
    }
    d->nothers++;
    other->job = job;
    other->demand = d;
    other->value = def->value;
    other->next = job->first;
    other->link = &job->first;
    if (other->next != NULL) {
        other->next->link = &other->next;
    }
    job->first = other;
    count_condition(rt, d, &d->jobs, &other->counts, job->enabled == other->value);
    return 0;
}

static void forget_job(struct runtime *rt, struct other_job *other)
{
    struct named_job *job = other->job;

    *other->link = other->next;
    if (other->next != NULL) {
        other->next->link = other->link;
    }
    if (job->first == NULL) {
        map_remove(&rt->demand->names, &job->by_name);
        rt->mem.free(rt->mem.ctx, job);
    }
}

/* ---- StartInterval ---- */

/* The first firing after a moment of the continuous clock, or at it. */
static uint64_t firing_after(const struct demand *d, uint64_t moment_ms, bool or_at)
{
    uint64_t period_ms = d->def->interval_ms;
    uint64_t passed_ms = moment_ms - d->grid_ms;
    uint64_t firings = passed_ms / period_ms;

    if (!or_at || passed_ms % period_ms != 0) {
        firings++;
    }
    return d->grid_ms + firings * period_ms;
}

static void interval_arm(struct runtime *rt, struct demand *d)
{
    arm(rt, &d->interval, d->firing_ms - rt->asleep_ms);
}

static void interval_due(struct runtime *rt, struct demand *d, uint64_t now_ms)
{
    /* launchd.plist(5): missed while the job runs. */
    if (d->svc->pid <= 0) {
        mark(rt, d, MOMENT_INTERVAL);
    }
    d->firing_ms = firing_after(d, now_ms + rt->asleep_ms, false);
    interval_arm(rt, d);
}

static void interval_slept(struct runtime *rt, struct demand *d, uint64_t now_ms)
{
    uint64_t firing_ms;

    if (d->interval.timer.deadline_ms <= now_ms) {
        return; /* it was due before the sleep, and its turn comes */
    }
    firing_ms = firing_after(d, now_ms + rt->asleep_ms, true);
    if (firing_ms > d->firing_ms) {
        d->firing_ms = firing_ms;
    }
    interval_arm(rt, d);
}

/* ---- StartCalendarInterval ---- */

static uint64_t wall_ms(const struct runtime *rt)
{
    return rt->platform->clock_realtime_ms(rt->platform->ctx);
}

static int64_t wall_seconds(const struct runtime *rt)
{
    return (int64_t)(wall_ms(rt) / 1000u);
}

/* How far the wall clock is ahead: another number after somebody set it, but not after sleep. */
static int64_t wall_ahead_ms(const struct runtime *rt)
{
    const struct platform *p = rt->platform;
    uint64_t continuous =
        p->clock_continuous_ms != NULL ? p->clock_continuous_ms(p->ctx) : uptime(rt);

    return (int64_t)(wall_ms(rt) - continuous);
}

static void calendar_arm(struct runtime *rt, struct demand *d)
{
    uint64_t wall = wall_ms(rt);
    uint64_t due_ms = (uint64_t)d->due * 1000u;
    uint64_t left_ms = due_ms > wall ? due_ms - wall : 0;

    if (!d->due_known) {
        timer_disarm(&rt->timers, &d->calendar.timer);
        return;
    }
    arm(rt, &d->calendar, uptime(rt) + (left_ms < CALENDAR_LOOK_MS ? left_ms : CALENDAR_LOOK_MS));
}

static void calendar_next_after(struct runtime *rt, struct demand *d, int64_t after)
{
    d->due_known = calendar_next(d->def->calendar, d->def->ncalendar, rt->demand->zone,
                                 after > d->done ? after : d->done, &d->due);
}

/* Whether the time has come; however many have, they are one start. */
static void calendar_look(struct runtime *rt, struct demand *d)
{
    int64_t now = wall_seconds(rt);

    if (d->due_known && now >= d->due) {
        mark(rt, d, MOMENT_TIME);
        d->done = now;
        calendar_next_after(rt, d, now);
    }
    calendar_arm(rt, d);
}

/* The clock or the zone is another one. */
static void calendar_again(struct runtime *rt, struct demand *d)
{
    int64_t now = wall_seconds(rt);

    if (d->due_known && now >= d->due) {
        mark(rt, d, MOMENT_TIME);
        d->done = now;
    }
    calendar_next_after(rt, d, now);
    calendar_arm(rt, d);
}

static void calendars_clock_changed(struct runtime *rt)
{
    struct demand_engine *engine = rt->demand;
    int64_t ahead_ms = wall_ahead_ms(rt);
    bool set_back = engine->ahead_ms - ahead_ms > CLOCK_CORRECTION_MS;
    int64_t now = wall_seconds(rt);

    if (set_back || ahead_ms > engine->ahead_ms) {
        engine->ahead_ms = ahead_ms;
    }
    for (struct demand_link *link = engine->timed; link != NULL; link = link->next) {
        struct demand *d = link->demand;

        if (!d->in_calendar) {
            continue;
        }
        if (set_back) {
            d->done = INT64_MIN;
        }
        if (d->since > now) {
            d->since = now;
        }
        if (engine->zone_known) {
            calendar_again(rt, d);
        }
    }
}

static void zone_changed(struct runtime *rt, struct watch *watch, const struct watch_state *state)
{
    struct demand_engine *engine = rt->demand;
    bool known = engine->zone_known;
    struct zone *zone = NULL;
    const char *why = "there is no file";

    (void)watch;
    if (state->bytes != NULL) {
        zone = zone_parse(&rt->mem, state->bytes, state->length, &why);
        if (zone == NULL && why == plist_no_memory) {
            /* The same bytes come only to a new watch. Until then the old rules hold. */
            log_message(&rt->log, LOG_ERROR, ZONE_FILE ": out of memory; read again soon");
            arm(rt, &engine->zone_retry, uptime(rt) + ZONE_RETRY_MS);
            return;
        }
    }
    if (zone == NULL) {
        log_message(&rt->log, LOG_NOTE, ZONE_FILE ": %s; local time is UTC", why);
    }
    timer_disarm(&rt->timers, &engine->zone_retry.timer);
    zone_free(&rt->mem, engine->zone);
    engine->zone = zone;
    engine->zone_known = true;
    for (struct demand_link *link = engine->timed; link != NULL; link = link->next) {
        struct demand *d = link->demand;

        if (!d->in_calendar) {
            continue;
        }
        if (known) {
            calendar_again(rt, d);
        }
        else {
            calendar_next_after(rt, d, d->since);
            calendar_look(rt, d);
        }
    }
}

static int zone_ask(struct runtime *rt)
{
    return watch_add(rt, &rt->demand->zone_watch, 0, WATCH_CONTENT, ZONE_FILE, zone_changed, NULL);
}

static void zone_ask_again(struct runtime *rt)
{
    struct demand_engine *engine = rt->demand;

    watch_remove(rt, &engine->zone_watch);
    if (zone_ask(rt) != 0) {
        arm(rt, &engine->zone_retry, uptime(rt) + ZONE_RETRY_MS);
    }
}

static int calendar_add(struct runtime *rt, struct demand *d)
{
    struct demand_engine *engine = rt->demand;

    if (engine->calendars == 0) {
        int error = zone_ask(rt);

        if (error != 0) {
            return error;
        }
        engine->ahead_ms = wall_ahead_ms(rt);
    }
    engine->calendars++;
    d->in_calendar = true;
    d->since = wall_seconds(rt);
    d->done = INT64_MIN;
    if (engine->zone_known) {
        calendar_next_after(rt, d, d->since);
        calendar_arm(rt, d);
    }
    return 0;
}

static void calendar_drop(struct runtime *rt, struct demand *d)
{
    struct demand_engine *engine = rt->demand;

    timer_disarm(&rt->timers, &d->calendar.timer);
    if (d->in_calendar && --engine->calendars == 0) {
        watch_remove(rt, &engine->zone_watch);
        timer_disarm(&rt->timers, &engine->zone_retry.timer);
        zone_free(&rt->mem, engine->zone);
        engine->zone = NULL;
        engine->zone_known = false;
    }
}

/* ---- loading ---- */

static void *alloc_zeroed(const struct alloc *mem, size_t size)
{
    void *object = mem->alloc(mem->ctx, size);

    if (object != NULL) {
        memset(object, 0, size);
    }
    return object;
}

static bool engine_start(struct runtime *rt)
{
    struct demand_engine *engine = rt->demand;

    if (engine == NULL) {
        engine = alloc_zeroed(&rt->mem, sizeof(*engine));
        if (engine == NULL) {
            return false;
        }
        engine->changed_end = &engine->changed;
        engine->wake.kind = CLOCK_WAKE;
        engine->zone_retry.kind = CLOCK_ZONE;
        rt->demand = engine;
    }
    return true;
}

/* Takes back all that was added, which may be only a part. */
static void drop(struct runtime *rt, struct demand *d)
{
    struct demand_engine *engine = rt->demand;

    for (size_t i = 0; i < d->nwatched; i++) {
        watch_remove(rt, &d->watched[i].watch);
    }
    for (size_t i = 0; i < d->nothers; i++) {
        forget_job(rt, &d->others[i]);
    }
    timer_disarm(&rt->timers, &d->interval.timer);
    calendar_drop(rt, d);
    unmark(rt, d);
    list_remove(&d->timed);
    if (d->mounts.link != NULL) {
        list_remove(&d->mounts);
        if (engine->mounts == NULL) {
            runtime_watch_mounts(rt, false);
        }
    }
    rt->mem.free(rt->mem.ctx, d->watched);
    rt->mem.free(rt->mem.ctx, d->others);
    rt->mem.free(rt->mem.ctx, d);
    engine->services--;
}

static void engine_stop(struct runtime *rt)
{
    if (rt->demand != NULL && rt->demand->services == 0) {
        demand_free(rt);
    }
}

static int add_path(struct runtime *rt, struct demand *d, enum watch_kind kind, const char *path,
                    bool value)
{
    /* The domain's owner, whatever UserName says: that is who wrote the property list. */
    uid_t uid = d->svc->domain->kind == DOMAIN_SYSTEM ? 0 : d->svc->domain->owner.uid;
    struct demand_path *watched = &d->watched[d->nwatched];
    int error;

    watched->demand = d;
    watched->value = value;
    error = watch_add(rt, &watched->watch, uid, kind, path, path_changed, watched);
    if (error == 0) {
        d->nwatched++;
        d->unseen++;
    }
    return error;
}

static int add_paths(struct runtime *rt, struct demand *d)
{
    const struct demand_def *def = d->def;
    size_t count = def->nwatch_paths + def->nqueue_directories + def->npath_states;
    int error = 0;

    if (count == 0) {
        return 0;
    }
    d->watched = alloc_zeroed(&rt->mem, count * sizeof(*d->watched));
    if (d->watched == NULL) {
        return ENOMEM;
    }
    for (size_t i = 0; i < def->nwatch_paths && error == 0; i++) {
        error = add_path(rt, d, WATCH_CHANGE, def->watch_paths[i], false);
    }
    for (size_t i = 0; i < def->nqueue_directories && error == 0; i++) {
        error = add_path(rt, d, WATCH_NOT_EMPTY, def->queue_directories[i], true);
    }
    for (size_t i = 0; i < def->npath_states && error == 0; i++) {
        error = add_path(rt, d, WATCH_EXISTS, def->path_states[i].name, def->path_states[i].value);
    }
    return error;
}

static int add_jobs(struct runtime *rt, struct demand *d)
{
    const struct demand_def *def = d->def;
    int error = 0;

    if (def->nother_jobs == 0) {
        return 0;
    }
    d->others = alloc_zeroed(&rt->mem, def->nother_jobs * sizeof(*d->others));
    if (d->others == NULL) {
        return ENOMEM;
    }
    for (size_t i = 0; i < def->nother_jobs && error == 0; i++) {
        error = name_job(rt, d, &def->other_jobs[i]);
    }
    return error;
}

static void add_clocks(struct runtime *rt, struct demand *d)
{
    struct demand_engine *engine = rt->demand;

    if (d->def->interval_ms != 0) {
        d->grid_ms = uptime(rt) + rt->asleep_ms;
        d->firing_ms = d->grid_ms + d->def->interval_ms;
        interval_arm(rt, d);
    }
    if (d->def->interval_ms != 0 || d->in_calendar) {
        list_add(&engine->timed, &d->timed);
    }
    if (d->def->start_on_mount) {
        if (engine->mounts == NULL) {
            runtime_watch_mounts(rt, true);
        }
        list_add(&engine->mounts, &d->mounts);
    }
}

int demand_load(struct runtime *rt, struct service *svc, const char **why)
{
    const struct demand_def *def = svc->def.demand;
    struct demand *d;
    int error;

    if (def == NULL) {
        job_changed(rt, svc, false);
        return 0;
    }
    if (!engine_start(rt)) {
        *why = "out of memory";
        return ENOMEM;
    }
    d = alloc_zeroed(&rt->mem, sizeof(*d));
    if (d == NULL) {
        engine_stop(rt);
        *why = "out of memory";
        return ENOMEM;
    }
    rt->demand->services++;
    d->svc = svc;
    d->def = def;
    d->changed.demand = d;
    d->timed.demand = d;
    d->mounts.demand = d;
    d->interval.kind = CLOCK_INTERVAL;
    d->interval.demand = d;
    d->calendar.kind = CLOCK_CALENDAR;
    d->calendar.demand = d;
    error = add_paths(rt, d);
    if (error == 0) {
        error = add_jobs(rt, d);
    }
    if (error == 0 && def->ncalendar != 0) {
        error = calendar_add(rt, d);
    }
    if (error == 0 && def->nsockets != 0) {
        error = sockets_open(rt, svc);
    }
    if (error != 0) {
        *why = error == ENOSPC ? "the jobs of the user watch too many paths" : "out of memory";
        drop(rt, d);
        engine_stop(rt);
        return error;
    }
    add_clocks(rt, d);
    svc->conditions = d;
    svc->condition_asked = def->nqueue_directories != 0 || def->npath_states != 0;
    job_changed(rt, svc, false);
    return 0;
}

void demand_unload(struct runtime *rt, struct service *svc)
{
    if (svc->id != 0) {
        job_changed(rt, svc, true);
    }
    if (svc->conditions != NULL) {
        drop(rt, svc->conditions);
        svc->conditions = NULL;
        svc->condition_asked = false;
        engine_stop(rt);
    }
}

void demand_service_changed(struct runtime *rt, struct service *svc)
{
    struct demand *d = svc->conditions;

    if (d != NULL) {
        if (d->starts != svc->starts) {
            /* This start is the one for all that happened before it. */
            d->starts = svc->starts;
            d->early = d->moments;
            d->moments = 0;
        }
        if (svc->pid <= 0 && d->early != 0) {
            /* Unless it never ran. */
            if (svc->set_up_failed) {
                mark(rt, d, d->early);
            }
            d->early = 0;
        }
        if (svc->pid > 0) {
            d->ran = true;
        }
        else if (d->ran) {
            /* It has a process no more: the question is for what the paths are after that. */
            d->ran = false;
            ask_paths(rt, d);
        }
        if (level(d) != svc->condition_holds) {
            mark(rt, d, 0);
        }
    }
    job_changed(rt, svc, false);
}

void demand_free(struct runtime *rt)
{
    struct demand_engine *engine = rt->demand;

    if (engine == NULL) {
        return;
    }
    watch_remove(rt, &engine->zone_watch);
    zone_free(&rt->mem, engine->zone);
    timer_disarm(&rt->timers, &engine->wake.timer);
    timer_disarm(&rt->timers, &engine->zone_retry.timer);
    map_free(&engine->names, &rt->mem);
    rt->mem.free(rt->mem.ctx, engine);
    rt->demand = NULL;
}

/* ---- what the loop calls ---- */

static struct service *find_service(const struct runtime *rt, uint64_t id)
{
    return MAP_ENTRY(map_first(&rt->services_by_id, id), struct service, by_id);
}

/*
 * The moment first: a job that a level started would take it for one that came while it
 * runs, and be started again.
 */
static void send_events(struct runtime *rt, struct demand *d, uint64_t now_ms)
{
    struct service *svc = d->svc;
    uint64_t id = svc->id;
    unsigned moments = d->moments;
    struct event_arg arg;

    d->moments = 0;
    if (svc->pid > 0) {
        moments &= ~(unsigned)MOMENT_INTERVAL;
    }
    memset(&arg, 0, sizeof(arg));
    arg.now_ms = now_ms;
    if (moments != 0) {
        (void)runtime_event(rt, svc, (moments & MOMENT_PATH) != 0 ? EV_PATH : EV_TIMER, &arg);
        svc = find_service(rt, id);
        if (svc == NULL || svc->conditions == NULL) {
            return;
        }
        d = svc->conditions;
    }
    arg.holds = level(d);
    if (arg.holds != svc->condition_holds) {
        (void)runtime_event(rt, svc, EV_KEEPALIVE, &arg);
    }
}

bool demand_turn(struct runtime *rt, uint64_t now_ms)
{
    /* An event can free the service, and the last one the engine. */
    for (unsigned n = 0; n < DEMAND_TURN_BUDGET; n++) {
        struct demand *d;

        if (rt->demand == NULL || rt->demand->changed == NULL) {
            return false;
        }
        d = rt->demand->changed->demand;
        unmark(rt, d);
        send_events(rt, d, now_ms);
    }
    return rt->demand != NULL && rt->demand->changed != NULL;
}

void demand_timer(struct runtime *rt, struct timer *timer, uint64_t now_ms)
{
    struct demand_clock *clock = (struct demand_clock *)(void *)timer;

    if (rt->shutting_down) {
        return;
    }
    switch (clock->kind) {
    case CLOCK_INTERVAL:
        interval_due(rt, clock->demand, now_ms);
        break;
    case CLOCK_CALENDAR:
        calendar_look(rt, clock->demand);
        break;
    case CLOCK_WAKE:
        break;
    case CLOCK_ZONE:
        zone_ask_again(rt);
        break;
    }
}

void demand_clock_changed(struct runtime *rt, uint64_t now_ms)
{
    struct demand_engine *engine = rt->demand;

    if (engine == NULL) {
        return;
    }
    for (struct demand_link *link = engine->timed; link != NULL; link = link->next) {
        if (link->demand->def->interval_ms != 0) {
            interval_slept(rt, link->demand, now_ms);
        }
    }
    if (engine->calendars != 0) {
        calendars_clock_changed(rt);
    }
}

void demand_mounted(struct runtime *rt, uint64_t now_ms)
{
    struct demand_engine *engine = rt->demand;

    (void)now_ms;
    for (struct demand_link *link = engine != NULL ? engine->mounts : NULL; link != NULL;
         link = link->next) {
        mark(rt, link->demand, MOMENT_PATH);
    }
}
