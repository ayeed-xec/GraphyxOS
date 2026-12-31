// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

#ifndef __XPC_CONNECTION_H__
#define __XPC_CONNECTION_H__

#include <dispatch/dispatch.h>
#include <sys/types.h>
#include <xpc/base.h>

XPC_BEGIN_DECLS

typedef void (^xpc_handler_t)(xpc_object_t event);
typedef void (*xpc_finalizer_t)(void *value);
typedef void (*xpc_connection_handler_t)(xpc_connection_t connection);

/* Flags of xpc_connection_create_mach_service(). */
#define XPC_CONNECTION_MACH_SERVICE_LISTENER (1ull << 0)
#define XPC_CONNECTION_MACH_SERVICE_PRIVILEGED (1ull << 1)

XPC_EXPORT xpc_connection_t xpc_connection_create(const char *name, dispatch_queue_t targetq);
XPC_EXPORT xpc_connection_t xpc_connection_create_mach_service(const char *name,
                                                               dispatch_queue_t targetq,
                                                               uint64_t flags);
XPC_EXPORT xpc_connection_t xpc_connection_create_from_endpoint(xpc_endpoint_t endpoint);
XPC_EXPORT const char *xpc_connection_get_name(xpc_connection_t connection);
XPC_EXPORT pid_t xpc_connection_get_pid(xpc_connection_t connection);
XPC_EXPORT uid_t xpc_connection_get_euid(xpc_connection_t connection);
XPC_EXPORT gid_t xpc_connection_get_egid(xpc_connection_t connection);
XPC_EXPORT void xpc_connection_set_event_handler(xpc_connection_t connection,
                                                 xpc_handler_t handler);
XPC_EXPORT void xpc_connection_set_target_queue(xpc_connection_t connection,
                                                dispatch_queue_t targetq);
XPC_EXPORT void xpc_connection_set_context(xpc_connection_t connection, void *context);
XPC_EXPORT void *xpc_connection_get_context(xpc_connection_t connection);
XPC_EXPORT void xpc_connection_set_finalizer_f(xpc_connection_t connection,
                                               xpc_finalizer_t finalizer);
XPC_EXPORT void xpc_connection_resume(xpc_connection_t connection);
XPC_EXPORT void xpc_connection_suspend(xpc_connection_t connection);
XPC_EXPORT void xpc_connection_activate(xpc_connection_t connection);
XPC_EXPORT void xpc_connection_cancel(xpc_connection_t connection);
XPC_EXPORT void xpc_connection_send_message(xpc_connection_t connection, xpc_object_t message);
XPC_EXPORT void xpc_connection_send_message_with_reply(xpc_connection_t connection,
                                                       xpc_object_t message,
                                                       dispatch_queue_t replyq,
                                                       xpc_handler_t handler);
XPC_EXPORT xpc_object_t xpc_connection_send_message_with_reply_sync(xpc_connection_t connection,
                                                                    xpc_object_t message);
XPC_EXPORT void xpc_connection_send_barrier(xpc_connection_t connection, dispatch_block_t barrier);
XPC_EXPORT char *xpc_connection_copy_invalidation_reason(xpc_connection_t connection);
/*
 * Runs an XPC service, or another program launchd starts for a name. `handler`
 * gets each new connection on the main queue. It gives the connection an event
 * handler and resumes it; until then what the client sent waits.
 */
XPC_EXPORT void xpc_main(xpc_connection_handler_t handler) __attribute__((noreturn));

XPC_END_DECLS

#endif
