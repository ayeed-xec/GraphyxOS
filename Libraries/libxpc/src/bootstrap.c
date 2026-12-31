// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

/*
 * The bootstrap(3) and vproc calls: a process's side of the protocol with
 * launchd (bootstrap_protocol.defs), which mig writes the messages of.
 */

#include <bootstrap_priv.h>
#include <mach/mach_error.h>
#include <vproc_priv.h>

#include "bootstrap_protocol.h"
#include "internal.h"

/* Copies a name into a message's fixed field. */
static kern_return_t service_name(const char *name, service_name_t out)
{
    size_t length;

    if (name == NULL) {
        return KERN_INVALID_ARGUMENT;
    }
    length = strnlen(name, sizeof(service_name_t));
    if (length == 0 || length == sizeof(service_name_t)) {
        return BOOTSTRAP_BAD_COUNT;
    }
    memset(out, 0, sizeof(service_name_t));
    memcpy(out, name, length);
    return KERN_SUCCESS;
}

XPC_EXPORT kern_return_t bootstrap_look_up2(mach_port_t bp, const char *name, mach_port_t *service,
                                            pid_t target, uint64_t flags)
{
    service_name_t field;
    kern_return_t kr = service_name(name, field);

    if (service == NULL) {
        return KERN_INVALID_ARGUMENT;
    }
    *service = MACH_PORT_NULL;
    if (kr != KERN_SUCCESS) {
        return kr;
    }
    return bootstrap_send_look_up(bp, service, field, target, flags);
}

XPC_EXPORT kern_return_t bootstrap_look_up(mach_port_t bp, const char *name, mach_port_t *service)
{
    return bootstrap_look_up2(bp, name, service, 0, 0);
}

kern_return_t xpc_bootstrap_look_up_bundle(const char *name, bundle_path_t path,
                                           mach_port_t *service)
{
    service_name_t field;
    kern_return_t kr = service_name(name, field);

    *service = MACH_PORT_NULL;
    if (kr != KERN_SUCCESS) {
        return kr;
    }
    return bootstrap_send_look_up_bundle(bootstrap_port, service, field, path);
}

static kern_return_t check_in(mach_port_t bp, const char *name, mach_port_t *service,
                              uint64_t flags)
{
    service_name_t field;
    kern_return_t kr = service_name(name, field);

    if (service == NULL) {
        return KERN_INVALID_ARGUMENT;
    }
    *service = MACH_PORT_NULL;
    if (kr != KERN_SUCCESS) {
        return kr;
    }
    return bootstrap_send_check_in(bp, service, field, flags);
}

XPC_EXPORT kern_return_t bootstrap_check_in(mach_port_t bp, const char *name, mach_port_t *service)
{
    return check_in(bp, name, service, 0);
}

XPC_EXPORT kern_return_t bootstrap_register2(mach_port_t bp, name_t name, mach_port_t service,
                                             uint64_t flags)
{
    service_name_t field;
    kern_return_t kr = service_name(name, field);

    if (kr != KERN_SUCCESS) {
        return kr;
    }
    return bootstrap_send_register(bp, service, field, flags);
}

XPC_EXPORT kern_return_t bootstrap_register(mach_port_t bp, name_t name, mach_port_t service)
{
    return bootstrap_register2(bp, name, service, 0);
}

XPC_EXPORT kern_return_t bootstrap_parent(mach_port_t bp, mach_port_t *parent)
{
    if (parent == NULL) {
        return KERN_INVALID_ARGUMENT;
    }
    *parent = MACH_PORT_NULL;
    if (bp == MACH_PORT_NULL) {
        return KERN_INVALID_ARGUMENT;
    }
    return bootstrap_send_parent(bp, parent);
}

XPC_EXPORT char *bootstrap_strerror(kern_return_t kr)
{
    switch (kr) {
    case KERN_SUCCESS:
        return "Success";
    case BOOTSTRAP_NOT_PRIVILEGED:
        return "Permission denied";
    case BOOTSTRAP_UNKNOWN_SERVICE:
        return "Unknown service name";
    case BOOTSTRAP_SERVICE_ACTIVE:
        return "Service name already exists";
    case BOOTSTRAP_BAD_COUNT:
        return "Too many lookups were requested in one request";
    case BOOTSTRAP_NO_MEMORY:
        return "Out of memory";
    case BOOTSTRAP_NO_CHILDREN:
        return "No children";
    default:
        return mach_error_string(kr);
    }
}

/* Asks about the caller's own job, the only one a NULL vproc_t names. An error
 * is any value but NULL; there is nothing to look at behind it. */
XPC_EXPORT vproc_err_t vproc_swap_integer(vproc_t vp, vproc_gsk_t key, int64_t *in, int64_t *out)
{
    vproc_err_t failure = (vproc_err_t)(uintptr_t)vproc_swap_integer;
    int64_t value = 0;

    if (vp != NULL || bootstrap_port == MACH_PORT_NULL) {
        return failure;
    }
    if (bootstrap_send_swap_integer(bootstrap_port, in != NULL ? (int)key : 0,
                                    out != NULL ? (int)key : 0, in != NULL ? *in : 0,
                                    &value) != KERN_SUCCESS) {
        return failure;
    }
    if (out != NULL) {
        *out = value;
    }
    return NULL;
}

/* Leaves the session of the console for the one of background work, so that a
 * logout does not end the caller. Without a bootstrap port it is in neither. */
XPC_EXPORT vproc_err_t _vprocmgr_detach_from_console(vproc_flags_t flags)
{
    vproc_err_t failure = (vproc_err_t)(uintptr_t)_vprocmgr_detach_from_console;
    service_name_t name = VPROCMGR_SESSION_BACKGROUND;
    mach_port_t session = MACH_PORT_NULL;

    (void)flags;
    if (bootstrap_port == MACH_PORT_NULL) {
        return NULL;
    }
    if (bootstrap_send_switch_session(bootstrap_port, &session, name) != KERN_SUCCESS) {
        return failure;
    }
    if (task_set_bootstrap_port(mach_task_self(), session) != KERN_SUCCESS) {
        mach_port_deallocate(mach_task_self(), session);
        return failure;
    }
    mach_port_deallocate(mach_task_self(), bootstrap_port);
    bootstrap_port = session;
    return NULL;
}
