/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * Event streams (Docs/spec/launchd.md, "Event streams"; ADR-435 to ADR-437).
 *
 * A job publishes a stream (PublishesEvents), others say which of its events start them
 * (LaunchEvents, xpc_set_event). launchd keeps the subscriptions and the events that wait, and
 * both sides ask for what is theirs: nothing is ever sent unasked.
 *
 * A descriptor and a payload are kept and handed on as the bytes in which they came
 * (control_get_plain, control_encode_plist): launchd never reads what is in them.
 */

#ifndef LAUNCHD_EVENTS_H
#define LAUNCHD_EVENTS_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <sys/types.h>

#include "launchd.h"

#define EVENT_STREAM_NAME_MAX 128u /* bytes, without the end */
#define EVENT_NAME_MAX 512u
#define EVENT_VALUE_MAX 4096u /* a descriptor or a payload, as sent */
#define EVENT_VALUE_DEPTH 8u
#define PUBLISHER_STREAMS_MAX 8u
#define JOB_SUBSCRIPTIONS_MAX 64u
#define USER_SUBSCRIPTIONS_MAX 1024u
#define EVENT_QUEUE_MAX 64u     /* events of one stream that wait for one job */
#define EVENT_CHANGES_MAX 64u   /* in one answer, and of one stream in one turn */
#define EVENT_DELIVERIES_MAX 3u /* runs that may end on one event before it is dropped */

/* Who asks, from the audit token. */
struct events_caller {
    pid_t pid;
    uint32_t pid_version;
    uid_t uid;
};

/* One change of a stream, for its publisher. */
struct events_change {
    bool add; /* else the token is gone */
    uint64_t token;
    /* With add only; the bytes are launchd's and stay until the callback returns. */
    const unsigned char *descriptor;
    size_t descriptor_length;
    uid_t uid;     /* of the subscriber's domain */
    uint32_t asid; /* its audit session */
};

/* An events-next that waits. Called once, and may be freed then. */
struct events_publisher_waiter {
    struct events_publisher_waiter *next;
    struct events_publisher_waiter **link;
    pid_t pid;
    /*
     * error 0: count changes, and barrier when the publisher now knows all that were there.
     * False when the answer could not be sent: then the process was told nothing, and the
     * next request gets the same. With an error the result is not looked at.
     */
    bool (*done)(struct events_publisher_waiter *waiter, int error,
                 const struct events_change *changes, size_t count, bool barrier);
};

/* An events-take that waits. Called once, and may be freed then. */
struct events_subscriber_waiter {
    struct events_subscriber_waiter *next;
    struct events_subscriber_waiter **link;
    pid_t pid;
    /* False when the answer could not be sent: the event waits for the next request. */
    bool (*done)(struct events_subscriber_waiter *waiter, int error, const char *name,
                 const unsigned char *payload, size_t payload_length);
};

/* ---- definitions (domain.c, demand.c) ---- */

/*
 * Reads PublishesEvents and LaunchEvents of a property list into the definition. The stream of
 * activities is not an event stream and is left to activity.c. 0; ENOMEM; EINVAL, E2BIG or
 * ENOSPC with a line in the log when the property list must not be loaded. kind: only a job of
 * the system domain publishes.
 */
int events_parse(const struct platform *platform, struct log *log, enum domain_kind kind,
                 const struct plist *plist, struct definition *def);
void events_definition_free(const struct alloc *mem, struct definition *def);

/* ---- the life of a service (runtime.c, process.c) ---- */

/*
 * The service is registered: its streams are taken and its subscriptions count. EEXIST when
 * a stream has a publisher, ENOSPC over a limit of its user; nothing is changed then.
 */
int events_service_loaded(struct runtime *rt, struct service *svc);
/* It has a process now, or none any more. */
void events_service_changed(struct runtime *rt, struct service *svc);
/* It is about to be freed: its streams are free, its subscriptions are removals. */
void events_service_gone(struct runtime *rt, struct service *svc);
/*
 * Whether events wait for it. While they do and it has no process, it is started as for a
 * socket or a timer, in the next turn of the loop and under its throttle.
 */
bool events_wanted(const struct runtime *rt, const struct service *svc);
void events_timer(struct runtime *rt, struct timer *timer, uint64_t now_ms);
void events_free(struct runtime *rt);

/* ---- the requests (control.c) ---- */

/*
 * Each knows the caller's job by the audit token. EPERM: the caller is not the main process of
 * a job, or not the publisher of the stream. They take a waiter when they return 0; the older
 * waiter of the same process and stream is answered with ECANCELED.
 */
int events_next(struct runtime *rt, const struct events_caller *caller, const char *stream,
                struct events_publisher_waiter *waiter);
/* ESRCH, ENOBUFS, ESHUTDOWN, ENOMEM; the payload is copied. */
int events_fire(struct runtime *rt, const struct events_caller *caller, const char *stream,
                uint64_t token, const unsigned char *payload, size_t payload_length);
int events_limit(struct runtime *rt, const struct events_caller *caller, const char *stream,
                 uint64_t queued);
int events_take(struct runtime *rt, const struct events_caller *caller, const char *stream,
                struct events_subscriber_waiter *waiter);
/* descriptor NULL removes the entry. ENOSPC, ENOMEM; the descriptor is copied. */
int events_set(struct runtime *rt, const struct events_caller *caller, const char *stream,
               const char *name, const unsigned char *descriptor, size_t descriptor_length);

#endif
