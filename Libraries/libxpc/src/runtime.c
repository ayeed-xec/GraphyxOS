// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

/*
 * What libSystem and its members ask of libxpc: the start-up and fork hooks,
 * and whether the process is a sandboxed app.
 */

#include <errno.h>
#include <mach/mach.h>
#include <mach/mach_init.h>
#include <mach/task_special_ports.h>
#include <sys/codesign.h>
#include <unistd.h>
#include <xpc/private.h>

#include "bundles.h"
#include "internal.h"
#include "transaction.h"

XPC_EXPORT void _libxpc_initializer(void);
XPC_EXPORT void xpc_atfork_prepare(void);
XPC_EXPORT void xpc_atfork_parent(void);
XPC_EXPORT void xpc_atfork_child(void);

static uint32_t fork_generation;

uint32_t xpc_fork_generation(void)
{
    return fork_generation;
}

bool xpc_object_is_foreign(const struct _xpc_object_s *object)
{
    return object->fork_generation != fork_generation;
}

void _libxpc_initializer(void)
{
    mach_port_t port = MACH_PORT_NULL;

    if (task_get_special_port(mach_task_self(), TASK_BOOTSTRAP_PORT, &port) == KERN_SUCCESS) {
        bootstrap_port = port;
    }
    xpc_transaction_start();
}

void xpc_atfork_prepare(void) {}

void xpc_atfork_parent(void) {}

/*
 * A child inherits the memory of every connection, endpoint and pipe but none
 * of their ports, threads or queues, and a port name it finds there may by now
 * name a right of its own. From here on those objects are inert.
 */
void xpc_atfork_child(void)
{
    mach_port_t port = MACH_PORT_NULL;

    /* The name of the parent for the bootstrap port is none of the child's. */
    bootstrap_port = MACH_PORT_NULL;
    if (task_get_special_port(mach_task_self(), TASK_BOOTSTRAP_PORT, &port) == KERN_SUCCESS) {
        bootstrap_port = port;
    }
    fork_generation++;
    xpc_bundles_fork_child();
    xpc_transaction_fork_child();
}

/* The entitlements in the process's code signature, or NULL without any. */
static xpc_object_t copy_entitlements(void)
{
    enum { HEADER = 8, LARGEST = 1 << 20 };
    unsigned char header[HEADER] = {0};
    xpc_object_t entitlements = NULL;
    unsigned char *blob;
    uint32_t length;

    /* Too small on purpose: the kernel then says how long the blob is. */
    if (csops(getpid(), CS_OPS_ENTITLEMENTS_BLOB, header, sizeof(header)) == 0 || errno != ERANGE) {
        return NULL;
    }
    length = (uint32_t)header[4] << 24 | (uint32_t)header[5] << 16 | (uint32_t)header[6] << 8 |
             header[7];
    if (length <= HEADER || length > LARGEST) {
        return NULL;
    }
    blob = malloc(length);
    if (blob == NULL) {
        return NULL;
    }
    if (csops(getpid(), CS_OPS_ENTITLEMENTS_BLOB, blob, length) == 0) {
        entitlements = xpc_create_from_plist(blob + HEADER, length - HEADER);
    }
    free(blob);
    return entitlements;
}

static bool app_sandboxed;

static void app_sandbox_check(void)
{
    xpc_object_t entitlements = copy_entitlements();

    if (entitlements != NULL && xpc_get_type(entitlements) == XPC_TYPE_DICTIONARY) {
        app_sandboxed = xpc_dictionary_get_bool(entitlements, "com.apple.security.app-sandbox");
    }
    xpc_release(entitlements);
}

bool _xpc_runtime_is_app_sandboxed(void)
{
    static pthread_once_t once = PTHREAD_ONCE_INIT;

    pthread_once(&once, app_sandbox_check);
    return app_sandboxed;
}
