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
/*
 * Bytes that the subscriptions of one uid and the events that wait for its jobs may hold
 * together, as launchd keeps them. The subscriptions alone cannot take more than 4.7 MiB.
 */
#define USER_EVENT_BYTES_MAX (16u * 1024u * 1024u)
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
    bool has_asid; /* launchd knows the audit session: only of the domain of a process */
    uint32_t asid;
};

/* An events-next that waits. Called once, and may be freed then. */
struct events_publisher_waiter {
    struct events_publisher_waiter *next;
    struct events_publisher_waiter **link;
    pid_t pid;
    /*
     * error 0: count changes, and barrier when the publisher now knows all that were there.
     * serial is the number of this answer, never 0: the answers of a stream to one process
     * count up from 1. launchd keeps what the answer holds until a request names the serial
     * (events_next, after); a request that does not gets the same answer with the same
     * serial. False when the answer could not be sent: then it is no answer, its serial is
     * not used, and the next request gets what there is then. With an error the result is
     * not looked at.
     */
    bool (*done)(struct events_publisher_waiter *waiter, int error,
                 const struct events_change *changes, size_t count, bool barrier, uint64_t serial);
};

/* An events-take that waits. Called once, and may be freed then. */
struct events_subscriber_waiter {
    struct events_subscriber_waiter *next;
    struct events_subscriber_waiter **link;
    pid_t pid;
    /*
     * id names the event, never 0 and never twice while launchd lives; the event has the
     * same id each time it is handed out. False when the answer could not be sent: the
     * event was not handed out and waits for the next request.
     */
    bool (*done)(struct events_subscriber_waiter *waiter, int error, const char *name,
                 const unsigned char *payload, size_t payload_length, uint64_t id);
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
 * waiter of the same process and stream is answered with ECANCELED. The main process is the
 * one with the pid that launchd started and the pid version of its first request: the
 * version is kept with the service for as long as it has that process.
 */
/*
 * after: the serial of the last answer that the process has taken in, or 0 for none. Only
 * that acknowledges the answer; any other number gets it again.
 */
int events_next(struct runtime *rt, const struct events_caller *caller, const char *stream,
                uint64_t after, struct events_publisher_waiter *waiter);
/*
 * ESRCH, ESHUTDOWN, ENOMEM; ENOBUFS when the queue of the job is full or the user of the job
 * has USER_EVENT_BYTES_MAX. The payload is copied.
 */
int events_fire(struct runtime *rt, const struct events_caller *caller, const char *stream,
                uint64_t token, const unsigned char *payload, size_t payload_length);
/*
 * EINVAL for 0; more than EVENT_QUEUE_MAX is that. It holds until the process of the
 * publisher ends: the next one has EVENT_QUEUE_MAX again.
 */
int events_limit(struct runtime *rt, const struct events_caller *caller, const char *stream,
                 uint64_t queued);
/*
 * handled: the id of the event that the process has handled, or 0 for none. The oldest
 * event of the job in the stream is dropped as handled only when it has this id and was
 * handed to this process. Any other number drops nothing, and the answer is the oldest event
 * again.
 */
int events_take(struct runtime *rt, const struct events_caller *caller, const char *stream,
                uint64_t handled, struct events_subscriber_waiter *waiter);
/*
 * descriptor NULL removes the entry, and is no error when there is none. The events that
 * wait for an entry which is removed or replaced are dropped with it, and the job is not
 * started for them; the one that the process was handed stays its own until it names it as
 * handled or ends. ENOSPC over a limit of the job or of its user, bytes among them; ENOMEM.
 * The descriptor is copied.
 */
int events_set(struct runtime *rt, const struct events_caller *caller, const char *stream,
               const char *name, const unsigned char *descriptor, size_t descriptor_length);

#endif
