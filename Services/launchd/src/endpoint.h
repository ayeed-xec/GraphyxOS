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

/* bootstrap_priv.h flag bits. */
#define BOOTSTRAP_PRIVILEGED_SERVER 0x10000u
#define BOOTSTRAP_PER_PID_SERVICE 0x40000u

/* vproc_priv.h key defined by Docs/spec/vproc-priv.md. */
#define VPROC_GSK_IS_MANAGED 5

enum endpoint_state {
    ENDPOINT_HELD,    /* launchd holds the receive right */
    ENDPOINT_MOVED,   /* a checked-in job holds the receive right */
    ENDPOINT_RETURNED /* the notification brought the right back */
};

struct endpoint {
    char name[ENDPOINT_NAME_MAX];
    char owner_label[LABEL_MAX];
    uint64_t owner_id;
    struct endpoint *next;

    bool privileged;
    bool hide_until_check_in;
    bool reset_at_close;
    bool registered;
    bool visible;
    bool child_live;
    bool pending_start;
    bool start_delivered;
    bool notification_armed;
    bool ready_start;
    bool ready_stop;
    bool stop_sent;

    enum endpoint_state state;
    bootstrap_port_t port;
    bootstrap_port_t notify_port;
    pid_t child_pid;
    pid_t checked_in_pid;
};

struct endpoint_domain;

enum endpoint_routine {
    ENDPOINT_ROUTINE_CHECK_IN,
    ENDPOINT_ROUTINE_REGISTER,
    ENDPOINT_ROUTINE_LOOK_UP,
    ENDPOINT_ROUTINE_PARENT,
    ENDPOINT_ROUTINE_SWAP_INTEGER,
    ENDPOINT_ROUTINE_SWITCH_SESSION,
};

struct endpoint_request {
    enum endpoint_routine routine;
    pid_t pid; /* from the audit token */
    uid_t euid;
    bool kernel; /* all-zero audit token */
    const char *name;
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
    ENDPOINT_REPLY_SYSTEM,
};

struct endpoint_reply {
    enum endpoint_reply_kind kind;
    bootstrap_port_t port;
    int64_t value;
};

enum endpoint_action_kind {
    ENDPOINT_ACTION_NONE,
    ENDPOINT_ACTION_START,
    ENDPOINT_ACTION_STOP,
};

struct endpoint_action {
    enum endpoint_action_kind kind;
    uint64_t owner_id;
    pid_t pid;
    char label[LABEL_MAX];
    bootstrap_port_t port;
};

struct endpoint_domain *endpoint_domain_create(const struct platform *p);
void endpoint_domain_destroy(struct endpoint_domain *d);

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
bool endpoint_next_action(struct endpoint_domain *d, struct endpoint_action *out);
struct endpoint *endpoint_find(struct endpoint_domain *d, const char *name);
size_t endpoint_count(const struct endpoint_domain *d);

#endif
