/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * launchd, played: the event streams of Docs/spec/launchd.md as far as the library can see
 * them, in this process. It knows one job, which publishes every stream and subscribes to it.
 */

#ifndef SIDE_H
#define SIDE_H

#include <stdbool.h>
#include <stdint.h>
#include <xpc/xpc.h>

enum side_op { SIDE_NEXT, SIDE_FIRE, SIDE_TAKE, SIDE_SET, SIDE_LIMIT, SIDE_OPS };

void side_begin(void);
/* The number of failed checks: requests that still wait, and requests that were not right. */
int side_end(void);
/* In a child of fork(): the parent's threads do not wait here. */
void side_forked(void);
/* The uid and the audit session of the job itself, for what it sets with events-set. */
void side_own(uint32_t uid, int32_t asid);
/* From now on every request that waits or comes is answered with ECANCELED. */
void side_cancel_all(void);
/* Nobody is there: requests that wait and those that come get no answer. */
void side_close(void);

/* Requests that wait for their answer. */
int side_waiting(void);
/* Requests that came, of all kinds and of one kind for a stream. */
int side_requests(void);
int side_count(const char *stream, enum side_op op);
/* The kind of the first request for the stream, or SIDE_OPS. */
enum side_op side_first(const char *stream);
/* Changes of the stream that its publisher was not told yet. */
int side_pending(const char *stream);
/* Requests that did not have the form of the specification. */
int side_malformed(void);

/* A subscription of another job; returns its token. */
uint64_t side_subscribe(const char *stream, const char *name, xpc_object_t descriptor, uint32_t uid,
                        int32_t asid);
void side_unsubscribe(const char *stream, uint64_t token);
/* The publisher's process is a new one: it has seen nothing, and the old request is cancelled. */
void side_publisher_new(const char *stream);
/* The answers to events-next say `barrier` from now on, also when it was said. */
void side_barrier_always(const char *stream);
/* What events-next, events-take and events-fire are answered with; 0 for what the model does. */
void side_refuse(const char *stream, enum side_op op, int error);
/* Cancels the request of that kind which waits. */
void side_cancel(const char *stream, enum side_op op);
/* events-next or events-take is answered at once with nothing, so many times. */
void side_answer_nothing(const char *stream, enum side_op op, int times);
/* The subscriptions that come from now on are told to the publisher without uid and asid. */
void side_nameless(const char *stream);

/* An event for the job, as a publisher's events-fire makes one. */
void side_push(const char *stream, const char *name, xpc_object_t payload);
/* Events that wait, and the one handed out and not yet followed by the next events-take. */
int side_queued(const char *stream);
/* Answers to events-next or events-take that were given once more, to a request that did not name
 * them. */
int side_again(const char *stream, enum side_op op);
/* What events-limit set, or 0. */
uint64_t side_limit(const char *stream);
/* The job's own entry: a copy of its descriptor and its token, or NULL. */
xpc_object_t side_entry(const char *stream, const char *name, uint64_t *token);
int side_subscriptions(const char *stream);

/* One request; NULL for none that is answered. The answer is for xpc_release. */
xpc_object_t side_exchange(xpc_object_t request);

#endif /* SIDE_H */
