/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * Kernel-free bootstrap namespace and service endpoint state
 * (Docs/spec/launchd.md, "Mach services and the bootstrap server").
 *
 * Nothing here calls Mach or touches the kernel. Every port action goes
 * through a platform hook, so the host suite exercises the same states,
 * death orders and allocation failures against a fake port model.
 */

#include <errno.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "endpoint.h"
#include "hash.h"

struct endpoint_domain {
    const struct platform *p;
    struct alloc mem;
    struct map names;
    struct map ports;
    struct map notify_ports;
    struct map owners;
    struct map children; /* owners with a live process, by its pid */
    size_t count;
    struct endpoint *ready; /* services to start, in the order they became ready */
    struct endpoint **ready_end;
    struct endpoint_clients clients;
};

static bool valid_name(const char *name)
{
    size_t len;

    if (name == NULL) {
        return false;
    }
    len = strlen(name);
    return len > 0 && len < ENDPOINT_NAME_MAX;
}

static int map_platform_error(int error)
{
    return error == ENOMEM ? BOOTSTRAP_NO_MEMORY : ENDPOINT_KERN_FAILURE;
}

static uint64_t endpoint_guard(const struct endpoint *ep)
{
    return (uint64_t)(uintptr_t)ep;
}

static struct endpoint *find_by_port(struct endpoint_domain *d, bootstrap_port_t port)
{
    return port == 0 ? NULL : MAP_ENTRY(map_first(&d->ports, port), struct endpoint, by_port);
}

static struct endpoint *find_by_notify(struct endpoint_domain *d, bootstrap_port_t notify_port)
{
    return notify_port == 0
               ? NULL
               : MAP_ENTRY(map_first(&d->notify_ports, notify_port), struct endpoint, by_notify);
}

static struct endpoint_owner *find_owner(const struct endpoint_domain *d, uint64_t id)
{
    return MAP_ENTRY(map_first(&d->owners, id), struct endpoint_owner, by_id);
}

static struct endpoint_owner *find_child(struct endpoint_domain *d, pid_t pid)
{
    return pid <= 0
               ? NULL
               : MAP_ENTRY(map_first(&d->children, (uint64_t)pid), struct endpoint_owner, by_pid);
}

static void set_ready(struct endpoint_domain *d, struct endpoint *ep, bool ready)
{
    if (ready == (ep->ready_link != NULL)) {
        return;
    }
    if (ready) {
        ep->ready_next = NULL;
        ep->ready_link = d->ready_end;
        *d->ready_end = ep;
        d->ready_end = &ep->ready_next;
        return;
    }
    *ep->ready_link = ep->ready_next;
    if (ep->ready_next != NULL) {
        ep->ready_next->ready_link = ep->ready_link;
    }
    else {
        d->ready_end = ep->ready_link;
    }
    ep->ready_next = NULL;
    ep->ready_link = NULL;
}

/*
 * Gives the endpoint its ports, or takes them (0, 0). A registered name's port
 * is a client's right, which no message event ever names.
 */
static void set_ports(struct endpoint_domain *d, struct endpoint *ep, bootstrap_port_t port,
                      bootstrap_port_t notify)
{
    if (ep->port != 0 && !ep->registered) {
        map_remove(&d->ports, &ep->by_port);
    }
    if (ep->notify_port != 0) {
        map_remove(&d->notify_ports, &ep->by_notify);
    }
    ep->port = port;
    ep->notify_port = notify;
    if (port != 0 && !ep->registered) {
        map_insert(&d->ports, &d->mem, &ep->by_port, port);
    }
    if (notify != 0) {
        map_insert(&d->notify_ports, &d->mem, &ep->by_notify, notify);
    }
}

static void release_endpoint_ports(struct endpoint_domain *d, struct endpoint *ep)
{
    if (ep->port == 0 && ep->notify_port == 0) {
        return;
    }
    if (ep->registered) {
        if (ep->notify_port != 0) {
            d->p->bootstrap_port_notify_release(d->p->ctx, ep->notify_port);
        }
        if (ep->port != 0) {
            d->p->bootstrap_port_release(d->p->ctx, ep->port);
        }
    }
    else if (ep->port != 0) {
        d->p->bootstrap_port_release(d->p->ctx, ep->port);
    }
    set_ports(d, ep, 0, 0);
}

/*
 * Gives a service that has no port a new one. ResetAtClose destroys the old
 * port first, so a failure leaves the name without a port; the next look-up or
 * check-in of the name tries again.
 */
static int renew_port(struct endpoint_domain *d, struct endpoint *ep)
{
    bootstrap_port_t port = 0;
    bootstrap_port_t notify = 0;
    int r;

    if (ep->port != 0) {
        return 0;
    }
    r = d->p->bootstrap_port_create(d->p->ctx, ep->name, endpoint_guard(ep), &port, &notify);
    if (r != 0) {
        return map_platform_error(r);
    }
    set_ports(d, ep, port, notify);
    return 0;
}

static void destroy_endpoint(struct endpoint_domain *d, struct endpoint *ep)
{
    set_ready(d, ep, false);
    map_remove(&d->names, &ep->by_name);
    *ep->owner_link = ep->owner_next;
    if (ep->owner_next != NULL) {
        ep->owner_next->owner_link = ep->owner_link;
    }
    d->count--;
    release_endpoint_ports(d, ep);
    d->p->free(d->p->ctx, ep);
}

static void evaluate(struct endpoint_domain *d, struct endpoint *ep)
{
    set_ready(d, ep,
              !ep->registered && ep->state != ENDPOINT_MOVED && ep->owner->pid == 0 &&
                  ep->pending_start);
}

static void insert_endpoint(struct endpoint_domain *d, struct endpoint *ep,
                            struct endpoint_owner *owner)
{
    ep->owner = owner;
    ep->owner_next = owner->endpoints;
    ep->owner_link = &owner->endpoints;
    if (ep->owner_next != NULL) {
        ep->owner_next->owner_link = &ep->owner_next;
    }
    owner->endpoints = ep;
    map_insert(&d->names, &d->mem, &ep->by_name, hash_string(owner->scope, ep->name));
    d->count++;
}

const struct endpoint *endpoint_first_of(const struct endpoint_domain *d, uint64_t owner_id)
{
    const struct endpoint_owner *owner = find_owner(d, owner_id);

    return owner != NULL ? owner->endpoints : NULL;
}

int endpoint_add_owner(struct endpoint_domain *d, uint64_t owner_id, const char *label,
                       uint64_t scope)
{
    struct endpoint_owner *owner;

    if (d == NULL) {
        return ENDPOINT_KERN_INVALID_ARGUMENT;
    }
    if (find_owner(d, owner_id) != NULL) {
        return 0;
    }
    owner = d->p->alloc(d->p->ctx, sizeof(*owner));
    if (owner == NULL) {
        return BOOTSTRAP_NO_MEMORY;
    }
    memset(owner, 0, sizeof(*owner));
    owner->id = owner_id;
    owner->scope = scope;
    if (label != NULL) {
        size_t n = strlen(label);

        if (n > sizeof(owner->label) - 1) {
            n = sizeof(owner->label) - 1;
        }
        memcpy(owner->label, label, n);
    }
    map_insert(&d->owners, &d->mem, &owner->by_id, owner_id);
    return 0;
}

struct endpoint_domain *endpoint_domain_create(const struct platform *p)
{
    struct endpoint_domain *d;

    if (p == NULL || p->alloc == NULL || p->free == NULL || p->realloc == NULL) {
        return NULL;
    }
    d = p->alloc(p->ctx, sizeof(*d));
    if (d == NULL) {
        return NULL;
    }
    memset(d, 0, sizeof(*d));
    d->p = p;
    d->mem = platform_alloc(p);
    d->ready_end = &d->ready;
    return d;
}

void endpoint_set_clients(struct endpoint_domain *d, const struct endpoint_clients *clients)
{
    d->clients = *clients;
}

void endpoint_domain_destroy(struct endpoint_domain *d)
{
    struct map_node *node;

    if (d == NULL) {
        return;
    }
    while ((node = map_any(&d->owners)) != NULL) {
        endpoint_remove_owner(d, node->key);
    }
    map_free(&d->names, &d->mem);
    map_free(&d->ports, &d->mem);
    map_free(&d->notify_ports, &d->mem);
    map_free(&d->owners, &d->mem);
    map_free(&d->children, &d->mem);
    d->p->free(d->p->ctx, d);
}

struct endpoint *endpoint_find_in(struct endpoint_domain *d, uint64_t scope, const char *name)
{
    struct map_node *node;

    if (d == NULL || !valid_name(name)) {
        return NULL;
    }
    for (node = map_first(&d->names, hash_string(scope, name)); node != NULL;
         node = map_next(node)) {
        struct endpoint *ep = MAP_ENTRY(node, struct endpoint, by_name);

        if (ep->owner->scope == scope && strcmp(ep->name, name) == 0) {
            return ep;
        }
    }
    return NULL;
}

struct endpoint *endpoint_find(struct endpoint_domain *d, const char *name)
{
    return endpoint_find_in(d, 0, name);
}

size_t endpoint_count(const struct endpoint_domain *d)
{
    return d == NULL ? 0 : d->count;
}

int endpoint_add_service(struct endpoint_domain *d, uint64_t owner_id, const char *owner_label,
                         bool privileged, const char *name, bool hide, bool reset)
{
    struct endpoint_owner *owner;
    struct endpoint *ep;
    bool new_owner;
    int r;

    if (d == NULL || !valid_name(name)) {
        return ENDPOINT_KERN_INVALID_ARGUMENT;
    }
    owner = find_owner(d, owner_id);
    if (endpoint_find_in(d, owner != NULL ? owner->scope : 0, name) != NULL) {
        return BOOTSTRAP_SERVICE_ACTIVE;
    }
    new_owner = owner == NULL;
    if (new_owner) {
        r = endpoint_add_owner(d, owner_id, owner_label, 0);
        if (r != 0) {
            return r;
        }
        owner = find_owner(d, owner_id);
    }
    ep = d->p->alloc(d->p->ctx, sizeof(*ep));
    if (ep == NULL) {
        r = BOOTSTRAP_NO_MEMORY;
        goto fail;
    }
    memset(ep, 0, sizeof(*ep));
    strcpy(ep->name, name);
    ep->privileged = privileged;
    ep->hide_until_check_in = hide;
    ep->reset_at_close = reset;
    ep->visible = !hide;
    ep->state = ENDPOINT_HELD;
    r = renew_port(d, ep);
    if (r != 0) {
        d->p->free(d->p->ctx, ep);
        goto fail;
    }
    insert_endpoint(d, ep, owner);
    return 0;

fail:
    if (new_owner) {
        endpoint_remove_owner(d, owner_id);
    }
    return r;
}

int endpoint_add_child(struct endpoint_domain *d, uint64_t owner_id, pid_t pid, bool privileged)
{
    struct endpoint_owner *owner;

    if (d == NULL || pid <= 0) {
        return ENDPOINT_KERN_INVALID_ARGUMENT;
    }
    if (find_child(d, pid) != NULL) {
        return 0;
    }
    owner = find_owner(d, owner_id);
    if (owner == NULL) {
        int r = endpoint_add_owner(d, owner_id, NULL, 0);

        if (r != 0) {
            return r;
        }
        owner = find_owner(d, owner_id);
    }
    if (owner->pid != 0) {
        map_remove(&d->children, &owner->by_pid);
    }
    owner->pid = pid;
    owner->privileged = privileged;
    map_insert(&d->children, &d->mem, &owner->by_pid, (uint64_t)pid);
    for (struct endpoint *ep = owner->endpoints; ep != NULL; ep = ep->owner_next) {
        if (ep->registered) {
            continue;
        }
        set_ready(d, ep, false);
        if (ep->state == ENDPOINT_RETURNED) {
            ep->state = ENDPOINT_HELD;
        }
    }
    return 0;
}

void endpoint_drop_child(struct endpoint_domain *d, pid_t pid)
{
    struct endpoint_owner *owner;
    struct endpoint *ep;

    if (d == NULL) {
        return;
    }
    owner = find_child(d, pid);
    if (owner == NULL) {
        return;
    }
    map_remove(&d->children, &owner->by_pid);
    owner->pid = 0;
    ep = owner->endpoints;
    while (ep != NULL) {
        struct endpoint *next = ep->owner_next;

        if (ep->registered) {
            destroy_endpoint(d, ep);
        }
        else {
            /* A port that is still away is decided when it comes back. */
            evaluate(d, ep);
        }
        ep = next;
    }
}

void endpoint_remove_owner(struct endpoint_domain *d, uint64_t owner_id)
{
    struct endpoint_owner *owner;

    if (d == NULL) {
        return;
    }
    owner = find_owner(d, owner_id);
    if (owner == NULL) {
        return;
    }
    while (owner->endpoints != NULL) {
        destroy_endpoint(d, owner->endpoints);
    }
    if (owner->pid != 0) {
        map_remove(&d->children, &owner->by_pid);
    }
    map_remove(&d->owners, &owner->by_id);
    d->p->free(d->p->ctx, owner);
}

int endpoint_message_event(struct endpoint_domain *d, bootstrap_port_t port)
{
    struct endpoint *ep;

    if (d == NULL) {
        return ENDPOINT_KERN_INVALID_ARGUMENT;
    }
    ep = find_by_port(d, port);
    if (ep == NULL) {
        return BOOTSTRAP_UNKNOWN_SERVICE;
    }
    if (ep->state == ENDPOINT_MOVED) {
        /* The job owns the right; an unread message is decided at return. */
        return 0;
    }
    ep->pending_start = true;
    evaluate(d, ep);
    return 0;
}

int endpoint_notification(struct endpoint_domain *d, bootstrap_port_t notify_port,
                          enum bootstrap_event_kind kind, bool kernel)
{
    struct endpoint *ep;
    int messages;

    if (d == NULL) {
        return ENDPOINT_KERN_INVALID_ARGUMENT;
    }
    if (!kernel) {
        return ENDPOINT_KERN_INVALID_ARGUMENT;
    }
    ep = find_by_notify(d, notify_port);
    if (ep == NULL) {
        return BOOTSTRAP_UNKNOWN_SERVICE;
    }
    switch (kind) {
    case BOOTSTRAP_EVENT_DESTROYED:
        if (ep->registered || ep->state != ENDPOINT_MOVED) {
            return 0;
        }
        ep->state = ENDPOINT_RETURNED;
        ep->notification_armed = false;
        if (ep->reset_at_close) {
            /*
             * launchd.plist(5): ResetAtClose destroys the old port so
             * clients holding send rights get a port-death notice, and
             * makes a new port under the same name before any look-up is
             * served. Queued messages belong to the destroyed port.
             */
            release_endpoint_ports(d, ep);
            ep->state = ENDPOINT_HELD;
            ep->pending_start = false;
            return renew_port(d, ep);
        }
        messages = d->p->bootstrap_port_has_messages(d->p->ctx, ep->port);
        if (messages < 0) {
            messages = 0;
        }
        if (messages > 0) {
            ep->pending_start = true;
        }
        evaluate(d, ep);
        return 0;
    case BOOTSTRAP_EVENT_NO_SENDERS:
        return 0;
    case BOOTSTRAP_EVENT_DEAD_NAME:
        if (!ep->registered) {
            return 0;
        }
        destroy_endpoint(d, ep);
        return 0;
    default:
        return ENDPOINT_KERN_INVALID_ARGUMENT;
    }
}

int endpoint_reply_failed(struct endpoint_domain *d, bootstrap_port_t port)
{
    struct endpoint *ep;

    if (d == NULL) {
        return ENDPOINT_KERN_INVALID_ARGUMENT;
    }
    ep = find_by_port(d, port);
    if (ep == NULL) {
        return BOOTSTRAP_UNKNOWN_SERVICE;
    }
    if (ep->state != ENDPOINT_MOVED) {
        return 0;
    }
    /*
     * The reply never reached the job: the caller has already taken the
     * original receive right back, so keep that port and its queued messages.
     */
    ep->state = ENDPOINT_HELD;
    ep->pending_start = false;
    evaluate(d, ep);
    return 0;
}

void endpoint_reply_sent(struct endpoint_domain *d, bootstrap_port_t port)
{
    struct endpoint *ep = find_by_port(d, port);

    if (ep == NULL) {
        return;
    }
    if (ep->state == ENDPOINT_MOVED) {
        ep->visible = true;
    }
}

static int handle_check_in(struct endpoint_domain *d, const struct endpoint_request *req,
                           struct endpoint_reply *rep)
{
    struct endpoint *ep;
    struct endpoint_owner *child;
    int r;

    if (req->kernel) {
        return BOOTSTRAP_NOT_PRIVILEGED;
    }
    if (!valid_name(req->name)) {
        return BOOTSTRAP_UNKNOWN_SERVICE;
    }
    child = find_child(d, req->pid);
    ep = endpoint_find_in(d, child != NULL ? child->scope : 0, req->name);
    if (ep == NULL || ep->registered) {
        return BOOTSTRAP_UNKNOWN_SERVICE;
    }
    if (child != ep->owner) {
        return BOOTSTRAP_NOT_PRIVILEGED;
    }
    if (ep->state == ENDPOINT_MOVED) {
        return BOOTSTRAP_SERVICE_ACTIVE;
    }
    r = renew_port(d, ep);
    if (r != 0) {
        return r;
    }
    if (!ep->notification_armed) {
        r = d->p->bootstrap_port_arm_check_in(d->p->ctx, ep->port, false);
        if (r != 0) {
            return map_platform_error(r);
        }
        ep->notification_armed = true;
    }
    ep->state = ENDPOINT_MOVED;
    ep->pending_start = false;
    set_ready(d, ep, false);
    rep->kind = ENDPOINT_REPLY_MOVE_RECEIVE;
    rep->port = ep->port;
    return 0;
}

static int handle_register(struct endpoint_domain *d, const struct endpoint_request *req)
{
    struct endpoint *ep;
    struct endpoint_owner *owner;
    bootstrap_port_t notify = 0;
    int r;

    if (req->kernel || req->euid != 0) {
        return BOOTSTRAP_NOT_PRIVILEGED;
    }
    if (!valid_name(req->name)) {
        return ENDPOINT_KERN_INVALID_ARGUMENT;
    }
    if (!req->has_port || req->port == 0) {
        return BOOTSTRAP_BAD_COUNT;
    }
    if (req->pid == 1) {
        r = endpoint_add_owner(d, 0, "launchd", 0);
        if (r != 0) {
            return r;
        }
        owner = find_owner(d, 0);
    }
    else {
        owner = find_child(d, req->pid);
        if (owner == NULL || !owner->privileged) {
            return BOOTSTRAP_NOT_PRIVILEGED;
        }
    }
    if (endpoint_find_in(d, owner->scope, req->name) != NULL) {
        return BOOTSTRAP_SERVICE_ACTIVE;
    }
    ep = d->p->alloc(d->p->ctx, sizeof(*ep));
    if (ep == NULL) {
        return BOOTSTRAP_NO_MEMORY;
    }
    memset(ep, 0, sizeof(*ep));
    strcpy(ep->name, req->name);
    ep->privileged = true;
    ep->registered = true;
    ep->visible = true;
    ep->state = ENDPOINT_HELD;

    r = d->p->bootstrap_port_notify_create(d->p->ctx, endpoint_guard(ep), &notify);
    if (r != 0) {
        d->p->free(d->p->ctx, ep);
        return map_platform_error(r);
    }
    r = d->p->bootstrap_port_arm_dead_name(d->p->ctx, req->port, notify);
    if (r != 0) {
        d->p->bootstrap_port_notify_release(d->p->ctx, notify);
        d->p->free(d->p->ctx, ep);
        return map_platform_error(r);
    }
    set_ports(d, ep, req->port, notify);
    insert_endpoint(d, ep, owner);
    return 0;
}

static int copy_send(struct endpoint_domain *d, bootstrap_port_t port, struct endpoint_reply *rep)
{
    bootstrap_port_t send = 0;
    int r = d->p->bootstrap_port_copy_send(d->p->ctx, port, &send);

    if (r != 0) {
        return map_platform_error(r);
    }
    if (send == 0) {
        return ENDPOINT_KERN_FAILURE;
    }
    rep->kind = ENDPOINT_REPLY_SEND;
    rep->port = send;
    return 0;
}

static int reply_with_send(struct endpoint_domain *d, struct endpoint *ep,
                           const struct endpoint_request *req, struct endpoint_reply *rep)
{
    int r;

    if (ep == NULL || !ep->visible) {
        return BOOTSTRAP_UNKNOWN_SERVICE;
    }
    if ((req->flags & BOOTSTRAP_PRIVILEGED_SERVER) != 0 && !ep->privileged) {
        return BOOTSTRAP_UNKNOWN_SERVICE;
    }
    r = renew_port(d, ep);
    return r != 0 ? r : copy_send(d, ep->port, rep);
}

/*
 * The caller's private domain, the domain it runs in, that one's parents, then the
 * system. A privileged look-up goes to the system alone, so that no other domain
 * hides a system name from it, and one that asks for a process's names sees the
 * caller's private ones only.
 */
static int handle_look_up(struct endpoint_domain *d, const struct endpoint_request *req,
                          struct endpoint_reply *rep)
{
    bool own_only = (req->flags & BOOTSTRAP_PER_PID_SERVICE) != 0 || req->target != 0;
    bool system_only = (req->flags & BOOTSTRAP_PRIVILEGED_SERVER) != 0 || req->kernel;
    struct endpoint *ep = NULL;
    uint64_t scope = 0;

    if (!valid_name(req->name) || (req->target != 0 && (req->kernel || req->target != req->pid))) {
        return BOOTSTRAP_UNKNOWN_SERVICE;
    }
    if (!system_only && d->clients.scope_of != NULL) {
        scope = d->clients.scope_of(d->clients.ctx, req);
    }
    if (scope != 0) {
        ep = endpoint_find_in(d, scope, req->name);
    }
    if (ep == NULL && !own_only && !system_only && d->clients.domains_of != NULL) {
        uint64_t scopes[ENDPOINT_DOMAINS_MAX];
        size_t n = d->clients.domains_of(d->clients.ctx, req, scopes);

        for (size_t i = 0; i < n && ep == NULL; i++) {
            ep = endpoint_find_in(d, scopes[i], req->name);
        }
    }
    if (ep == NULL && !own_only) {
        ep = endpoint_find(d, req->name);
    }
    return reply_with_send(d, ep, req, rep);
}

static int handle_look_up_bundle(struct endpoint_domain *d, const struct endpoint_request *req,
                                 struct endpoint_reply *rep)
{
    uint64_t scope = 0;
    int r;

    if (req->kernel || req->pid <= 1 || d->clients.look_up_bundle == NULL) {
        return BOOTSTRAP_NOT_PRIVILEGED;
    }
    if (!valid_name(req->name) || req->path == NULL) {
        return ENDPOINT_KERN_INVALID_ARGUMENT;
    }
    r = d->clients.look_up_bundle(d->clients.ctx, req, &scope);
    if (r != 0) {
        return r;
    }
    return reply_with_send(d, scope != 0 ? endpoint_find_in(d, scope, req->name) : NULL, req, rep);
}

/*
 * Only root gets the port of another domain: with it a process leaves its own.
 */
static int handle_domain_port(struct endpoint_domain *d, const struct endpoint_request *req,
                              int (*find)(void *ctx, const struct endpoint_request *req,
                                          bootstrap_port_t *port),
                              struct endpoint_reply *rep)
{
    bootstrap_port_t port = 0;
    int r;

    if (req->kernel || req->euid != 0 || find == NULL) {
        return BOOTSTRAP_NOT_PRIVILEGED;
    }
    r = find(d->clients.ctx, req, &port);
    return r != 0 ? r : copy_send(d, port, rep);
}

static int handle_swap_integer(struct endpoint_domain *d, const struct endpoint_request *req,
                               struct endpoint_reply *rep)
{
    if (req->in_key != 0 || req->in_value != 0) {
        return ENDPOINT_KERN_INVALID_ARGUMENT;
    }
    if (req->out_key != VPROC_GSK_IS_MANAGED) {
        return ENDPOINT_KERN_INVALID_ARGUMENT;
    }
    rep->kind = ENDPOINT_REPLY_NONE;
    rep->value = find_child(d, req->pid) != NULL ? 1 : 0;
    return 0;
}

int endpoint_request(struct endpoint_domain *d, const struct endpoint_request *req,
                     struct endpoint_reply *rep)
{
    memset(rep, 0, sizeof(*rep));
    if (d == NULL || req == NULL) {
        return ENDPOINT_KERN_INVALID_ARGUMENT;
    }
    switch (req->routine) {
    case ENDPOINT_ROUTINE_CHECK_IN:
        return handle_check_in(d, req, rep);
    case ENDPOINT_ROUTINE_REGISTER:
        return handle_register(d, req);
    case ENDPOINT_ROUTINE_LOOK_UP:
        return handle_look_up(d, req, rep);
    case ENDPOINT_ROUTINE_PARENT:
        return handle_domain_port(d, req, d->clients.parent_port, rep);
    case ENDPOINT_ROUTINE_SWAP_INTEGER:
        return handle_swap_integer(d, req, rep);
    case ENDPOINT_ROUTINE_SWITCH_SESSION:
        return handle_domain_port(d, req, d->clients.session_port, rep);
    case ENDPOINT_ROUTINE_LOOK_UP_BUNDLE:
        return handle_look_up_bundle(d, req, rep);
    case ENDPOINT_ROUTINE_ACTIVATE_SOCKET:
        break;
    }
    return ENDPOINT_KERN_INVALID_ARGUMENT;
}

int endpoint_activate_socket(struct endpoint_domain *d, const struct endpoint_request *req,
                             bootstrap_port_t ports[ENDPOINT_SOCKETS_MAX], size_t *count)
{
    *count = 0;
    if (d == NULL || req->kernel || req->pid <= 1 || d->clients.activate_socket == NULL) {
        return BOOTSTRAP_NOT_PRIVILEGED;
    }
    if (!valid_name(req->name)) {
        return ENDPOINT_KERN_INVALID_ARGUMENT;
    }
    return d->clients.activate_socket(d->clients.ctx, req, ports, count);
}

bool endpoint_next_action(struct endpoint_domain *d, struct endpoint_action *out)
{
    struct endpoint *ep;

    if (d == NULL || out == NULL || d->ready == NULL) {
        return false;
    }
    ep = d->ready;
    set_ready(d, ep, false);
    memset(out, 0, sizeof(*out));
    out->kind = ENDPOINT_ACTION_START;
    out->owner_id = ep->owner->id;
    out->port = ep->port;
    strcpy(out->label, ep->owner->label);
    return true;
}
