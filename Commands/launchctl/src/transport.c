/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#include "transport.h"

#include "xpc_values.h"

#include <errno.h>
#include <mach/mach.h>
#include <mach/mach_init.h>
#include <xpc/private.h>

int transport_send(void *ctx, const struct value *request, struct value **reply)
{
    /* launchd drops a request with memory out of line, so all of it goes in the message. */
    xpc_pipe_t pipe = xpc_pipe_create_from_port(bootstrap_port, XPC_PIPE_INSIDE);
    xpc_object_t message = xpc_from_value(request);
    xpc_object_t answer = NULL;
    int error;

    (void)ctx;
    *reply = NULL;
    if (pipe == NULL) {
        error = EPIPE;
    }
    else if (message == NULL) {
        error = ENOMEM;
    }
    else {
        error = xpc_pipe_routine(pipe, message, &answer);
    }
    if (error == 0) {
        *reply = value_from_xpc(answer);
        error = *reply != NULL ? 0 : ENOMEM;
    }
    if (answer != NULL) {
        xpc_release(answer);
    }
    if (message != NULL) {
        xpc_release(message);
    }
    if (pipe != NULL) {
        xpc_release(pipe);
    }
    return error;
}
