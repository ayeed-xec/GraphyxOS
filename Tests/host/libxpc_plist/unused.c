/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/* What the object code calls for objects that no property list makes. */

#include "internal.h"

XPC_EXPORT const char *const _xpc_error_key_description = "";

uint32_t xpc_fork_generation(void)
{
    return 0;
}

bool xpc_object_is_foreign(const struct _xpc_object_s *object)
{
    (void)object;
    return false;
}

void xpc_connection_dispose(xpc_object_t object)
{
    (void)object;
    abort();
}

void xpc_pipe_dispose(xpc_object_t object)
{
    (void)object;
    abort();
}

mach_port_t mach_task_self(void)
{
    abort();
}

kern_return_t mach_port_deallocate(mach_port_t task, mach_port_t name)
{
    (void)task;
    (void)name;
    abort();
}
