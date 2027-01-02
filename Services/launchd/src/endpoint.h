/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * Kernel-free bootstrap namespace and service endpoint state
 * (Docs/spec/launchd.md, "Mach services and the bootstrap server").
 *
 * Names live in a dynamic hash table with no fixed limit. Every port
 * operation goes through the platform hooks, so the host suite runs the same
 * state rules with fake ports, fake messages and fake notifications.
 */

#ifndef LAUNCHD_ENDPOINT_H
#define LAUNCHD_ENDPOINT_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <sys/types.h>

#include "platform.h"

#define ENDPOINT_NAME_MAX 128

/* bootstrap_priv.h error values. */
#define BOOTSTRAP_NOT_PRIVILEGED 1100
#define BOOTSTRAP_UNKNOWN_SERVICE 1101
#define BOOTSTRAP_SERVICE_ACTIVE 1102
#define BOOTSTRAP_BAD_COUNT 1103
#define BOOTSTRAP_NO_MEMORY 1104
#define BOOTSTRAP_NO_CHILDREN 1105

/* kern_return.h plain values, kept kernel-free for the host suite. */
#define ENDPOINT_KERN_SUCCESS 0
#define ENDPOINT_KERN_INVALID_ARGUMENT 4
#define ENDPOINT_KERN_FAILURE 5

/* bootstrap_priv.h flag bits, word for word: mach.c includes both headers, and a
 * difference does not compile. */
#define BOOTSTRAP_PER_PID_SERVICE (1 << 0)
#define BOOTSTRAP_PRIVILEGED_SERVER (1 << 3)

/* The name of the system domain's port. */
#define SYSTEM_DOMAIN_NAME "com.apple.xpc.launchd.domain.system"

/* vproc_priv.h key defined by Docs/spec/vproc-priv.md. */
#define VPROC_GSK_IS_MANAGED 5

enum endpoint_state {
    ENDPOINT_HELD,    /* launchd holds the receive right */
    ENDPOINT_MOVED,   /* a checked-in job holds the receive right */
    ENDPOINT_RETURNED /* the notification brought the right back */
};

/* Who a name belongs to: one service, and the process it runs now. */
struct endpoint_owner {
    struct map_node by_id;
    struct map_node by_pid; /* while pid is not 0 */
    uint64_t id;
    uint64_t scope; /* the namespace its names are in; 0 is the system's */
    pid_t pid;      /* its live process, or 0 */
    bool privileged;
    struct endpoint *endpoints;
    char label[LABEL_MAX];
};

struct endpoint {
    char name[ENDPOINT_NAME_MAX];
    struct endpoint_owner *owner;
    struct endpoint *owner_next;
    struct endpoint **owner_link;
    struct map_node by_name;
    struct map_node by_port; /* while port is not 0 */
    struct map_node by_notify;
    struct endpoint *ready_next;
    struct endpoint **ready_link; /* NULL when it is not in the ready queue */

    bool privileged;
    bool hide_until_check_in;
    bool reset_at_close;
    bool registered;
    bool visible;
    bool pending_start;
    bool notification_armed;

    enum endpoint_state state;
    bootstrap_port_t port;
    bootstrap_port_t notify_port;
};

struct endpoint_domain;

enum endpoint_routine {
    ENDPOINT_ROUTINE_CHECK_IN,
    ENDPOINT_ROUTINE_REGISTER,
    ENDPOINT_ROUTINE_LOOK_UP,
    ENDPOINT_ROUTINE_PARENT,
    ENDPOINT_ROUTINE_SWAP_INTEGER,
    ENDPOINT_ROUTINE_SWITCH_SESSION,
    ENDPOINT_ROUTINE_LOOK_UP_BUNDLE,
    ENDPOINT_ROUTINE_ACTIVATE_SOCKET, /* endpoint_activate_socket alone */
};

struct endpoint_request {
    enum endpoint_routine routine;
    pid_t pid; /* from the audit token */
    uid_t euid;
    bool kernel;       /* all-zero audit token */
    uint32_t token[8]; /* the audit token itself */
    uint64_t domain;   /* scope of the domain whose bootstrap port it came on */
    const char *name;
    const char *path; /* LOOK_UP_BUNDLE */
    uint64_t flags;
    int32_t target;
    bool has_port;
    bootstrap_port_t port;
    int in_key;
    int out_key;
    int64_t in_value;
};

enum endpoint_reply_kind {
    ENDPOINT_REPLY_NONE,
    ENDPOINT_REPLY_MOVE_RECEIVE,
    ENDPOINT_REPLY_SEND,
};

struct endpoint_reply {
    enum endpoint_reply_kind kind;
    bootstrap_port_t port;
    int64_t value;
};

enum endpoint_action_kind {
    ENDPOINT_ACTION_NONE,
    ENDPOINT_ACTION_START,
};

struct endpoint_action {
    enum endpoint_action_kind kind;
    uint64_t owner_id;
    char label[LABEL_MAX];
    bootstrap_port_t port;
};

struct endpoint_domain *endpoint_domain_create(const struct platform *p);
void endpoint_domain_destroy(struct endpoint_domain *d);

/* The domains between a caller's private one and the system: gui and user. */
#define ENDPOINT_DOMAINS_MAX 2

/* The rights in one answer to launch_activate_socket. */
#define ENDPOINT_SOCKETS_MAX 64

/*
 * What the names of other domains than the system's need from the runtime. scope_of
 * returns the scope of the caller's private domain, 0 when it has none. domains_of
 * gives the scopes of the domain the request came to and of its parents, but the
 * system's, inner first, and returns how many; none for a caller that may not use
 * that domain. parent_port and session_port give the bootstrap port of the parent
 * domain, and of the user's background domain. look_up_bundle makes
 * sure that the domain has the service and sets *scope, or returns a bootstrap
 * error; the look-up itself is then done here. activate_socket gives up to
 * ENDPOINT_SOCKETS_MAX send rights, or a bootstrap error and none.
 */
struct endpoint_clients {
    void *ctx;
    uint64_t (*scope_of)(void *ctx, const struct endpoint_request *req);
    int (*look_up_bundle)(void *ctx, const struct endpoint_request *req, uint64_t *scope);
    size_t (*domains_of)(void *ctx, const struct endpoint_request *req,
                         uint64_t scopes[ENDPOINT_DOMAINS_MAX]);
    int (*parent_port)(void *ctx, const struct endpoint_request *req, bootstrap_port_t *port);
    int (*session_port)(void *ctx, const struct endpoint_request *req, bootstrap_port_t *port);
    int (*activate_socket)(void *ctx, const struct endpoint_request *req,
                           bootstrap_port_t ports[ENDPOINT_SOCKETS_MAX], size_t *count);
};

void endpoint_set_clients(struct endpoint_domain *d, const struct endpoint_clients *clients);

/* The names of an owner, from one to the next by owner_next. */
const struct endpoint *endpoint_first_of(const struct endpoint_domain *d, uint64_t owner_id);
/*
 * Creates the owner of names in a scope. The calls below create one in the
 * system's scope for an id they do not know. It lives until
 * endpoint_remove_owner.
 */
int endpoint_add_owner(struct endpoint_domain *d, uint64_t owner_id, const char *label,
                       uint64_t scope);
int endpoint_add_service(struct endpoint_domain *d, uint64_t owner_id, const char *owner_label,
                         bool privileged, const char *name, bool hide, bool reset);
int endpoint_add_child(struct endpoint_domain *d, uint64_t owner_id, pid_t pid, bool privileged);
void endpoint_drop_child(struct endpoint_domain *d, pid_t pid);
void endpoint_remove_owner(struct endpoint_domain *d, uint64_t owner_id);

int endpoint_message_event(struct endpoint_domain *d, bootstrap_port_t port);
int endpoint_notification(struct endpoint_domain *d, bootstrap_port_t notify_port,
                          enum bootstrap_event_kind kind, bool kernel);
int endpoint_reply_failed(struct endpoint_domain *d, bootstrap_port_t port);
void endpoint_reply_sent(struct endpoint_domain *d, bootstrap_port_t port);

int endpoint_request(struct endpoint_domain *d, const struct endpoint_request *req,
                     struct endpoint_reply *rep);
/* The sockets of the caller's job under req->name; the rights are the caller's of this. */
int endpoint_activate_socket(struct endpoint_domain *d, const struct endpoint_request *req,
                             bootstrap_port_t ports[ENDPOINT_SOCKETS_MAX], size_t *count);
bool endpoint_next_action(struct endpoint_domain *d, struct endpoint_action *out);
/* A name in the system's scope, and in any scope. */
struct endpoint *endpoint_find(struct endpoint_domain *d, const char *name);
struct endpoint *endpoint_find_in(struct endpoint_domain *d, uint64_t scope, const char *name);
size_t endpoint_count(const struct endpoint_domain *d);

#endif
