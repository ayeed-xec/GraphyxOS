/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */
/*
 * Clean-room <xpc/private.h>: the libxpc private entries the tree calls.
 * libsystem_info's configuration_profile.c parses a binary plist into an xpc
 * object; libsystem_asl's asl_mt_shim.c talks to the messagetracer daemon
 * over a privileged xpc pipe. The pipe API is a known gap in libxpc
 * (Docs/spec/libxpc-exports.md); its flag values are GRAPHYX's own.
 */

#ifndef _XPC_PRIVATE_H_
#define _XPC_PRIVATE_H_

#include <errno.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <sys/cdefs.h>
#include <xpc/xpc.h>

__BEGIN_DECLS

xpc_object_t xpc_create_from_plist(const void *buffer, size_t length);

typedef void *xpc_pipe_t;

#define XPC_PIPE_PRIVILEGED (1ull << 0)
#define XPC_PIPE_USE_SYNC_IPC_OVERRIDE (1ull << 1)

xpc_pipe_t xpc_pipe_create(const char *name, uint64_t flags);
int xpc_pipe_routine(xpc_pipe_t pipe, xpc_object_t message, xpc_object_t *reply);
void xpc_pipe_invalidate(xpc_pipe_t pipe);

bool _xpc_runtime_is_app_sandboxed(void);

__END_DECLS

#endif /* _XPC_PRIVATE_H_ */
