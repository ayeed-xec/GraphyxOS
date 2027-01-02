/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#include "fakes.h"

#include "access.h"
#include "control_check.h"
#include "endpoint.h"

#include <errno.h>
#include <stdarg.h>
#include <stdlib.h>
#include <string.h>

static struct world *world;

/* ---- target.h ---- */

bool target_label_valid(const char *label)
{
    size_t length = strlen(label);

    for (size_t i = 0; i < length; i++) {
        if (label[i] < ' ' || label[i] > '~' || label[i] == '/') {
            return false;
        }
    }
    return length > 0 && length < LABEL_MAX;
}

int target_parse(const char *text, struct target *out)
{
    static const struct {
        const char *prefix;
        enum domain_kind kind;
    } numbered[] = {{"user/", DOMAIN_USER}, {"gui/", DOMAIN_GUI}, {"pid/", DOMAIN_PID}};

    memset(out, 0, sizeof(*out));
    if (strncmp(text, "login/", 6) == 0 || strncmp(text, "session/", 8) == 0) {
        return ENOTSUP;
    }
    if (strncmp(text, "system", 6) == 0) {
        out->kind = DOMAIN_SYSTEM;
        text += 6;
    }
    else {
        size_t i = 0;
        char *end;
        unsigned long number;

        while (i < 3 && strncmp(text, numbered[i].prefix, strlen(numbered[i].prefix)) != 0) {
            i++;
        }
        if (i == 3) {
            return EINVAL;
        }
        text += strlen(numbered[i].prefix);
        if (*text < '0' || *text > '9' || (text[0] == '0' && text[1] >= '0' && text[1] <= '9')) {
            return EINVAL;
        }
        errno = 0;
        number = strtoul(text, &end, 10);
        if (errno != 0 || number > INT32_MAX) {
            return EINVAL;
        }
        out->kind = numbered[i].kind;
        if (out->kind == DOMAIN_PID) {
            out->pid = (pid_t)number;
        }
        else {
            out->uid = (uid_t)number;
        }
        text = end;
    }
    if (*text == '\0') {
        return 0;
    }
    if (*text != '/' || !target_label_valid(text + 1)) {
        return EINVAL;
    }
    strcpy(out->label, text + 1);
    return 0;
}

size_t target_format(const struct target *target, char text[TARGET_MAX])
{
    static const char *const names[] = {"system", "user", "gui", "pid"};
    int n = target->kind == DOMAIN_SYSTEM
                ? snprintf(text, TARGET_MAX, "system")
                : snprintf(text, TARGET_MAX, "%s/%d", names[target->kind],
                           target->kind == DOMAIN_PID ? (int)target->pid : (int)target->uid);

    if (target->label[0] != '\0') {
        n += snprintf(text + n, TARGET_MAX - (size_t)n, "/%s", target->label);
    }
    return (size_t)n;
}

/* ---- access.h: the table of "Who may do what" ---- */

int access_check(enum operation op, enum subject subject, const struct target *target, uid_t euid,
                 enum access *access)
{
    bool owner = (target->kind == DOMAIN_USER || target->kind == DOMAIN_GUI) && target->uid == euid;
    bool reads = op == OP_PRINT || op == OP_PRINT_DISABLED || op == OP_BLAME || op == OP_LIST;

    *access = ACCESS_FULL;
    if (op == OP_LIMIT_GET) {
        return 0;
    }
    if (op == OP_LIMIT_SET || op == OP_REBOOT) {
        return euid == 0 ? 0 : EPERM;
    }
    if (target->kind == DOMAIN_PID) {
        return euid != 0 ? EPERM : op == OP_PRINT ? 0 : ENOTSUP;
    }
    if (euid == 0) {
        return 0;
    }
    if (owner) {
        return op == OP_BOOTSTRAP && subject == SUBJECT_DOMAIN && target->kind == DOMAIN_GUI ? EPERM
                                                                                             : 0;
    }
    if (target->kind == DOMAIN_SYSTEM && reads) {
        *access = ACCESS_REDUCED;
        return 0;
    }
    return EPERM;
}

unsigned session_type_of(enum domain_kind kind)
{
    static const unsigned types[] = {SESSION_SYSTEM, SESSION_BACKGROUND, SESSION_AQUA, 0};

    return types[kind];
}

const char *session_type_name(unsigned type)
{
    return type == SESSION_SYSTEM       ? "System"
           : type == SESSION_BACKGROUND ? "Background"
           : type == SESSION_AQUA       ? "Aqua"
                                        : "none";
}

/* ---- service.c ---- */

const char *state_name(enum state state)
{
    return state == STATE_RUNNING ? "running" : "loaded";
}

/* ---- environment.h ---- */

static size_t environment_at(const struct environment *env, const char *name)
{
    size_t length = strlen(name);
    size_t i = 0;

    while (i < env->count &&
           (strncmp(env->entries[i], name, length) != 0 || env->entries[i][length] != '=')) {
        i++;
    }
    return i;
}

int environment_set(struct environment *env, const struct alloc *mem, const char *name,
                    const char *value)
{
    size_t size = strlen(name) + strlen(value) + 2;
    size_t at = environment_at(env, name);
    char **entries;
    char *entry;

    if (name[0] == '\0' || strchr(name, '=') != NULL) {
        return EINVAL;
    }
    if (size > ENVIRONMENT_TOTAL_MAX || at >= ENVIRONMENT_VARIABLES_MAX) {
        return E2BIG;
    }
    entry = mem->alloc(mem->ctx, size);
    if (entry == NULL) {
        return ENOMEM;
    }
    entries = mem->realloc(mem->ctx, env->entries, (env->count + 2) * sizeof(*entries));
    if (entries == NULL) {
        mem->free(mem->ctx, entry);
        return ENOMEM;
    }
    env->entries = entries;
    (void)snprintf(entry, size, "%s=%s", name, value);
    if (at < env->count) {
        mem->free(mem->ctx, entries[at]);
    }
    else {
        env->count++;
    }
    entries[at] = entry;
    entries[env->count] = NULL;
    return 0;
}

int environment_unset(struct environment *env, const struct alloc *mem, const char *name)
{
    size_t at = environment_at(env, name);

    if (at == env->count) {
        return ENOENT;
    }
    mem->free(mem->ctx, env->entries[at]);
    memmove(&env->entries[at], &env->entries[at + 1], (env->count - at) * sizeof(char *));
    env->count--;
    return 0;
}

const char *environment_get(const struct environment *env, const char *name)
{
    size_t at = environment_at(env, name);

    return at < env->count ? env->entries[at] + strlen(name) + 1 : NULL;
}

/* ---- overrides.h ---- */

struct overrides {
    struct {
        char label[LABEL_MAX];
        bool enabled;
    } *entries;
    size_t count;
    const char *problem;
    int problem_error;
};

void overrides_break(struct overrides *set, const char *problem, int error)
{
    set->problem = problem;
    set->problem_error = error;
}

const char *overrides_problem(const struct overrides *set, int *error)
{
    *error = set->problem_error;
    return set->problem;
}

void overrides_fill(struct overrides *set, const char *label, bool enabled)
{
    size_t i = 0;

    while (i < set->count && strcmp(set->entries[i].label, label) != 0) {
        i++;
    }
    if (i == set->count) {
        set->entries = realloc(set->entries, (set->count + 1) * sizeof(*set->entries));
        if (set->entries == NULL) {
            abort();
        }
        set->count++;
    }
    (void)snprintf(set->entries[i].label, sizeof(set->entries[i].label), "%s", label);
    set->entries[i].enabled = enabled;
}

enum override overrides_get(const struct overrides *set, const char *label)
{
    for (size_t i = 0; i < set->count; i++) {
        if (strcmp(set->entries[i].label, label) == 0) {
            return set->entries[i].enabled ? OVERRIDE_ENABLED : OVERRIDE_DISABLED;
        }
    }
    return OVERRIDE_NONE;
}

void overrides_each(const struct overrides *set,
                    bool (*callback)(void *ctx, const char *label, bool enabled), void *ctx)
{
    for (size_t i = 0; i < set->count; i++) {
        if (!callback(ctx, set->entries[i].label, set->entries[i].enabled)) {
            return;
        }
    }
}

/* ---- manage.h ---- */

__attribute__((format(printf, 1, 2))) static int change(const char *format, ...)
{
    va_list args;

    va_start(args, format);
    (void)vsnprintf(world->call, sizeof(world->call), format, args);
    va_end(args);
    world->changes++;
    return world->error;
}

static struct domain *domain_of(const struct target *t)
{
    struct domain *all[] = {&world->system, &world->user, &world->gui, &world->other,
                            &world->client};

    for (size_t i = 0; i < 5; i++) {
        struct domain *d = all[i];

        if (d->kind == t->kind && !d->ended &&
            (d->kind == DOMAIN_SYSTEM ||
             (d->kind == DOMAIN_PID ? d->owner.pid == t->pid : d->owner.uid == t->uid))) {
            return d;
        }
    }
    return NULL;
}

struct domain *manage_find_domain(struct runtime *rt, const struct target *target)
{
    CHECK(rt == &world->rt);
    world->lookups++;
    return domain_of(target);
}

struct service *manage_find_service(struct runtime *rt, const struct target *target)
{
    struct domain *domain = domain_of(target);

    CHECK(rt == &world->rt);
    world->lookups++;
    for (struct service *s = domain != NULL ? domain->services : NULL; s != NULL; s = s->next) {
        if (strcmp(s->def.label, target->label) == 0) {
            return s;
        }
    }
    return NULL;
}

struct service *manage_find_leaving(struct runtime *rt, const struct target *target)
{
    struct domain *all[] = {&world->user, &world->gui, &world->other};
    struct service *found = manage_find_service(rt, target);

    for (size_t i = 0; i < 3 && found == NULL; i++) {
        struct domain *d = all[i];

        if (!d->ended || d->kind != target->kind || d->owner.uid != target->uid) {
            continue;
        }
        for (struct service *s = d->services; s != NULL; s = s->next) {
            if (strcmp(s->def.label, target->label) == 0) {
                found = s;
            }
        }
    }
    return found;
}

struct domain *manage_domain_of_scope(struct runtime *rt, uint64_t scope)
{
    struct domain *all[] = {&world->system, &world->user, &world->gui, &world->other};

    CHECK(rt == &world->rt);
    return scope < 4 ? all[scope] : NULL;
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
    (void)rt;
    return domain->kind == DOMAIN_SYSTEM ? NULL
           : domain->kind == DOMAIN_GUI  ? &world->user
                                         : &world->system;
}

struct overrides *manage_overrides(struct runtime *rt, const struct domain *domain)
{
    (void)rt;
    return domain->kind == DOMAIN_SYSTEM ? world->sets[0]
           : domain->kind == DOMAIN_PID  ? NULL
           : domain->owner.uid == 501    ? world->sets[1]
                                         : world->sets[2];
}

struct environment *manage_environment(struct domain *domain)
{
    return domain->kind == DOMAIN_PID ? NULL : &world->environments[domain->scope];
}

int manage_load(struct runtime *rt, struct domain *domain, const unsigned char *plist,
                size_t length, bool force, struct service **out, const char **why)
{
    char label[LABEL_MAX];
    void *some = rt->mem.alloc(rt->mem.ctx, length + 1);

    if (some == NULL) {
        return ENOMEM;
    }
    rt->mem.free(rt->mem.ctx, some);
    (void)snprintf(label, sizeof(label), "%.*s", (int)length, (const char *)plist);
    *why = world->why;
    if (change(force ? "force %s in scope %d" : "load %s in scope %d", label, (int)domain->scope) !=
        0) {
        return world->error;
    }
    *out = world_service(world, domain, label);
    return 0;
}

static void service_free(struct service *service)
{
    struct domain *domain = service->domain;

    if (service->previous != NULL) {
        service->previous->next = service->next;
    }
    else {
        domain->services = service->next;
    }
    if (service->next != NULL) {
        service->next->previous = service->previous;
    }
    else {
        domain->last = service->previous;
    }
    domain->count--;
    endpoint_remove_owner(world->rt.endpoints, service->id);
    free(service->def.mach_services);
    free(service);
}

static void queue(struct service_waiter *waiter)
{
    CHECK(waiter->next == NULL && waiter->link == NULL && !waiter->timer.armed);
    if (world->when == WAIT_NOW) {
        waiter->done(waiter, world->wait_error, world->wait_pid);
        return;
    }
    if (world->nservices == WORLD_WAITERS) {
        abort();
    }
    world->services[world->nservices++] = waiter;
}

bool manage_ready(const struct service *service)
{
    (void)service;
    return !world->unready;
}

void manage_wait_ready(struct runtime *rt, struct service *service, struct service_waiter *waiter)
{
    (void)rt;
    CHECK(world->unready && service != NULL);
    queue(waiter);
}

int manage_create_domain(struct runtime *rt, const struct target *target,
                         struct service_waiter *waiter)
{
    char text[TARGET_MAX];

    (void)rt;
    (void)target_format(target, text);
    if (domain_of(target) != NULL) {
        return EALREADY;
    }
    if (change("create %s", text) != 0) {
        return world->error;
    }
    queue(waiter);
    return 0;
}

/* The service or domain is gone at once: whoever keeps a pointer to it is caught. */
void manage_wait_exit(struct runtime *rt, struct service *service, struct service_waiter *waiter)
{
    static const struct exit_record record = {
        .pid = 88,
        .status = -1,
        .signal = 9,
        .reason = {1, 9},
        .ran_ms = 1234,
        .by_launchd = true,
    };

    (void)rt;
    (void)change("wait for the exit of %s", service->def.label);
    waiter->condition = SERVICE_ENDS;
    waiter->exit = world->wait_error == 0 ? &record : NULL;
    queue(waiter);
}

int manage_end_domain(struct runtime *rt, struct domain *domain, struct service_waiter *waiter)
{
    (void)rt;
    CHECK(waiter->condition == SERVICE_GONE);
    if (change("end scope %d", (int)domain->scope) != 0) {
        return world->error;
    }
    while (domain->services != NULL) {
        service_free(domain->services);
    }
    domain->ended = true;
    queue(waiter);
    return 0;
}

int manage_remove(struct runtime *rt, struct service *service, struct service_waiter *waiter)
{
    (void)rt;
    CHECK(waiter->condition == SERVICE_GONE);
    if (change("remove %s in scope %d", service->def.label, (int)service->domain->scope) != 0) {
        return world->error;
    }
    service_free(service);
    queue(waiter);
    return 0;
}

int manage_start(struct runtime *rt, struct service *service, bool kill_first,
                 struct service_waiter *waiter)
{
    (void)rt;
    if (change("%s%s %s", kill_first ? "kill and " : "", waiter != NULL ? "run" : "start",
               service->def.label) != 0) {
        return world->error;
    }
    if (waiter != NULL) {
        CHECK(waiter->condition == SERVICE_RUNS);
        queue(waiter);
    }
    return 0;
}

int manage_stop(struct runtime *rt, struct service *service)
{
    (void)rt;
    return change("stop %s", service->def.label);
}

int manage_signal(struct runtime *rt, struct service *service, int signal)
{
    (void)rt;
    return change("signal %d to %s", signal, service->def.label);
}

int manage_set_enabled(struct runtime *rt, struct domain *domain, const char *label, bool enabled,
                       struct override_waiter *waiter)
{
    if (change("%s %s in scope %d", enabled ? "enable" : "disable", label, (int)domain->scope) !=
        0) {
        return world->error;
    }
    overrides_fill(manage_overrides(rt, domain), label, enabled);
    if (world->when == WAIT_NOW) {
        waiter->done(waiter, world->wait_error);
        return 0;
    }
    if (world->noverrides == WORLD_WAITERS) {
        abort();
    }
    world->overrides[world->noverrides++] = waiter;
    return 0;
}

const char *manage_because(const struct service *service)
{
    return service->runs > 0 ? "kickstart" : "(not started)";
}

int manage_limit_get(struct runtime *rt, enum rlimit_key key, struct limit *limit)
{
    CHECK(rt == &world->rt);
    *limit = world->limits[key];
    return world->limit_error;
}

int manage_limit_set(struct runtime *rt, enum rlimit_key key, const struct limit *limit)
{
    CHECK(rt == &world->rt);
    CHECK(limit->have_soft && limit->have_hard);
    if (limit->hard >= 0 && (limit->soft < 0 || limit->soft > limit->hard)) {
        return EINVAL;
    }
    world->limits[key] = *limit;
    return change("limit %d", (int)key);
}

bool service_disabled(const struct service *service)
{
    const struct overrides *set = manage_overrides(&world->rt, service->domain);
    enum override word = set != NULL ? overrides_get(set, service->def.label) : OVERRIDE_NONE;

    return word == OVERRIDE_NONE ? service->def.disabled : word == OVERRIDE_DISABLED;
}

/* ---- the world ---- */

static int take_reply(void *ctx, uint64_t reply, const unsigned char *bytes, size_t length)
{
    int error = bytes != NULL ? world->reply_error : 0;

    CHECK(ctx == &world->f);
    CHECK(reply != 0 && reply < world->next_right);
    if (reply >= WORLD_REPLIES) {
        abort();
    }
    CHECK_INT(world->answered[reply], 0);
    world->answered[reply] = 1;
    world->nanswered++;
    free(world->bytes);
    world->bytes = NULL;
    world->length = length;
    if (bytes == NULL) {
        CHECK_INT(length, 0);
        world->ndropped++;
        return 0;
    }
    if (error != 0) {
        /* The right is gone, and nobody got the bytes. */
        world->reply_error = 0;
        world->nlost++;
        return error;
    }
    CHECK(length <= 1024u * 1024u);
    world->bytes = malloc(length);
    if (world->bytes == NULL) {
        abort();
    }
    memcpy(world->bytes, bytes, length);
    return 0;
}

static void domain_begin(struct domain *domain, enum domain_kind kind, int owner, uint64_t scope)
{
    memset(domain, 0, sizeof(*domain));
    domain->kind = kind;
    if (kind == DOMAIN_PID) {
        domain->owner.pid = owner;
    }
    else {
        domain->owner.uid = (uid_t)owner;
    }
    domain->scope = scope;
}

/* ---- shutdown.h ---- */

int shutdown_begin(struct runtime *rt, enum shutdown_mode mode, uint64_t now_ms)
{
    (void)rt;
    (void)now_ms;
    if (world->shutdown_error == 0) {
        world->shutdowns++;
        world->shutdown_mode = mode;
    }
    return world->shutdown_error;
}

/* ---- activity.h ---- */

static int activity_change(const char *what, const struct activity_caller *caller, const char *name)
{
    int error = change("%s %s of %d.%u, %u", what, name, (int)caller->pid, caller->pid_version,
                       (unsigned)caller->uid);

    return error != 0 ? error : strcmp(name, "due") == 0 ? 0 : ENOENT;
}

int activity_set(struct runtime *rt, const struct activity_caller *caller, const char *name,
                 const struct activity_criteria *criteria)
{
    (void)rt;
    if (criteria != NULL) {
        world->criteria = *criteria;
    }
    return activity_change(criteria != NULL ? "set" : "find", caller, name);
}

int activity_unset(struct runtime *rt, const struct activity_caller *caller, const char *name)
{
    (void)rt;
    return activity_change("unset", caller, name);
}

int activity_report(struct runtime *rt, const struct activity_caller *caller, const char *name,
                    enum activity_state state)
{
    (void)rt;
    world->activity = state;
    return activity_change("report", caller, name);
}

int activity_get(struct runtime *rt, const struct activity_caller *caller, const char *name,
                 struct activity_criteria *criteria, enum activity_state *state)
{
    (void)rt;
    (void)caller;
    *criteria = world->criteria;
    *state = world->activity;
    return strcmp(name, "due") == 0 ? 0 : ENOENT;
}

int activity_wait(struct runtime *rt, const struct activity_caller *caller,
                  struct activity_waiter *waiter)
{
    int error = activity_change("wait for", caller, "due");

    (void)rt;
    if (error != 0) {
        return error;
    }
    if (world->when == WAIT_NOW) {
        waiter->done(waiter, world->wait_error, world->wait_error == 0 ? "due" : NULL,
                     ACTIVITY_RUN);
    }
    else if (world->nnexts == WORLD_NEXTS) {
        abort();
    }
    else {
        world->nexts[world->nnexts++] = waiter;
    }
    return 0;
}

/* ---- events.h ---- */

static int events_change(const char *what, const struct events_caller *caller, const char *stream)
{
    return change("%s %s of %d.%u, %u", what, stream, (int)caller->pid, caller->pid_version,
                  (unsigned)caller->uid);
}

static void keep_plain(const unsigned char *bytes, size_t length)
{
    if (length > sizeof(world->plain)) {
        abort();
    }
    world->plain_length = bytes != NULL ? length : 0;
    if (bytes != NULL) {
        memcpy(world->plain, bytes, length);
    }
}

/* Two changes: the subscription 7 with what came last as its descriptor, and 5 is gone. */
void world_tell(struct world *w, int error)
{
    struct events_publisher_waiter *waiter = w->publisher;
    struct events_change changes[2];

    memset(changes, 0, sizeof(changes));
    changes[0].add = true;
    changes[0].token = 7;
    changes[0].descriptor = w->plain;
    changes[0].descriptor_length = w->plain_length;
    changes[0].uid = 501;
    changes[0].has_asid = !w->no_session;
    changes[0].asid = 100001;
    changes[1].token = 5;
    w->publisher = NULL;
    w->events_unsent = !waiter->done(waiter, error, error == 0 ? changes : NULL, error == 0 ? 2 : 0,
                                     error == 0, error == 0 ? 3 : 0);
}

void world_hand(struct world *w, int error)
{
    struct events_subscriber_waiter *waiter = w->subscriber;

    w->subscriber = NULL;
    w->events_unsent = !waiter->done(waiter, error, error == 0 ? "e1" : NULL,
                                     error == 0 && w->plain_length != 0 ? w->plain : NULL,
                                     error == 0 ? w->plain_length : 0, error == 0 ? 11 : 0);
}

int events_next(struct runtime *rt, const struct events_caller *caller, const char *stream,
                uint64_t after, struct events_publisher_waiter *waiter)
{
    int error = events_change("next", caller, stream);

    (void)rt;
    world->event_seen = after;
    if (error != 0) {
        return error;
    }
    if (world->publisher != NULL) {
        abort();
    }
    world->publisher = waiter;
    if (!world->events_wait) {
        world_tell(world, 0);
    }
    return 0;
}

int events_take(struct runtime *rt, const struct events_caller *caller, const char *stream,
                uint64_t handled, struct events_subscriber_waiter *waiter)
{
    int error = events_change("take", caller, stream);

    (void)rt;
    world->event_seen = handled;
    if (error != 0) {
        return error;
    }
    if (world->subscriber != NULL) {
        abort();
    }
    world->subscriber = waiter;
    if (!world->events_wait) {
        world_hand(world, 0);
    }
    return 0;
}

int events_fire(struct runtime *rt, const struct events_caller *caller, const char *stream,
                uint64_t token, const unsigned char *payload, size_t payload_length)
{
    (void)rt;
    world->event_token = token;
    keep_plain(payload, payload_length);
    return events_change("fire", caller, stream);
}

int events_set(struct runtime *rt, const struct events_caller *caller, const char *stream,
               const char *name, const unsigned char *descriptor, size_t descriptor_length)
{
    char what[EVENT_NAME_MAX + 8];

    (void)rt;
    keep_plain(descriptor, descriptor_length);
    (void)snprintf(what, sizeof(what), "%s %s in", descriptor != NULL ? "set" : "unset", name);
    return events_change(what, caller, stream);
}

int events_limit(struct runtime *rt, const struct events_caller *caller, const char *stream,
                 uint64_t queued)
{
    (void)rt;
    world->event_limit = queued;
    return events_change("limit", caller, stream);
}

void world_begin(struct world *w)
{
    memset(w, 0, sizeof(*w));
    world = w;
    fake_platform_init(&w->f);
    w->f.p.control_reply = take_reply;
    w->next_right = 1;
    w->pid = 4242;
    w->pid_version = 9;
    domain_begin(&w->system, DOMAIN_SYSTEM, 0, 0);
    domain_begin(&w->user, DOMAIN_USER, 501, 1);
    domain_begin(&w->gui, DOMAIN_GUI, 501, 2);
    domain_begin(&w->other, DOMAIN_USER, 502, 3);
    domain_begin(&w->client, DOMAIN_PID, 77, 4);
    for (size_t i = 0; i < 3; i++) {
        w->sets[i] = calloc(1, sizeof(*w->sets[i]));
        if (w->sets[i] == NULL) {
            abort();
        }
    }
    for (int i = 0; i < LIMIT_COUNT; i++) {
        w->limits[i] = (struct limit){.have_soft = true, .soft = 10 + i, .have_hard = true, -1};
    }
    w->rt.platform = &w->f.p;
    w->rt.mem = platform_alloc(&w->f.p);
    log_init(&w->rt.log, &w->f.p);
    w->rt.endpoints = endpoint_domain_create(&w->f.p);
    w->control = control_create(&w->rt);
    if (w->rt.endpoints == NULL || w->control == NULL) {
        abort();
    }
}

void world_end(struct world *w)
{
    struct domain *all[] = {&w->system, &w->user, &w->gui, &w->other, &w->client};

    w->f.fail_at = 0;
    control_destroy(w->control);
    world_answer(w, ECANCELED, 0);
    if (w->publisher != NULL) {
        world_tell(w, ECANCELED);
    }
    if (w->subscriber != NULL) {
        world_hand(w, ECANCELED);
    }
    for (size_t i = 0; i < 5; i++) {
        while (all[i]->services != NULL) {
            service_free(all[i]->services);
        }
    }
    for (size_t i = 0; i < 4; i++) {
        while (w->environments[i].count > 0) {
            w->rt.mem.free(w->rt.mem.ctx, w->environments[i].entries[--w->environments[i].count]);
        }
        w->rt.mem.free(w->rt.mem.ctx, w->environments[i].entries);
    }
    for (size_t i = 0; i < 3; i++) {
        free(w->sets[i]->entries);
        free(w->sets[i]);
    }
    endpoint_domain_destroy(w->rt.endpoints);
    CHECK_INT(w->f.live, 0);
    CHECK_INT(w->nanswered, w->next_right - 1);
    free(w->bytes);
    fake_platform_free(&w->f);
    world = NULL;
}

struct service *world_service(struct world *w, struct domain *domain, const char *label)
{
    struct service *s = calloc(1, sizeof(*s));

    if (s == NULL) {
        abort();
    }
    (void)snprintf(s->def.label, sizeof(s->def.label), "%s", label);
    s->id = ++w->next_id;
    s->domain = domain;
    s->previous = domain->last;
    if (domain->last != NULL) {
        domain->last->next = s;
    }
    else {
        domain->services = s;
    }
    domain->last = s;
    domain->count++;
    return s;
}

void world_name(struct world *w, struct service *service, const char *name)
{
    struct mach_service_def *names;
    size_t n = service->def.nmach_services;

    names = realloc(service->def.mach_services, (n + 1) * sizeof(*names));
    if (names == NULL) {
        abort();
    }
    memset(&names[n], 0, sizeof(names[n]));
    (void)snprintf(names[n].name, sizeof(names[n].name), "%s", name);
    service->def.mach_services = names;
    service->def.nmach_services++;
    (void)endpoint_add_owner(w->rt.endpoints, service->id, service->def.label,
                             service->domain->scope);
    (void)endpoint_add_service(w->rt.endpoints, service->id, service->def.label, false, name, false,
                               false);
}

control_reply_t world_send(struct world *w, const unsigned char *bytes, size_t length, uid_t euid,
                           uint64_t scope)
{
    struct control_request request = {.bytes = bytes,
                                      .length = length,
                                      .euid = euid,
                                      .pid = w->pid,
                                      .token = {[7] = w->pid_version},
                                      .scope = scope,
                                      .reply = w->next_right++};

    w->call[0] = '\0';
    w->lookups = 0;
    control_handle(w->control, &request);
    return request.reply;
}

void world_answer(struct world *w, int error, pid_t pid)
{
    while (w->nservices > 0) {
        struct service_waiter *waiter = w->services[--w->nservices];

        waiter->done(waiter, error, pid);
    }
    while (w->noverrides > 0) {
        struct override_waiter *waiter = w->overrides[--w->noverrides];

        waiter->done(waiter, error);
    }
    while (w->nnexts > 0) {
        struct activity_waiter *waiter = w->nexts[--w->nnexts];

        waiter->done(waiter, error, error == 0 ? "due" : NULL, ACTIVITY_RUN);
    }
}
