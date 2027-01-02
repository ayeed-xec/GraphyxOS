/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * A client process that looks up an XPC service in a bundle gets a domain of
 * its own, and the service runs there for it alone (Docs/spec/launchd.md, "The
 * per-process domain", ADR-257). What a request says is a name and a path;
 * everything else comes from its audit token and from the kernel.
 */

#include "process.h"

#include "activity.h"

#include "manage.h"
#include "platform.h"
#include "sockets.h"
#include "usage.h"

#include <errno.h>
#include <string.h>

/* Each can stop CLIENT_SERVICES_MAX services. */
#define CLIENT_TURN_BUDGET 32

/* Where an audit token has its fields (Kernel/xnu, set_security_token). */
enum token_field {
    TOKEN_EUID = 1,
    TOKEN_EGID = 2,
    TOKEN_PID_VERSION = 7,
};

struct private_domain {
    struct domain domain; /* first: the runtime knows it by this */
    bool limit_logged;
};

struct private_service {
    struct service service; /* first: domain_remove frees it by this */
    /*
     * The client when it asked for the service. A process that gave up its
     * privileges since then gets neither this service nor a new one with them.
     */
    struct client client;
};

static struct private_service *private_of(const struct service *svc)
{
    return (struct private_service *)(uintptr_t)svc;
}

static struct domain *find_client(const struct runtime *rt, pid_t pid)
{
    return MAP_ENTRY(map_first(&rt->clients, (uint64_t)pid), struct domain, by_client);
}

/* Takes the domain out of the index: no request reaches it from now on. */
static void end_domain(struct runtime *rt, struct domain *domain)
{
    map_remove(&rt->clients, &domain->by_client);
    domain->ended = true;
}

/*
 * Destroys the names and stops the services. The domain is freed with its last
 * service, which can be before this returns.
 */
static void close_domain(struct runtime *rt, struct domain *domain, uint64_t now_ms)
{
    struct service *svc = domain->services;
    struct event_arg arg;

    end_domain(rt, domain);
    memset(&arg, 0, sizeof(arg));
    arg.now_ms = now_ms;
    while (svc != NULL) {
        struct service *next = svc->next;

        endpoint_remove_owner(rt->endpoints, svc->id);
        (void)runtime_event(rt, svc, EV_REMOVE, &arg);
        svc = next;
    }
}

void process_gone(struct runtime *rt, pid_t pid, uint64_t now_ms)
{
    struct domain *domain = find_client(rt, pid);

    if (domain != NULL) {
        close_domain(rt, domain, now_ms);
    }
    activity_process_gone(rt, pid);
    /* An end that is still in the queue must not be taken for that of the next process. */
    rt->platform->client_unwatch(rt->platform->ctx, pid);
}

/*
 * The domain of the process that sent the request. When the pid has another
 * version now, the process that had the domain is gone.
 */
static struct domain *domain_of(struct runtime *rt, const struct endpoint_request *req)
{
    const struct platform *p = rt->platform;
    struct domain *domain = find_client(rt, req->pid);

    if (domain != NULL && domain->client.pid_version != req->token[TOKEN_PID_VERSION]) {
        process_gone(rt, req->pid, p->clock_monotonic_ms(p->ctx));
        domain = NULL;
    }
    return domain;
}

/* Whether the client may still do itself what the service can do for it. */
static bool has_rights_of(const struct endpoint_request *req, const struct service *svc)
{
    const struct client *client = &private_of(svc)->client;

    return req->token[TOKEN_EUID] == 0 ||
           (req->token[TOKEN_EUID] == client->uid && req->token[TOKEN_EGID] == client->gid);
}

static uint64_t scope_of(void *ctx, const struct endpoint_request *req)
{
    struct domain *domain = domain_of(ctx, req);
    const struct service *svc = domain != NULL ? domain_find(domain, req->name) : NULL;

    return svc != NULL && has_rights_of(req, svc) ? domain->scope : 0;
}

/* The name goes into log lines, so it is one that a bundle identifier can be. */
static bool valid_service_name(const char *name)
{
    for (const unsigned char *c = (const unsigned char *)name; *c != '\0'; c++) {
        if (*c <= ' ' || *c > '~') {
            return false;
        }
    }
    return true;
}

static bool valid_bundle_path(const char *path)
{
    static const char suffix[] = ".xpc";
    size_t length = strnlen(path, BUNDLE_PATH_MAX);
    const char *component = path;
    size_t n = 0;

    if (length >= BUNDLE_PATH_MAX || path[0] != '/') {
        return false;
    }
    while (*component == '/') {
        component++;
        n = strcspn(component, "/");
        if (n == 0 || (n == 1 && component[0] == '.') ||
            (n == 2 && component[0] == '.' && component[1] == '.')) {
            return false;
        }
        component += n;
    }
    return n > sizeof(suffix) - 1 && strcmp(component - (sizeof(suffix) - 1), suffix) == 0;
}

static char *copy_string(const struct alloc *mem, const char *string)
{
    size_t size = strlen(string) + 1;
    char *copy = mem->alloc(mem->ctx, size);

    if (copy != NULL) {
        memcpy(copy, string, size);
    }
    return copy;
}

static void *alloc_zeroed(const struct alloc *mem, size_t size)
{
    void *object = mem->alloc(mem->ctx, size);

    if (object != NULL) {
        memset(object, 0, size);
    }
    return object;
}

/*
 * launchd starts services as root, so the kernel's limit on a user's processes
 * does not stop it. A quarter of that limit on top of it still leaves the
 * system processes to start its own jobs with.
 */
static unsigned user_limit(const struct runtime *rt, uid_t uid)
{
    const struct platform *p = rt->platform;
    unsigned processes = p->user_process_limit != NULL ? p->user_process_limit(p->ctx) : 0;

    if (uid == 0) {
        return ROOT_PRIVATE_SERVICES_MAX;
    }
    if (processes == 0 || processes / 4 > USER_PRIVATE_SERVICES_MAX) {
        return USER_PRIVATE_SERVICES_MAX;
    }
    return processes < 4 ? 1 : processes / 4;
}

/* Checks both limits, and logs the first time that a client or a user meets one. */
static bool within_limits(struct runtime *rt, struct domain *domain, struct usage *usage,
                          const struct endpoint_request *req)
{
    uid_t uid = req->token[TOKEN_EUID];
    unsigned user_max = user_limit(rt, uid);

    if (domain != NULL && domain->count >= CLIENT_SERVICES_MAX) {
        struct private_domain *pd = (struct private_domain *)domain;

        if (!pd->limit_logged) {
            pd->limit_logged = true;
            log_message_for(&rt->log, uid, LOG_ERROR, "pid %d: has %u XPC services; no more for it",
                            (int)req->pid, CLIENT_SERVICES_MAX);
        }
        return false;
    }
    if (usage != NULL && usage->private_services >= user_max) {
        if (!usage->services_logged) {
            usage->services_logged = true;
            log_message_for(&rt->log, uid, LOG_ERROR,
                            "user %u: has %u XPC services; no more for now", (unsigned)uid,
                            user_max);
        }
        return false;
    }
    return true;
}

static void describe_client(struct client *client, const struct endpoint_request *req)
{
    memset(client, 0, sizeof(*client));
    memcpy(client->token, req->token, sizeof(client->token));
    client->pid = req->pid;
    client->pid_version = req->token[TOKEN_PID_VERSION];
    client->uid = req->token[TOKEN_EUID];
    client->gid = req->token[TOKEN_EGID];
}

/* The path is the definition's from now on. */
static void init_service(struct private_service *ps, const char *name, char *path)
{
    struct definition def;

    memset(&def, 0, sizeof(def));
    strcpy(def.label, name);
    def.bundle_path = path;
    def.user_set = true;
    def.uid = ps->client.uid;
    def.group_set = true;
    def.gid = ps->client.gid;
    def.throttle_ms = DEFAULT_THROTTLE_MS;
    def.exit_timeout_ms = DEFAULT_EXIT_TIMEOUT_MS;
    def.start_burst = XPC_SERVICE_START_BURST;
    service_init(&ps->service, &def);
}

/*
 * Creates the service, and the domain when it is the client's first. All that
 * can fail comes before the first change that others can see.
 */
static int create_service(struct runtime *rt, struct domain *domain,
                          const struct endpoint_request *req, uint64_t *scope)
{
    const struct platform *p = rt->platform;
    const struct alloc *mem = &rt->mem;
    struct usage *usage = usage_find(rt, req->token[TOKEN_EUID]);
    struct private_domain *new_domain = NULL;
    struct private_service *ps;
    const char *why = NULL;
    char *path;
    uint64_t id;
    int result = BOOTSTRAP_NO_MEMORY;
    int error;

    if (!within_limits(rt, domain, usage, req)) {
        return BOOTSTRAP_NO_MEMORY;
    }
    ps = alloc_zeroed(mem, sizeof(*ps));
    path = copy_string(mem, req->path);
    if (domain == NULL) {
        new_domain = alloc_zeroed(mem, sizeof(*new_domain));
        domain = new_domain != NULL ? &new_domain->domain : NULL;
    }
    if (ps == NULL || path == NULL || domain == NULL) {
        goto fail;
    }

    describe_client(&ps->client, req);
    init_service(ps, req->name, path);
    if (usage_add(rt, &ps->service, ps->client.uid, &why) != 0) {
        goto fail;
    }
    error = p->client_watch(p->ctx, &ps->client);
    if (error != 0) {
        if (error == ESRCH) {
            process_gone(rt, req->pid, p->clock_monotonic_ms(p->ctx));
        }
        if (error != ENOMEM) {
            result = error == ESRCH ? BOOTSTRAP_NOT_PRIVILEGED : ENDPOINT_KERN_FAILURE;
        }
        goto fail;
    }
    if (new_domain != NULL) {
        domain->kind = DOMAIN_PID;
        domain->owner.pid = req->pid;
        domain->scope = rt->next_scope + 1;
        domain->client = ps->client;
        domain->client_scope = manage_domain_of_request(rt, req)->scope;
    }
    id = rt->next_service_id + 1;
    result = endpoint_add_owner(rt->endpoints, id, req->name, domain->scope);
    if (result == 0) {
        result = endpoint_add_service(rt->endpoints, id, req->name, ps->client.uid == 0, req->name,
                                      false, false);
    }
    if (result != 0) {
        endpoint_remove_owner(rt->endpoints, id);
        if (new_domain != NULL && !activity_watches(rt, req->pid)) {
            p->client_unwatch(p->ctx, req->pid);
        }
        goto fail;
    }

    if (new_domain != NULL) {
        rt->next_scope = domain->scope;
        map_insert(&rt->clients, mem, &domain->by_client, (uint64_t)req->pid);
    }
    domain_add(domain, mem, &ps->service);
    ps->service.id = rt->next_service_id = id;
    map_insert(&rt->services_by_id, mem, &ps->service.by_id, id);
    *scope = domain->scope;
    return 0;

fail:
    if (ps != NULL) {
        usage_remove(rt, &ps->service);
    }
    mem->free(mem->ctx, new_domain);
    mem->free(mem->ctx, path);
    mem->free(mem->ctx, ps);
    return result;
}

static int look_up_bundle(void *ctx, const struct endpoint_request *req, uint64_t *scope)
{
    struct runtime *rt = ctx;
    struct domain *domain;
    struct service *svc;

    if (!valid_service_name(req->name) || !valid_bundle_path(req->path)) {
        return ENDPOINT_KERN_INVALID_ARGUMENT;
    }
    if (rt->shutting_down) {
        return BOOTSTRAP_UNKNOWN_SERVICE;
    }
    domain = domain_of(rt, req);
    svc = domain != NULL ? domain_find(domain, req->name) : NULL;
    if (svc == NULL) {
        return create_service(rt, domain, req, scope);
    }
    if (svc->refused) {
        return BOOTSTRAP_UNKNOWN_SERVICE;
    }
    if (strcmp(svc->def.bundle_path, req->path) != 0 || !has_rights_of(req, svc)) {
        return BOOTSTRAP_NOT_PRIVILEGED;
    }
    *scope = domain->scope;
    return 0;
}

_Static_assert(JOB_SOCKETS_MAX <= ENDPOINT_SOCKETS_MAX, "one answer has all sockets of a job");

static int activate_socket(void *ctx, const struct endpoint_request *req,
                           bootstrap_port_t ports[ENDPOINT_SOCKETS_MAX], size_t *count)
{
    switch (sockets_activate(ctx, req->pid, req->name, ports, count)) {
    case 0:
        return 0;
    case ENOENT:
        return BOOTSTRAP_UNKNOWN_SERVICE;
    case EALREADY:
        return BOOTSTRAP_SERVICE_ACTIVE;
    case ENOMEM:
        return BOOTSTRAP_NO_MEMORY;
    default:
        return BOOTSTRAP_NOT_PRIVILEGED;
    }
}

void process_attach(struct runtime *rt)
{
    struct endpoint_clients clients = {
        .ctx = rt,
        .activate_socket = activate_socket,
    };

    manage_set_callbacks(&clients);
    if (rt->platform->client_watch != NULL) {
        clients.scope_of = scope_of;
        clients.look_up_bundle = look_up_bundle;
    }
    endpoint_set_clients(rt->endpoints, &clients);
}

bool process_client_ends(struct runtime *rt, uint64_t now_ms)
{
    const struct platform *p = rt->platform;

    if (p->next_client_end == NULL) {
        return false;
    }
    for (unsigned n = 0; n < CLIENT_TURN_BUDGET; n++) {
        pid_t pid = 0;

        if (p->next_client_end(p->ctx, &pid) <= 0) {
            return false;
        }
        process_gone(rt, pid, now_ms);
    }
    return true;
}

void process_close_all(struct runtime *rt, uint64_t now_ms)
{
    const struct platform *p = rt->platform;

    for (size_t i = 0; i < process_map_buckets(&rt->clients); i++) {
        struct map_node *node;

        while ((node = process_map_bucket(&rt->clients, i)) != NULL) {
            struct domain *domain = MAP_ENTRY(node, struct domain, by_client);

            p->client_unwatch(p->ctx, domain->client.pid);
            close_domain(rt, domain, now_ms);
        }
    }
}

void process_spawn_request(struct runtime *rt, const struct service *svc, struct spawn_request *req)
{
    const struct client *client = &private_of(svc)->client;
    const struct domain *outer = manage_parent(rt, svc->domain);

    /* It sees the names that its client sees. */
    req->bootstrap_port = outer->ended ? 0 : outer->port;

    req->bundle_path = svc->def.bundle_path;
    req->service_name = svc->def.label;
    req->client_token = client->token;
    req->client_changed_ids = client->changed_ids;
    req->groups = client->groups;
    req->ngroups = client->ngroups;
    req->groups_set = true;
}

void process_remove_service(struct runtime *rt, struct service *svc)
{
    const struct platform *p = rt->platform;
    struct domain *domain = svc->domain;

    domain_remove(domain, &rt->mem, svc);
    if (domain->count != 0) {
        return;
    }
    if (!domain->ended) {
        p->client_unwatch(p->ctx, domain->client.pid);
        end_domain(rt, domain);
    }
    domain_free(&rt->mem, domain);
    rt->mem.free(rt->mem.ctx, domain);
}
