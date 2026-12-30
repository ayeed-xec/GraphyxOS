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

struct child_entry {
    pid_t pid;
    uint64_t owner_id;
    bool privileged;
};

struct endpoint_domain {
    const struct platform *p;
    struct endpoint **buckets;
    size_t nbuckets;
    size_t count;
    struct child_entry *children;
    size_t nchildren;
    size_t children_cap;
};

static uint64_t hash_name(const char *name)
{
    uint64_t h = 1469598103934665603ULL;

    for (const unsigned char *c = (const unsigned char *)name; *c != '\0'; c++) {
        h ^= (uint64_t)*c;
        h *= 1099511628211ULL;
    }
    return h;
}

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
    if (port == 0) {
        return NULL;
    }
    for (size_t i = 0; i < d->nbuckets; i++) {
        for (struct endpoint *ep = d->buckets[i]; ep != NULL; ep = ep->next) {
            if (!ep->registered && ep->port == port) {
                return ep;
            }
        }
    }
    return NULL;
}

static struct endpoint *find_by_notify(struct endpoint_domain *d, bootstrap_port_t notify_port)
{
    if (notify_port == 0) {
        return NULL;
    }
    for (size_t i = 0; i < d->nbuckets; i++) {
        for (struct endpoint *ep = d->buckets[i]; ep != NULL; ep = ep->next) {
            if (ep->notify_port == notify_port) {
                return ep;
            }
        }
    }
    return NULL;
}

static struct child_entry *find_child(struct endpoint_domain *d, pid_t pid)
{
    if (pid <= 0) {
        return NULL;
    }
    for (size_t i = 0; i < d->nchildren; i++) {
        if (d->children[i].pid == pid) {
            return &d->children[i];
        }
    }
    return NULL;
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
    ep->port = 0;
    ep->notify_port = 0;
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
    ep->port = port;
    ep->notify_port = notify;
    return 0;
}

static void unlink_endpoint(struct endpoint_domain *d, struct endpoint *ep)
{
    size_t b = (size_t)(hash_name(ep->name) % d->nbuckets);
    struct endpoint **pp = &d->buckets[b];

    while (*pp != NULL) {
        if (*pp == ep) {
            *pp = ep->next;
            d->count--;
            return;
        }
        pp = &(*pp)->next;
    }
}

static void destroy_endpoint(struct endpoint_domain *d, struct endpoint *ep)
{
    unlink_endpoint(d, ep);
    release_endpoint_ports(d, ep);
    d->p->free(d->p->ctx, ep);
}

static void evaluate(struct endpoint *ep)
{
    if (ep->registered) {
        return;
    }
    if (ep->state == ENDPOINT_MOVED || ep->child_live) {
        return;
    }
    if (ep->pending_start) {
        ep->ready_start = true;
    }
}

static int ensure_capacity(struct endpoint_domain *d, int *error)
{
    size_t nb;
    struct endpoint **grown;

    if (d->nbuckets != 0 && (d->count + 1) * 4 <= d->nbuckets * 3) {
        return 0;
    }
    nb = d->nbuckets == 0 ? 16 : d->nbuckets * 2;
    grown = d->p->alloc(d->p->ctx, nb * sizeof(*grown));
    if (grown == NULL) {
        *error = BOOTSTRAP_NO_MEMORY;
        return -1;
    }
    memset(grown, 0, nb * sizeof(*grown));
    for (size_t i = 0; i < d->nbuckets; i++) {
        struct endpoint *ep = d->buckets[i];

        while (ep != NULL) {
            struct endpoint *next = ep->next;
            size_t b = (size_t)(hash_name(ep->name) % nb);

            ep->next = grown[b];
            grown[b] = ep;
            ep = next;
        }
    }
    if (d->buckets != NULL) {
        d->p->free(d->p->ctx, d->buckets);
    }
    d->buckets = grown;
    d->nbuckets = nb;
    return 0;
}

static int insert_endpoint(struct endpoint_domain *d, struct endpoint *ep, int *error)
{
    size_t b;

    if (ensure_capacity(d, error) != 0) {
        return -1;
    }
    b = (size_t)(hash_name(ep->name) % d->nbuckets);
    ep->next = d->buckets[b];
    d->buckets[b] = ep;
    d->count++;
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
    return d;
}

void endpoint_domain_destroy(struct endpoint_domain *d)
{
    if (d == NULL) {
        return;
    }
    for (size_t i = 0; i < d->nbuckets; i++) {
        struct endpoint *ep = d->buckets[i];

        while (ep != NULL) {
            struct endpoint *next = ep->next;

            release_endpoint_ports(d, ep);
            d->p->free(d->p->ctx, ep);
            ep = next;
        }
    }
    if (d->buckets != NULL) {
        d->p->free(d->p->ctx, d->buckets);
    }
    if (d->children != NULL) {
        d->p->free(d->p->ctx, d->children);
    }
    d->p->free(d->p->ctx, d);
}

struct endpoint *endpoint_find(struct endpoint_domain *d, const char *name)
{
    struct endpoint *ep;

    if (d == NULL || d->nbuckets == 0 || !valid_name(name)) {
        return NULL;
    }
    for (ep = d->buckets[hash_name(name) % d->nbuckets]; ep != NULL; ep = ep->next) {
        if (strcmp(ep->name, name) == 0) {
            return ep;
        }
    }
    return NULL;
}

size_t endpoint_count(const struct endpoint_domain *d)
{
    return d == NULL ? 0 : d->count;
}

int endpoint_add_service(struct endpoint_domain *d, uint64_t owner_id, const char *owner_label,
                         bool privileged, const char *name, bool hide, bool reset)
{
    struct endpoint *ep;
    bootstrap_port_t port = 0;
    bootstrap_port_t notify = 0;
    int error = 0;
    int r;

    if (d == NULL || !valid_name(name)) {
        return ENDPOINT_KERN_INVALID_ARGUMENT;
    }
    if (endpoint_find(d, name) != NULL) {
        return BOOTSTRAP_SERVICE_ACTIVE;
    }
    ep = d->p->alloc(d->p->ctx, sizeof(*ep));
    if (ep == NULL) {
        return BOOTSTRAP_NO_MEMORY;
    }
    memset(ep, 0, sizeof(*ep));
    strcpy(ep->name, name);
    if (owner_label != NULL) {
        size_t n = strlen(owner_label);
        if (n > sizeof(ep->owner_label) - 1) {
            n = sizeof(ep->owner_label) - 1;
        }
        memcpy(ep->owner_label, owner_label, n);
        ep->owner_label[n] = '\0';
    }
    ep->owner_id = owner_id;
    ep->privileged = privileged;
    ep->hide_until_check_in = hide;
    ep->reset_at_close = reset;
    ep->visible = !hide;
    ep->state = ENDPOINT_HELD;

    r = d->p->bootstrap_port_create(d->p->ctx, name, endpoint_guard(ep), &port, &notify);
    if (r != 0) {
        d->p->free(d->p->ctx, ep);
        return map_platform_error(r);
    }
    ep->port = port;
    ep->notify_port = notify;
    if (insert_endpoint(d, ep, &error) != 0) {
        release_endpoint_ports(d, ep);
        d->p->free(d->p->ctx, ep);
        return error;
    }
    return 0;
}

int endpoint_add_child(struct endpoint_domain *d, uint64_t owner_id, pid_t pid, bool privileged)
{
    struct child_entry *child;

    if (d == NULL || pid <= 0) {
        return ENDPOINT_KERN_INVALID_ARGUMENT;
    }
    if (find_child(d, pid) != NULL) {
        return 0;
    }
    if (d->nchildren == d->children_cap) {
        size_t cap = d->children_cap == 0 ? 8 : d->children_cap * 2;
        struct child_entry *grown = NULL;

        if (cap > SIZE_MAX / sizeof(*grown)) {
            return BOOTSTRAP_NO_MEMORY;
        }
        grown = d->p->realloc(d->p->ctx, d->children, cap * sizeof(*grown));
        if (grown == NULL) {
            return BOOTSTRAP_NO_MEMORY;
        }
        d->children = grown;
        d->children_cap = cap;
    }
    child = &d->children[d->nchildren++];
    child->pid = pid;
    child->owner_id = owner_id;
    child->privileged = privileged;

    for (size_t i = 0; i < d->nbuckets; i++) {
        for (struct endpoint *ep = d->buckets[i]; ep != NULL; ep = ep->next) {
            if (ep->registered || ep->owner_id != owner_id) {
                continue;
            }
            ep->child_live = true;
            ep->child_pid = pid;
            ep->checked_in_pid = 0;
            ep->start_delivered = false;
            ep->stop_sent = false;
            ep->ready_start = false;
            ep->ready_stop = false;
            if (ep->state == ENDPOINT_RETURNED) {
                ep->state = ENDPOINT_HELD;
            }
        }
    }
    return 0;
}

static void remove_registered_for_owner(struct endpoint_domain *d, uint64_t owner_id)
{
    for (size_t i = 0; i < d->nbuckets;) {
        struct endpoint *ep = d->buckets[i];
        bool removed = false;

        while (ep != NULL) {
            struct endpoint *next = ep->next;

            if (ep->registered && ep->owner_id == owner_id) {
                destroy_endpoint(d, ep);
                removed = true;
                break;
            }
            ep = next;
        }
        if (!removed) {
            i++;
        }
    }
}

void endpoint_drop_child(struct endpoint_domain *d, pid_t pid)
{
    struct child_entry *child;
    uint64_t owner_id;

    if (d == NULL) {
        return;
    }
    child = find_child(d, pid);
    if (child == NULL) {
        return;
    }
    owner_id = child->owner_id;
    *child = d->children[d->nchildren - 1];
    d->nchildren--;

    for (size_t i = 0; i < d->nbuckets; i++) {
        for (struct endpoint *ep = d->buckets[i]; ep != NULL; ep = ep->next) {
            if (ep->registered || ep->owner_id != owner_id || ep->child_pid != pid) {
                continue;
            }
            ep->child_live = false;
            ep->child_pid = 0;
            ep->checked_in_pid = 0;
            if (ep->state == ENDPOINT_RETURNED) {
                /* The notification already arrived; reaping unblocks it. */
                evaluate(ep);
            }
            else if (ep->state == ENDPOINT_HELD && ep->pending_start) {
                ep->ready_start = true;
            }
        }
    }
    remove_registered_for_owner(d, owner_id);
}

void endpoint_remove_owner(struct endpoint_domain *d, uint64_t owner_id)
{
    if (d == NULL) {
        return;
    }
    for (size_t i = 0; i < d->nbuckets;) {
        struct endpoint *ep = d->buckets[i];
        bool removed = false;

        while (ep != NULL) {
            struct endpoint *next = ep->next;

            if (ep->owner_id == owner_id) {
                destroy_endpoint(d, ep);
                removed = true;
                break;
            }
            ep = next;
        }
        if (!removed) {
            i++;
        }
    }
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
    evaluate(ep);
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
        ep->checked_in_pid = 0;
        ep->stop_sent = false;
        if (ep->reset_at_close) {
            /*
             * launchd.plist(5): ResetAtClose destroys the old port so
             * clients holding send rights get a port-death notice, and
             * makes a new port under the same name before any look-up is
             * served. Queued messages belong to the destroyed port.
             */
            d->p->bootstrap_port_release(d->p->ctx, ep->port);
            ep->port = 0;
            ep->notify_port = 0;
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
        evaluate(ep);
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
    ep->checked_in_pid = 0;
    ep->pending_start = false;
    evaluate(ep);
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
    struct child_entry *child;
    int r;

    if (req->kernel) {
        return BOOTSTRAP_NOT_PRIVILEGED;
    }
    if (!valid_name(req->name)) {
        return BOOTSTRAP_UNKNOWN_SERVICE;
    }
    ep = endpoint_find(d, req->name);
    if (ep == NULL || ep->registered) {
        return BOOTSTRAP_UNKNOWN_SERVICE;
    }
    child = find_child(d, req->pid);
    if (child == NULL || child->owner_id != ep->owner_id) {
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
    ep->checked_in_pid = req->pid;
    ep->pending_start = false;
    ep->start_delivered = false;
    ep->ready_start = false;
    ep->ready_stop = false;
    ep->stop_sent = false;
    ep->child_live = true;
    rep->kind = ENDPOINT_REPLY_MOVE_RECEIVE;
    rep->port = ep->port;
    return 0;
}

static int handle_register(struct endpoint_domain *d, const struct endpoint_request *req)
{
    struct endpoint *ep;
    struct child_entry *child;
    bootstrap_port_t notify = 0;
    uint64_t owner_id;
    int r;
    int error = 0;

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
        owner_id = 0;
    }
    else {
        child = find_child(d, req->pid);
        if (child == NULL || !child->privileged) {
            return BOOTSTRAP_NOT_PRIVILEGED;
        }
        owner_id = child->owner_id;
    }
    if (endpoint_find(d, req->name) != NULL) {
        return BOOTSTRAP_SERVICE_ACTIVE;
    }
    ep = d->p->alloc(d->p->ctx, sizeof(*ep));
    if (ep == NULL) {
        return BOOTSTRAP_NO_MEMORY;
    }
    memset(ep, 0, sizeof(*ep));
    strcpy(ep->name, req->name);
    ep->owner_id = owner_id;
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
    ep->port = req->port;
    ep->notify_port = notify;
    if (insert_endpoint(d, ep, &error) != 0) {
        release_endpoint_ports(d, ep);
        d->p->free(d->p->ctx, ep);
        return error;
    }
    return 0;
}

static int handle_look_up(struct endpoint_domain *d, const struct endpoint_request *req,
                          struct endpoint_reply *rep)
{
    struct endpoint *ep;
    bootstrap_port_t send = 0;
    int r;

    if (!valid_name(req->name)) {
        return BOOTSTRAP_UNKNOWN_SERVICE;
    }
    if ((req->flags & BOOTSTRAP_PER_PID_SERVICE) != 0 || req->target != 0) {
        return BOOTSTRAP_UNKNOWN_SERVICE;
    }
    ep = endpoint_find(d, req->name);
    if (ep == NULL) {
        return BOOTSTRAP_UNKNOWN_SERVICE;
    }
    if (!ep->visible) {
        return BOOTSTRAP_UNKNOWN_SERVICE;
    }
    if ((req->flags & BOOTSTRAP_PRIVILEGED_SERVER) != 0 && !ep->privileged) {
        return BOOTSTRAP_UNKNOWN_SERVICE;
    }
    r = renew_port(d, ep);
    if (r != 0) {
        return r;
    }
    r = d->p->bootstrap_port_copy_send(d->p->ctx, ep->port, &send);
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

static int handle_parent(struct endpoint_domain *d, const struct endpoint_request *req,
                         struct endpoint_reply *rep)
{
    (void)d;
    if (req->kernel || req->pid <= 0) {
        return BOOTSTRAP_NO_CHILDREN;
    }
    rep->kind = ENDPOINT_REPLY_SYSTEM;
    return 0;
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
        return handle_parent(d, req, rep);
    case ENDPOINT_ROUTINE_SWAP_INTEGER:
        return handle_swap_integer(d, req, rep);
    case ENDPOINT_ROUTINE_SWITCH_SESSION:
        return BOOTSTRAP_NOT_PRIVILEGED;
    }
    return ENDPOINT_KERN_INVALID_ARGUMENT;
}

bool endpoint_next_action(struct endpoint_domain *d, struct endpoint_action *out)
{
    if (d == NULL || out == NULL) {
        return false;
    }
    for (size_t i = 0; i < d->nbuckets; i++) {
        for (struct endpoint *ep = d->buckets[i]; ep != NULL; ep = ep->next) {
            if (ep->ready_start) {
                ep->ready_start = false;
                if (ep->registered || ep->state == ENDPOINT_MOVED || ep->child_live ||
                    !ep->pending_start) {
                    continue;
                }
                ep->start_delivered = true;
                memset(out, 0, sizeof(*out));
                out->kind = ENDPOINT_ACTION_START;
                out->owner_id = ep->owner_id;
                out->port = ep->port;
                strcpy(out->label, ep->owner_label);
                return true;
            }
            if (ep->ready_stop) {
                ep->ready_stop = false;
                if (ep->registered || ep->state != ENDPOINT_MOVED || ep->stop_sent) {
                    continue;
                }
                ep->stop_sent = true;
                memset(out, 0, sizeof(*out));
                out->kind = ENDPOINT_ACTION_STOP;
                out->owner_id = ep->owner_id;
                out->pid = ep->checked_in_pid;
                out->port = ep->port;
                strcpy(out->label, ep->owner_label);
                return true;
            }
        }
    }
    return false;
}
