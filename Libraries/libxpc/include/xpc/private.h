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

/* The audit token of the last accepted message; INVALID_AUDIT_TOKEN_VALUE before any. */
XPC_EXPORT void xpc_connection_get_audit_token(xpc_connection_t connection, audit_token_t *token);

/* Whether the process is signed to run in the App Sandbox. */
XPC_EXPORT bool _xpc_runtime_is_app_sandboxed(void);

XPC_END_DECLS

#endif /* __XPC_PRIVATE_H__ */
