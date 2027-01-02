// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

/*
 * launch_activate_socket(3): the sockets of the Sockets key, which launchd holds and gives
 * as fileports to the process of the job (bootstrap_protocol.defs, activate_socket).
 */

#include <bootstrap_priv.h>
#include <errno.h>
#include <mach/mach.h>
#include <stdlib.h>
#include <string.h>
#include <sys/fileport.h>
#include <unistd.h>
#include <xpc/base.h>

#include "bootstrap_protocol.h"

/* As <launch.h> has it. */
XPC_EXPORT int launch_activate_socket(const char *name, int **fds, size_t *cnt);

static int error_of(kern_return_t kr)
{
    switch (kr) {
    case KERN_SUCCESS:
        return 0;
    case BOOTSTRAP_UNKNOWN_SERVICE:
        return ENOENT;
    case BOOTSTRAP_SERVICE_ACTIVE:
        return EALREADY;
    case BOOTSTRAP_NO_MEMORY:
    case MACH_SEND_NO_BUFFER:
        return ENOMEM;
    default:
        /* Without launchd at the other end the caller is no job of it either. */
        return ESRCH;
    }
}

XPC_EXPORT int launch_activate_socket(const char *name, int **fds, size_t *cnt)
{
    service_name_t field;
    socket_ports_t ports;
    mach_msg_type_number_t count = SOCKET_PORTS_MAX;
    size_t length = name != NULL ? strnlen(name, sizeof(field)) : 0;
    size_t made = 0;
    int error;
    int *list;

    *fds = NULL;
    *cnt = 0;
    if (length == 0 || length == sizeof(field)) {
        return ENOENT;
    }
    memset(field, 0, sizeof(field));
    memcpy(field, name, length);
    /* First: launchd gives the sockets once, and a shortage after that would lose them. */
    list = malloc(SOCKET_PORTS_MAX * sizeof(*list));
    if (list == NULL) {
        return ENOMEM;
    }
    error = error_of(bootstrap_send_activate_socket(bootstrap_port, field, ports, &count));
    if (error != 0) {
        free(list);
        return error;
    }
    for (mach_msg_type_number_t i = 0; i < count && i < SOCKET_PORTS_MAX; i++) {
        /* The kernel makes it close-on-exec. */
        int fd = error == 0 ? fileport_makefd(ports[i]) : -1;

        if (fd >= 0) {
            list[made++] = fd;
        }
        else {
            error = ENOMEM;
        }
        (void)mach_port_deallocate(mach_task_self(), ports[i]);
    }
    if (error == 0 && made == 0) {
        error = ENOENT;
    }
    if (error != 0) {
        while (made != 0) {
            (void)close(list[--made]);
        }
        free(list);
        return error;
    }
    *fds = list;
    *cnt = made;
    return 0;
}
