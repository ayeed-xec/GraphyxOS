/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * The domains of users (Docs/spec/launchd.md, "Domains and launchctl"), what
 * launchctl(1) does to services, and those who wait for it to be done.
 */

#include "manage.h"

#include "access.h"
#include "demand.h"
#include "platform.h"
#include "process.h"
#include "sockets.h"
#include "store.h"
#include "usage.h"

#include <errno.h>
#include <string.h>

#define WAIT_FOR_EVER 0u
#define WAIT_START_MS 30000u
#define WAIT_BEYOND_EXIT_MS 5000u
#define WAIT_EXIT_MAX_MS 600000u
#define WAIT_READY_MS 5000u /* a path can hang for ever */
#define SIGNAL_MAX 31

/* Where an audit token has its fields (Kernel/xnu, set_security_token). */
enum token_field {
    TOKEN_AUDIT_USER = 0,
    TOKEN_EUID = 1,
    TOKEN_REAL_USER = 3,
};

static uint64_t now(const struct runtime *rt)
{
    return rt->platform->clock_monotonic_ms(rt->platform->ctx);
}

/* ---- those who wait ---- */

static void wait_for(struct runtime *rt, struct service_waiter **list,
                     struct service_waiter *waiter, enum service_condition condition,
                     uint64_t timeout_ms)
{
    waiter->condition = condition;
    waiter->next = *list;
    waiter->link = list;
    if (waiter->next != NULL) {
        waiter->next->link = &waiter->next;
    }
    *list = waiter;
    memset(&waiter->timer, 0, sizeof(waiter->timer));
    waiter->timer.event = TIMER_WAITER;
    if (timeout_ms != WAIT_FOR_EVER) {
        timer_arm(&rt->timers, &waiter->timer, now(rt) + timeout_ms);
    }
}

static void finish(struct runtime *rt, struct service_waiter *waiter, int error, pid_t pid)
{
    *waiter->link = waiter->next;
    if (waiter->next != NULL) {
        waiter->next->link = waiter->link;
    }
    timer_disarm(&rt->timers, &waiter->timer);
    waiter->done(waiter, error, pid);
}

/* All that wait for the condition, those for SERVICE_RUNS only when they are due. */
static void finish_all(struct runtime *rt, struct service_waiter *waiter,
                       enum service_condition condition, uint64_t starts, int error, pid_t pid)
{
    while (waiter != NULL) {
        struct service_waiter *next = waiter->next;

        if (waiter->condition == condition && starts > waiter->after) {
            finish(rt, waiter, error, pid);
        }
        waiter = next;
    }
}

#define ALL UINT64_MAX

void manage_waiter_timeout(struct runtime *rt, struct timer *timer)
{
    finish(rt, MAP_ENTRY(timer, struct service_waiter, timer), EINPROGRESS, 0);
}

void manage_service_changed(struct runtime *rt, struct service *svc, enum event event, int error,
                            pid_t pid, uint64_t starts)
{
    if (event == EV_SPAWN_FAIL) {
        /* Without a process it was a new one that could not be made. */
        finish_all(rt, svc->waiters, SERVICE_RUNS, pid > 0 ? starts : ALL, error, 0);
    }
    else if (event == EV_EXIT) {
        /* A process that ends without a report of xpcproxy had run its program. */
        finish_all(rt, svc->waiters, SERVICE_RUNS, starts, 0, pid);
    }
    else if (svc->pid > 0 && svc->set_up) {
        finish_all(rt, svc->waiters, SERVICE_RUNS, svc->starts, 0, svc->pid);
    }
    if (event == EV_STOP || svc->state == STATE_LOADED || svc->state == STATE_DISABLED) {
        /* Somebody stopped or disabled it meanwhile, though KeepAlive may start it again. */
        finish_all(rt, svc->waiters, SERVICE_RUNS, ALL, ECANCELED, 0);
    }
}

void manage_wait_exit(struct runtime *rt, struct service *svc, struct service_waiter *waiter)
{
    waiter->after = 0;
    waiter->exit = NULL;
    wait_for(rt, &svc->waiters, waiter, SERVICE_ENDS, WAIT_FOR_EVER);
}

void manage_service_ended(struct runtime *rt, struct service *svc)
{
    const struct exit_record *record = exits_get(&svc->exits, 0);

    for (struct service_waiter *w = svc->waiters; w != NULL; w = w->next) {
        if (w->condition == SERVICE_ENDS) {
            w->exit = record;
        }
    }
    finish_all(rt, svc->waiters, SERVICE_ENDS, ALL, 0, record != NULL ? record->pid : 0);
}

void manage_service_gone(struct runtime *rt, struct service *svc)
{
    finish_all(rt, svc->waiters, SERVICE_ENDS, ALL, MANAGE_NO_SERVICE, 0);
    finish_all(rt, svc->waiters, SERVICE_RUNS, ALL, MANAGE_NO_SERVICE, 0);
    finish_all(rt, svc->waiters, SERVICE_READY, ALL, MANAGE_NO_SERVICE, 0);
    finish_all(rt, svc->waiters, SERVICE_GONE, ALL, 0, 0);
}

void manage_cancel_waiters(struct runtime *rt, struct service *svc)
{
    finish_all(rt, svc->waiters, SERVICE_RUNS, ALL, ECANCELED, 0);
    finish_all(rt, svc->waiters, SERVICE_GONE, ALL, ECANCELED, 0);
    finish_all(rt, svc->waiters, SERVICE_READY, ALL, ECANCELED, 0);
    finish_all(rt, svc->waiters, SERVICE_ENDS, ALL, ECANCELED, 0);
}

bool manage_ready(const struct service *svc)
{
    /* A disabled job has no sockets until it is enabled. */
    return demand_ready(svc) && (service_disabled(svc) || sockets_ready(svc));
}

void manage_wait_ready(struct runtime *rt, struct service *svc, struct service_waiter *waiter)
{
    waiter->after = 0;
    wait_for(rt, &svc->waiters, waiter, SERVICE_READY, WAIT_READY_MS);
}

void manage_service_ready(struct runtime *rt, struct service *svc)
{
    if (svc->waiters != NULL && manage_ready(svc)) {
        finish_all(rt, svc->waiters, SERVICE_READY, ALL, 0, 0);
    }
}

static uint64_t exit_wait_ms(const struct service *svc)
{
    uint64_t exit_ms = svc->def.exit_timeout_ms;

    if (exit_ms == 0) {
        return WAIT_START_MS;
    }
    return (exit_ms < WAIT_EXIT_MAX_MS ? exit_ms : WAIT_EXIT_MAX_MS) + WAIT_BEYOND_EXIT_MS;
}

/* ---- finding ---- */

static struct domain *find_user_domain(const struct runtime *rt, enum domain_kind kind, uid_t uid)
{
    struct map_node *node = map_first(&rt->domains_by_uid, uid);

    while (node != NULL) {
        struct domain *domain = MAP_ENTRY(node, struct domain, by_uid);

        if (domain->kind == kind) {
            return domain;
        }
        node = map_next(node);
    }
    return NULL;
}

static struct domain *find_scope(const struct runtime *rt, uint64_t scope)
{
    return MAP_ENTRY(map_first(&rt->domains_by_scope, scope), struct domain, by_scope);
}

static struct domain *find_any_domain(struct runtime *rt, const struct target *target)
{
    struct domain *domain = NULL;

    switch (target->kind) {
    case DOMAIN_SYSTEM:
        return &rt->system;
    case DOMAIN_USER:
    case DOMAIN_GUI:
        domain = find_user_domain(rt, target->kind, target->uid);
        break;
    case DOMAIN_PID:
        domain =
            MAP_ENTRY(map_first(&rt->clients, (uint64_t)target->pid), struct domain, by_client);
        break;
    }
    return domain;
}

struct domain *manage_find_domain(struct runtime *rt, const struct target *target)
{
    struct domain *domain = find_any_domain(rt, target);

    return domain != NULL && !domain->ended ? domain : NULL;
}

struct service *manage_find_service(struct runtime *rt, const struct target *target)
{
    struct domain *domain = manage_find_domain(rt, target);

    return domain != NULL ? domain_find(domain, target->label) : NULL;
}

struct service *manage_find_leaving(struct runtime *rt, const struct target *target)
{
    struct domain *domain = find_any_domain(rt, target);

    return domain != NULL ? domain_find(domain, target->label) : NULL;
}

struct domain *manage_domain_of_scope(struct runtime *rt, uint64_t scope)
{
    return scope == 0 ? &rt->system : find_scope(rt, scope);
}

void manage_target_of(const struct domain *domain, struct target *target)
{
    memset(target, 0, sizeof(*target));
    target->kind = domain->kind;
    if (domain->kind == DOMAIN_PID) {
        target->pid = domain->owner.pid;
    }
    else {
        target->uid = domain->owner.uid;
    }
}

struct domain *manage_parent(struct runtime *rt, const struct domain *domain)
{
    struct domain *parent = NULL;

    switch (domain->kind) {
    case DOMAIN_SYSTEM:
        return NULL;
    case DOMAIN_USER:
        break;
    case DOMAIN_GUI:
        parent = find_user_domain(rt, DOMAIN_USER, domain->owner.uid);
        break;
    case DOMAIN_PID:
        parent = find_scope(rt, domain->client_scope);
        break;
    }
    return parent != NULL ? parent : &rt->system;
}

struct overrides *manage_overrides(struct runtime *rt, const struct domain *domain)
{
    if (domain->kind == DOMAIN_SYSTEM) {
        return rt->store.system->overrides;
    }
    return domain->saved != NULL ? domain->saved->overrides : NULL;
}

struct environment *manage_environment(struct domain *domain)
{
    /* The services of a client take the environment of launchd. */
    return domain->kind != DOMAIN_PID ? &domain->environment : NULL;
}

/* ---- the bootstrap ports of domains ---- */

/*
 * A port says which names a process sees. Somebody else's port, or that of a user the
 * process no longer is, counts as the system's.
 */
struct domain *manage_domain_of_request(struct runtime *rt, const struct endpoint_request *req)
{
    struct domain *domain = req->domain != 0 ? find_scope(rt, req->domain) : NULL;

    if (domain == NULL || (req->token[TOKEN_EUID] != 0 && req->euid != domain->owner.uid)) {
        return &rt->system;
    }
    return domain;
}

static size_t domains_of(void *ctx, const struct endpoint_request *req,
                         uint64_t scopes[ENDPOINT_DOMAINS_MAX])
{
    struct runtime *rt = ctx;
    struct domain *domain = manage_domain_of_request(rt, req);
    size_t count = 0;

    while (domain != &rt->system && count < ENDPOINT_DOMAINS_MAX) {
        if (!domain->ended) {
            scopes[count++] = domain->scope;
        }
        domain = manage_parent(rt, domain);
    }
    return count;
}

static int port_of(struct runtime *rt, const struct domain *domain, bootstrap_port_t *port)
{
    if (domain == &rt->system) {
        const struct endpoint *endpoint = endpoint_find(rt->endpoints, SYSTEM_DOMAIN_NAME);

        *port = endpoint != NULL ? endpoint->port : 0;
    }
    else {
        *port = domain->ended ? 0 : domain->port;
    }
    return *port != 0 ? 0 : BOOTSTRAP_UNKNOWN_SERVICE;
}

static int parent_port(void *ctx, const struct endpoint_request *req, bootstrap_port_t *port)
{
    struct runtime *rt = ctx;
    struct domain *domain = manage_domain_of_request(rt, req);

    return port_of(rt, domain != &rt->system ? manage_parent(rt, domain) : domain, port);
}

/* ---- making a domain ---- */

/* Frees a domain that has no services, and gives its name back. */
void manage_domain_empty(struct runtime *rt, struct domain *domain)
{
    finish_all(rt, domain->waiters, SERVICE_RUNS, ALL, ECANCELED, 0);
    finish_all(rt, domain->waiters, SERVICE_GONE, ALL, 0, 0);
    map_remove(&rt->domains_by_uid, &domain->by_uid);
    map_remove(&rt->domains_by_scope, &domain->by_scope);
    rt->platform->bootstrap_port_release(rt->platform->ctx, domain->port);
    store_release(rt, domain->saved);
    domain_free(&rt->mem, domain);
    rt->mem.free(rt->mem.ctx, domain);
}

static int make_domain(struct runtime *rt, enum domain_kind kind, uid_t uid, struct domain **made)
{
    const struct platform *p = rt->platform;
    struct target target;
    char name[TARGET_MAX];
    struct domain *domain;
    int error;

    if (rt->shutting_down) {
        return ESHUTDOWN;
    }
    if (rt->domains_by_scope.count >= DOMAINS_MAX) {
        log_message_for(&rt->log, uid, LOG_ERROR, "there are %u domains of users; no more for now",
                        DOMAINS_MAX);
        return ENOSPC;
    }
    if (p->domain_port_create == NULL) {
        return ENOTSUP;
    }
    domain = rt->mem.alloc(rt->mem.ctx, sizeof(*domain));
    if (domain == NULL) {
        return ENOMEM;
    }
    memset(domain, 0, sizeof(*domain));
    domain->kind = kind;
    domain->owner.uid = uid;
    domain->scope = rt->next_scope + 1;
    manage_target_of(domain, &target);
    (void)target_format(&target, name);
    error = p->domain_port_create(p->ctx, name, domain->scope, &domain->port);
    if (error != 0) {
        log_message_for(&rt->log, uid, LOG_ERROR, "%s: no bootstrap port: %d", name, error);
        rt->mem.free(rt->mem.ctx, domain);
        return error == ENOMEM ? ENOMEM : EAGAIN;
    }
    domain->saved = store_acquire(rt, uid);
    if (domain->saved == NULL) {
        p->bootstrap_port_release(p->ctx, domain->port);
        rt->mem.free(rt->mem.ctx, domain);
        return ENOMEM;
    }
    rt->next_scope = domain->scope;
    map_insert(&rt->domains_by_uid, &rt->mem, &domain->by_uid, uid);
    map_insert(&rt->domains_by_scope, &rt->mem, &domain->by_scope, domain->scope);
    log_message_for(&rt->log, uid, LOG_INFO, "%s: domain made", name);
    *made = domain;
    return 0;
}

/* The domain, made when it is missing. EBUSY while one of the name ends. */
static int find_or_make(struct runtime *rt, enum domain_kind kind, uid_t uid, struct domain **found,
                        bool *made)
{
    *made = false;
    *found = find_user_domain(rt, kind, uid);
    if (*found == NULL) {
        int error = make_domain(rt, kind, uid, found);

        *made = error == 0;
        return error;
    }
    return (*found)->ended ? EBUSY : 0;
}

int manage_create_domain(struct runtime *rt, const struct target *target,
                         struct service_waiter *waiter)
{
    struct domain *user = NULL;
    struct domain *domain = NULL;
    bool user_made = false;
    bool made = false;
    int error;

    if (target->kind == DOMAIN_SYSTEM) {
        return EALREADY;
    }
    if (target->kind != DOMAIN_USER && target->kind != DOMAIN_GUI) {
        return ENOTSUP;
    }
    if (target->kind == DOMAIN_GUI) {
        error = find_or_make(rt, DOMAIN_USER, target->uid, &user, &user_made);
        if (error != 0) {
            return error;
        }
    }
    error = find_or_make(rt, target->kind, target->uid, &domain, &made);
    if (error != 0) {
        if (user_made) {
            manage_domain_empty(rt, user);
        }
        return error;
    }
    if (!made) {
        return EALREADY;
    }
    waiter->after = 0;
    wait_for(rt, &domain->waiters, waiter, SERVICE_RUNS, WAIT_START_MS);
    if (domain->saved->loaded) {
        finish(rt, waiter, 0, 0);
    }
    return 0;
}

void manage_saved_set_loaded(struct runtime *rt, struct saved_set *set)
{
    struct map_node *node = map_first(&rt->domains_by_uid, set->uid);

    while (node != NULL) {
        struct domain *domain = MAP_ENTRY(node, struct domain, by_uid);

        finish_all(rt, domain->waiters, SERVICE_RUNS, ALL, 0, 0);
        node = map_next(node);
    }
}

/*
 * The background domain of the user that the audit session of the caller is for, as
 * login(1) sets it before it gives up root; without one, of its real user.
 */
static int session_port(void *ctx, const struct endpoint_request *req, bootstrap_port_t *port)
{
    struct runtime *rt = ctx;
    uid_t uid = req->token[TOKEN_AUDIT_USER];
    struct domain *domain;
    bool made;
    int error;

    if (uid == (uid_t)-1) {
        uid = req->token[TOKEN_REAL_USER];
    }
    error = find_or_make(rt, DOMAIN_USER, uid, &domain, &made);
    if (error != 0) {
        return error == ENOMEM ? BOOTSTRAP_NO_MEMORY : BOOTSTRAP_UNKNOWN_SERVICE;
    }
    return port_of(rt, domain, port);
}

void manage_set_callbacks(struct endpoint_clients *clients)
{
    clients->domains_of = domains_of;
    clients->parent_port = parent_port;
    clients->session_port = session_port;
}

/* ---- ending a domain ---- */

static void begin_removal(struct runtime *rt, struct service *svc)
{
    /* Its names go first: no message starts it again. */
    endpoint_remove_owner(rt->endpoints, svc->id);
    (void)runtime_event(rt, svc, EV_REMOVE, NULL);
}

int manage_end_domain(struct runtime *rt, struct domain *domain, struct service_waiter *waiter)
{
    struct service *svc = domain->services;
    uint64_t timeout_ms = WAIT_BEYOND_EXIT_MS;

    if (domain->kind != DOMAIN_USER && domain->kind != DOMAIN_GUI) {
        return ENOTSUP;
    }
    if (domain->kind == DOMAIN_USER &&
        find_user_domain(rt, DOMAIN_GUI, domain->owner.uid) != NULL) {
        return EBUSY;
    }
    for (const struct service *s = svc; s != NULL; s = s->next) {
        timeout_ms = exit_wait_ms(s) > timeout_ms ? exit_wait_ms(s) : timeout_ms;
    }
    wait_for(rt, &domain->waiters, waiter, SERVICE_GONE, timeout_ms);
    domain->ended = true;
    if (svc == NULL) {
        manage_domain_empty(rt, domain);
        return 0;
    }
    /* The last removal can free the domain. */
    while (svc != NULL) {
        struct service *next = svc->next;

        begin_removal(rt, svc);
        svc = next;
    }
    return 0;
}

void manage_free(struct runtime *rt)
{
    struct map_node *node;

    while ((node = map_any(&rt->domains_by_scope)) != NULL) {
        struct domain *domain = MAP_ENTRY(node, struct domain, by_scope);

        finish_all(rt, domain->waiters, SERVICE_RUNS, ALL, ECANCELED, 0);
        finish_all(rt, domain->waiters, SERVICE_GONE, ALL, ECANCELED, 0);
        manage_domain_empty(rt, domain);
    }
    map_free(&rt->domains_by_uid, &rt->mem);
    map_free(&rt->domains_by_scope, &rt->mem);
}

/* ---- services ---- */

void manage_apply_override(struct runtime *rt, struct service *svc)
{
    const struct overrides *set = manage_overrides(rt, svc->domain);
    enum override value = set != NULL ? overrides_get(set, svc->def.label) : OVERRIDE_NONE;

    if (value != OVERRIDE_NONE) {
        svc->def.disabled = value == OVERRIDE_DISABLED;
        svc->disabled_flag = svc->def.disabled;
        svc->state = svc->def.disabled ? STATE_DISABLED : STATE_LOADED;
    }
}

static int load(struct runtime *rt, struct domain *domain, const unsigned char *bytes,
                size_t length, bool force, struct service **out, const char **why)
{
    struct service *svc = NULL;
    struct plist *plist;
    unsigned types = 0;
    bool present = false;
    int error = 0;

    *why = NULL;
    if (rt->shutting_down) {
        *why = "the system is shutting down";
        return ESHUTDOWN;
    }
    if (domain->kind == DOMAIN_PID) {
        *why = "the domain of a process takes no jobs";
        return ENOTSUP;
    }
    if (domain->saved != NULL && !domain->saved->loaded) {
        *why = "the domain does not take services yet";
        return EAGAIN;
    }
    plist = plist_parse(&rt->mem, bytes, length, why);
    if (plist == NULL) {
        return *why == plist_no_memory ? ENOMEM : EINVAL;
    }
    if (domain->kind != DOMAIN_SYSTEM) {
        error = session_types_from_plist(&rt->log, plist, &types, &present);
        if (error != 0) {
            *why = "LimitLoadToSessionType is not a string or an array of strings";
        }
        else if (!session_type_fits(domain->kind, types, present)) {
            *why = "the job is for another type of session";
            error = MANAGE_WRONG_SESSION;
        }
    }
    if (error == 0) {
        error = domain_load_plist(rt->platform, &rt->log, domain, plist, &svc, why);
    }
    plist_free(&rt->mem, plist);
    if (error != 0) {
        return error;
    }
    if (domain->kind != DOMAIN_SYSTEM) {
        error = usage_add(rt, svc, domain->owner.uid, why);
        if (error != 0) {
            log_message(&rt->log, LOG_ERROR, "%s: not loaded, %s", svc->def.label, *why);
            (void)runtime_event(rt, svc, EV_REMOVE, NULL);
            return error;
        }
    }
    if (force) {
        svc->def.disabled = false;
        svc->disabled_flag = false;
        svc->state = STATE_LOADED;
    }
    else {
        manage_apply_override(rt, svc);
    }
    error = runtime_register(rt, svc, why);
    if (error != 0) {
        (void)runtime_event(rt, svc, EV_REMOVE, NULL);
        return error;
    }
    runtime_start_loaded(rt, svc);
    *out = svc;
    return 0;
}

int manage_load(struct runtime *rt, struct domain *domain, const unsigned char *bytes,
                size_t length, bool force, struct service **out, const char **why)
{
    const bool of_user = domain->kind == DOMAIN_USER || domain->kind == DOMAIN_GUI;
    uid_t before = log_about(&rt->log, of_user ? domain->owner.uid : rt->log.subject);
    int error = load(rt, domain, bytes, length, force, out, why);

    (void)log_about(&rt->log, before);
    return error;
}

int manage_remove(struct runtime *rt, struct service *svc, struct service_waiter *waiter)
{
    if (svc->domain->kind == DOMAIN_PID) {
        return ENOTSUP;
    }
    wait_for(rt, &svc->waiters, waiter, SERVICE_GONE, exit_wait_ms(svc));
    if (!svc->remove_requested) {
        begin_removal(rt, svc);
    }
    return 0;
}

int manage_start(struct runtime *rt, struct service *svc, bool kill_first,
                 struct service_waiter *waiter)
{
    bool running = svc->state == STATE_RUNNING;
    uint64_t timeout_ms = WAIT_START_MS;

    if (rt->shutting_down) {
        return ESHUTDOWN;
    }
    if (svc->remove_requested) {
        return MANAGE_NO_SERVICE;
    }
    if (service_disabled(svc)) {
        return MANAGE_DISABLED;
    }
    if (svc->spent) {
        /* LaunchOnlyOnce */
        return EALREADY;
    }
    if (svc->state == STATE_EXITING || (running && kill_first)) {
        if (svc->def.launch_only_once) {
            /* No process comes after this one, so it is not ended for one. */
            return EALREADY;
        }
        timeout_ms += exit_wait_ms(svc);
    }
    if (running && kill_first) {
        /* Before this caller waits, as the stop ends the wait of all others. */
        (void)runtime_event(rt, svc, EV_STOP, NULL);
    }
    if (waiter != NULL) {
        waiter->after = running && !kill_first ? svc->starts - 1 : svc->starts;
        wait_for(rt, &svc->waiters, waiter, SERVICE_RUNS, timeout_ms);
    }
    if (running && !kill_first) {
        /* A start now would become another one after this process ends. */
        manage_service_changed(rt, svc, EV_START, 0, svc->pid, svc->starts);
        return 0;
    }
    (void)runtime_event(rt, svc, EV_START, NULL);
    return 0;
}

int manage_stop(struct runtime *rt, struct service *svc)
{
    if (svc->state != STATE_RUNNING && svc->state != STATE_EXITING && svc->state != STATE_WAITING &&
        svc->state != STATE_THROTTLED) {
        return ESRCH;
    }
    (void)runtime_event(rt, svc, EV_STOP, NULL);
    return 0;
}

int manage_signal(struct runtime *rt, struct service *svc, int signal)
{
    if (signal < 1 || signal > SIGNAL_MAX) {
        return EINVAL;
    }
    /* The pid is a child that is not reaped, so it is no other process. */
    if (svc->pid <= 0 || rt->platform->kill_pid(rt->platform->ctx, svc->pid, signal) != 0) {
        return ESRCH;
    }
    return 0;
}

int manage_set_enabled(struct runtime *rt, struct domain *domain, const char *label, bool enabled,
                       struct override_waiter *waiter)
{
    struct saved_set *set = domain->kind == DOMAIN_SYSTEM ? rt->store.system : domain->saved;
    enum event event = enabled ? EV_JOB_ENABLE : EV_JOB_DISABLE;
    int error;

    if (set == NULL) {
        return ENOTSUP;
    }
    if (rt->shutting_down) {
        /* One after the other would keep launchd busy for ever. */
        return ESHUTDOWN;
    }
    if (!set->loaded) {
        return EAGAIN;
    }
    error = overrides_set(set->overrides, label, enabled, waiter);
    if (error != 0) {
        return error;
    }
    store_changed(rt, set);
    if (domain->kind == DOMAIN_SYSTEM) {
        struct service *svc = domain_find(domain, label);

        if (svc != NULL) {
            (void)runtime_event(rt, svc, event, NULL);
        }
        return 0;
    }
    for (struct map_node *node = map_first(&rt->domains_by_uid, set->uid); node != NULL;
         node = map_next(node)) {
        struct service *svc = domain_find(MAP_ENTRY(node, struct domain, by_uid), label);

        if (svc != NULL) {
            (void)runtime_event(rt, svc, event, NULL);
        }
    }
    return 0;
}

int manage_limit_get(struct runtime *rt, enum rlimit_key key, struct limit *limit)
{
    const struct platform *p = rt->platform;

    if ((unsigned)key >= LIMIT_COUNT) {
        return EINVAL;
    }
    if (rt->job_limits[key].have_soft) {
        *limit = rt->job_limits[key];
        return 0;
    }
    return p->limit_get != NULL ? p->limit_get(p->ctx, key, limit) : ENOTSUP;
}

/* Below zero there is no limit. */
static bool limit_above(int64_t a, int64_t b)
{
    return b >= 0 && (a < 0 || a > b);
}

int manage_limit_set(struct runtime *rt, enum rlimit_key key, const struct limit *limit)
{
    if ((unsigned)key >= LIMIT_COUNT || !limit->have_soft || !limit->have_hard ||
        limit_above(limit->soft, limit->hard)) {
        return EINVAL;
    }
    rt->job_limits[key] = *limit;
    return 0;
}

/*
 * A job of a user's domain has a property list that the user wrote. Its hard limit can lower
 * what root set with `launchctl limit`; where root set nothing it can lower what the job
 * inherits from launchd, which only xpcproxy knows.
 */
void manage_job_limits(const struct runtime *rt, struct limit limits[LIMIT_COUNT], bool for_user)
{
    for (size_t i = 0; i < LIMIT_COUNT; i++) {
        const struct limit *given = &rt->job_limits[i];

        limits[i].hard_lowers = false;
        if (for_user && limits[i].have_hard) {
            if (!given->have_hard) {
                limits[i].hard_lowers = true;
            }
            else if (limit_above(limits[i].hard, given->hard)) {
                limits[i].hard = given->hard;
            }
        }
        if (given->have_hard && !limits[i].have_hard) {
            limits[i].have_hard = true;
            limits[i].hard = given->hard;
        }
        if (given->have_soft && !limits[i].have_soft) {
            limits[i].have_soft = true;
            limits[i].soft = given->soft;
        }
        /* The two can be of different origin. The kernel takes no soft limit above the hard one. */
        if (limits[i].have_soft && limits[i].have_hard &&
            limit_above(limits[i].soft, limits[i].hard)) {
            limits[i].soft = limits[i].hard;
        }
    }
}

/* The words of launchctl(1) on the Mac; pending-probe R96. */
const char *manage_because(const struct service *svc)
{
    switch (svc->because) {
    case REASON_NONE:
        break;
    case REASON_LOAD:
        return "speculative";
    case REASON_REQUEST:
        return "non-ipc demand";
    case REASON_MESSAGE:
        return "ipc (mach)";
    case REASON_EVENT:
        return "event";
    case REASON_KEEP_ALIVE:
        return "inefficient";
    }
    return "(not started)";
}
