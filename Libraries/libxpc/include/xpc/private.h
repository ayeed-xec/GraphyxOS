/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * <xpc/private.h>: the libxpc entries outside the public interface that
 * libSystem's members call (Docs/spec/libxpc.md, "Private interface").
 */

#ifndef __XPC_PRIVATE_H__
#define __XPC_PRIVATE_H__

#include <errno.h>
#include <mach/mach.h>
#include <xpc/xpc.h>

XPC_BEGIN_DECLS

/* The object an XML or binary property list describes, or NULL if `data` is
 * not one. */
XPC_EXPORT xpc_object_t xpc_create_from_plist(const void *data, size_t length);

/* A synchronous line to a Mach service: one dictionary there, one back. */
typedef xpc_object_t xpc_pipe_t;

#define XPC_PIPE_PRIVILEGED (1ull << 0)
#define XPC_PIPE_USE_SYNC_IPC_OVERRIDE (1ull << 1)
#define XPC_PIPE_PROPAGATE_QOS (1ull << 2)
/* Ours: requests are always inside the message, however large. Ports in one are EINVAL. */
#define XPC_PIPE_INSIDE (1ull << 63)

/* NULL when launchd knows no such service. xpc_release() ends the pipe. */
XPC_EXPORT xpc_pipe_t xpc_pipe_create(const char *name, uint64_t flags);
/* A pipe to whoever receives on `port`, with a send right of its own; NULL for a dead one. */
XPC_EXPORT xpc_pipe_t xpc_pipe_create_from_port(mach_port_t port, uint64_t flags);
/*
 * Sends `message` and waits for the answer, which the caller releases. Returns
 * 0, EPIPE when the service or the pipe is gone, or another errno value.
 */
XPC_EXPORT int xpc_pipe_routine(xpc_pipe_t pipe, xpc_object_t message, xpc_object_t *reply);
/* Every later routine on the pipe returns EPIPE. */
XPC_EXPORT void xpc_pipe_invalidate(xpc_pipe_t pipe);

/* Whether the process is signed to run in the App Sandbox. */
XPC_EXPORT bool _xpc_runtime_is_app_sandboxed(void);

/*
 * The publisher of an event stream (Docs/spec/launchd.md, "Event streams"). These calls are in
 * no public header of Apple; their names and types are those with which Apple's published
 * daemons call them (Services/Libnotify/notifyd). Only the job whose property list names the
 * stream in PublishesEvents gets anything from them.
 */
typedef struct _xpc_event_publisher_s *xpc_event_publisher_t;

typedef enum {
    XPC_EVENT_PUBLISHER_ACTION_ADD = 0,         /* a subscription: token and descriptor */
    XPC_EVENT_PUBLISHER_ACTION_REMOVE,          /* the token is gone; descriptor is NULL */
    XPC_EVENT_PUBLISHER_ACTION_INITIAL_BARRIER, /* all that were there before are known */
} xpc_event_publisher_action_t;

typedef void (^xpc_event_publisher_handler_t)(xpc_event_publisher_action_t action,
                                              uint64_t event_token, xpc_object_t descriptor);
typedef void (^xpc_event_publisher_error_handler_t)(int error);

/* Never NULL. Nothing happens before xpc_event_publisher_activate. */
XPC_EXPORT xpc_event_publisher_t xpc_event_publisher_create(const char *stream,
                                                            dispatch_queue_t queue);
XPC_EXPORT void xpc_event_publisher_set_handler(xpc_event_publisher_t publisher,
                                                xpc_event_publisher_handler_t handler);
/* Called with an errno value when launchd refuses the stream; nothing more comes then. */
XPC_EXPORT void xpc_event_publisher_set_error_handler(xpc_event_publisher_t publisher,
                                                      xpc_event_publisher_error_handler_t handler);
/* How many events may wait for one subscriber; launchd's own number is the most. */
XPC_EXPORT void xpc_event_publisher_set_throttling(xpc_event_publisher_t publisher,
                                                   uint32_t queued);
XPC_EXPORT void xpc_event_publisher_activate(xpc_event_publisher_t publisher);
/*
 * Sends the payload, a dictionary of plain values, to the subscription. 0; ESRCH when the
 * token is gone; ENOBUFS when that subscriber's queue is full and the event is not kept;
 * another errno value. It asks launchd and waits for its answer.
 */
XPC_EXPORT int xpc_event_publisher_fire(xpc_event_publisher_t publisher, uint64_t event_token,
                                        xpc_object_t payload);
/* The same: no importance goes with an event on GRAPHYX. */
XPC_EXPORT int xpc_event_publisher_fire_noboost(xpc_event_publisher_t publisher,
                                                uint64_t event_token, xpc_object_t payload);
/* The audit session and the uid of a subscription the handler was told of; -1 for a token it was
 * not. */
XPC_EXPORT int /* au_asid_t */
xpc_event_publisher_get_subscriber_asid(xpc_event_publisher_t publisher, uint64_t event_token);
XPC_EXPORT uid_t xpc_event_publisher_get_subscriber_uid(xpc_event_publisher_t publisher,
                                                        uint64_t event_token);

XPC_END_DECLS

#endif /* __XPC_PRIVATE_H__ */
