// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

/*
 * reboot3: asks launchd to end everything and to restart or halt (Docs/spec/launchd.md,
 * "Shutdown"). reboot(2) would end nothing in order.
 */

#include <errno.h>
#include <limits.h>
#include <mach/mach_init.h>
#include <reboot2.h>
#include <sys/reboot.h>
#include <time.h>
#include <xpc/private.h>

#include "internal.h"

#define CONTROL_VERSION 1u
#define TRIES 6
#define PAUSE_MS 10u /* and twice as long each time: 0.3 s in all */

/*
 * NULL for what launchd cannot do. That is every flag but RB_HALT: it always writes the disks
 * (RB_NOSYNC, RB_QUICK), has no way to delay the start (RB_UPSDELAY) and none to tell the next
 * system how to start (RB_SINGLE, RB_SAFEBOOT, RB_ASKNAME and the like).
 */
static const char *mode_of(int howto)
{
    switch (howto) {
    case RB_AUTOBOOT:
        return "restart";
    case RB_HALT:
        return "halt";
    default:
        return NULL;
    }
}

/* 0, launchd's error, or why there is none. */
static int error_of(xpc_object_t reply)
{
    xpc_object_t value = xpc_dictionary_get_value(reply, "error");
    int64_t error;

    if (value == NULL || xpc_get_type(value) != XPC_TYPE_INT64) {
        return EBADMSG;
    }
    error = xpc_int64_get_value(value);
    /* One that does not fit is cut to a number that says something else. */
    return error >= 0 && error <= INT_MAX ? (int)error : EBADMSG;
}

/* One exchange, which needs memory here and in launchd. */
static int ask(const char *mode)
{
    xpc_object_t request = xpc_dictionary_create(NULL, NULL, 0);
    xpc_object_t reply = NULL;
    xpc_pipe_t pipe = NULL;
    int error = ENOMEM;

    if (request == NULL) {
        return ENOMEM;
    }
    xpc_dictionary_set_uint64(request, "version", CONTROL_VERSION);
    xpc_dictionary_set_string(request, "op", "reboot");
    xpc_dictionary_set_string(request, "mode", mode);
    /* A key that found no memory is missing. */
    if (xpc_dictionary_get_count(request) == 3) {
        pipe = xpc_pipe_create_from_port(bootstrap_port, XPC_PIPE_INSIDE);
        error = pipe != NULL ? xpc_pipe_routine(pipe, request, &reply) : EPIPE;
    }
    if (error == 0) {
        error = error_of(reply);
    }
    xpc_release(reply);
    xpc_release(pipe);
    xpc_release(request);
    return error;
}

/* Whether the request or its answer may have been lost on the way. */
static bool may_pass(int error)
{
    return error == ENOMEM || error == EAGAIN || error == EPIPE || error == EIO || error == EBADMSG;
}

XPC_EXPORT void *reboot3(int howto)
{
    const char *mode = mode_of(howto);
    int error = mode != NULL ? ask(mode) : ENOTSUP;

    for (unsigned tries = 1; tries < TRIES && may_pass(error); tries++) {
        nanosleep(&(struct timespec){0, (long)(PAUSE_MS << (tries - 1)) * 1000000}, NULL);
        error = ask(mode);
    }
    /*
     * EALREADY: the system is on its way down, which is what the caller wants. It is also the
     * answer to a second try when launchd did the first one and only its answer was lost.
     */
    if (error == 0 || error == EALREADY) {
        return NULL;
    }
    errno = error;
    return (void *)(uintptr_t)reboot3;
}
