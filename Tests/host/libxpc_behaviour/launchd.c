/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * launchd, as far as libxpc needs one: it holds each service's port while no
 * process serves it, and gets it back, with the messages in it, when the
 * process that did ends.
 */

#include "model.h"

#include <bootstrap_priv.h>
#include <bootstrap_protocol.h>
#include <errno.h>
#include <stdlib.h>
#include <string.h>
#include <sys/codesign.h>

#define MAX_SERVICES 8

struct service {
    char name[128];
    /* In launchd's own task: a send right always, the receive right while no
     * process has the service. */
    mach_port_t port;
    int owner;
    bool privileged;
};

mach_port_t bootstrap_port = 0x707;
/* What a program run by this one would get. */
mach_port_t inherited_bootstrap_port = 0x707;

static struct service services[MAX_SERVICES];
static int service_count;
static int launchd = -1;
static int64_t values[64];
static const unsigned char *signature;
static size_t signature_length;

void launchd_start(void)
{
    launchd = task_create(1, 0, 0);
}

void launchd_add(const char *name, bool privileged)
{
    struct service *service = &services[service_count++];
    int task = task_current();

    strcpy(service->name, name);
    service->owner = launchd;
    service->privileged = privileged;
    task_enter(launchd);
    if (mach_port_allocate(mach_task_self(), MACH_PORT_RIGHT_RECEIVE, &service->port) != 0 ||
        mach_port_insert_right(mach_task_self(), service->port, service->port,
                               MACH_MSG_TYPE_MAKE_SEND) != 0) {
        abort();
    }
    task_enter(task);
}

/* Takes the service's port back from the process serving it. */
void launchd_reclaim(const char *name, mach_port_t port)
{
    for (int i = 0; i < service_count; i++) {
        if (strcmp(services[i].name, name) == 0) {
            task_move_receive(services[i].owner, port, launchd);
            services[i].owner = launchd;
        }
    }
}

void launchd_stop(void)
{
    task_kill(launchd);
    service_count = 0;
}

static struct service *find(const char *name)
{
    for (int i = 0; i < service_count; i++) {
        if (strcmp(services[i].name, name) == 0) {
            return &services[i];
        }
    }
    return NULL;
}

kern_return_t bootstrap_send_check_in(mach_port_t bootstrap, mach_port_t *out, service_name_t name,
                                      uint64_t flags)
{
    struct service *service = find(name);

    (void)flags;
    if (bootstrap != bootstrap_port) {
        return MACH_SEND_INVALID_DEST;
    }
    if (service == NULL) {
        return BOOTSTRAP_UNKNOWN_SERVICE;
    }
    if (service->owner != launchd) {
        return BOOTSTRAP_SERVICE_ACTIVE;
    }
    service->owner = task_current();
    *out = task_move_receive(launchd, service->port, service->owner);
    return KERN_SUCCESS;
}

kern_return_t bootstrap_send_register(mach_port_t bootstrap, mach_port_t port, service_name_t name,
                                      uint64_t flags)
{
    struct service *service;

    (void)flags;
    if (bootstrap != bootstrap_port) {
        return MACH_SEND_INVALID_DEST;
    }
    if (find(name) != NULL) {
        return BOOTSTRAP_SERVICE_ACTIVE;
    }
    service = &services[service_count++];
    strcpy(service->name, name);
    service->owner = task_current();
    service->port = task_copy_send(service->owner, port, launchd);
    return KERN_SUCCESS;
}

kern_return_t bootstrap_send_look_up(mach_port_t bootstrap, mach_port_t *out, service_name_t name,
                                     int target, uint64_t flags)
{
    struct service *service = find(name);

    (void)target;
    if (bootstrap != bootstrap_port) {
        return MACH_SEND_INVALID_DEST;
    }
    if (service == NULL || ((flags & BOOTSTRAP_PRIVILEGED_SERVER) != 0 && !service->privileged)) {
        return BOOTSTRAP_UNKNOWN_SERVICE;
    }
    *out = task_copy_send(launchd, service->port, task_current());
    return KERN_SUCCESS;
}

kern_return_t bootstrap_send_parent(mach_port_t bootstrap, mach_port_t *parent)
{
    if (bootstrap != bootstrap_port) {
        return BOOTSTRAP_NOT_PRIVILEGED;
    }
    *parent = bootstrap_port;
    return KERN_SUCCESS;
}

kern_return_t bootstrap_send_swap_integer(mach_port_t bootstrap, int in_key, int out_key,
                                          int64_t in_value, int64_t *out_value)
{
    (void)bootstrap;
    *out_value = out_key != 0 ? values[out_key] : 0;
    if (in_key != 0) {
        values[in_key] = in_value;
    }
    return KERN_SUCCESS;
}

/* A session is the service of its name. */
kern_return_t bootstrap_send_switch_session(mach_port_t bootstrap, mach_port_t *session,
                                            service_name_t name)
{
    return bootstrap_send_look_up(bootstrap, session, name, 0, 0);
}

kern_return_t task_set_bootstrap_port(mach_port_t task, mach_port_t port)
{
    (void)task;
    inherited_bootstrap_port = port;
    return KERN_SUCCESS;
}

char *mach_error_string(kern_return_t error)
{
    (void)error;
    return "mach error";
}

void codesign_set(const void *blob, size_t length)
{
    signature = blob;
    signature_length = length;
}

/* The kernel's answer: ERANGE and the blob's header for a buffer too small. */
int csops(pid_t pid, unsigned int operation, void *address, size_t size)
{
    (void)pid;
    if (operation != CS_OPS_ENTITLEMENTS_BLOB || signature == NULL) {
        errno = EINVAL;
        return -1;
    }
    if (size < signature_length) {
        memcpy(address, signature, 8);
        errno = ERANGE;
        return -1;
    }
    memcpy(address, signature, signature_length);
    return 0;
}
