/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#include "port.h"

#include <servers/bootstrap.h>
#include <stdlib.h>

mach_port_t port_make(void)
{
    mach_port_t port = MACH_PORT_NULL;

    if (mach_port_allocate(mach_task_self(), MACH_PORT_RIGHT_RECEIVE, &port) != KERN_SUCCESS) {
        abort();
    }
    return port;
}

mach_port_t reply_make(void)
{
    mach_port_options_t options = {.flags = MPO_REPLY_PORT};
    mach_port_t port = MACH_PORT_NULL;

    if (mach_port_construct(mach_task_self(), &options, 0, &port) != KERN_SUCCESS) {
        abort();
    }
    return port;
}

void port_end(mach_port_t port)
{
    (void)mach_port_mod_refs(mach_task_self(), port, MACH_PORT_RIGHT_RECEIVE, -1);
}

bool port_take(mach_port_t from, union inbox *in, mach_msg_timeout_t ms)
{
    const mach_msg_option_t wait = ms == FOREVER ? 0 : MACH_RCV_TIMEOUT;

    return mach_msg(&in->head, MACH_RCV_MSG | wait, 0, sizeof(*in), from, ms, MACH_PORT_NULL) ==
           MACH_MSG_SUCCESS;
}

mach_port_t service_find(void)
{
    mach_port_t port = MACH_PORT_NULL;

    return bootstrap_look_up(bootstrap_port, FSEVENTS_SERVICE, &port) == KERN_SUCCESS
               ? port
               : MACH_PORT_NULL;
}

bool send_open(mach_port_t events, mach_port_t reply, const struct wire_request *request,
               size_t length)
{
    struct open_message message = {
        .head = {.msgh_bits =
                     MACH_MSGH_BITS_SET(MACH_MSG_TYPE_MOVE_SEND,
                                        reply == MACH_PORT_NULL ? 0 : MACH_MSG_TYPE_MAKE_SEND_ONCE,
                                        0, MACH_MSGH_BITS_COMPLEX),
                 .msgh_size = sizeof(message),
                 .msgh_remote_port = service_find(),
                 .msgh_local_port = reply,
                 .msgh_id = MESSAGE_OPEN},
        .body = {2},
        .events = {.name = events,
                   .disposition = MACH_MSG_TYPE_MAKE_SEND,
                   .type = MACH_MSG_PORT_DESCRIPTOR},
        .request = {.address = (void *)(uintptr_t)request,
                    .size = (mach_msg_size_t)length,
                    .copy = MACH_MSG_VIRTUAL_COPY,
                    .type = MACH_MSG_OOL_DESCRIPTOR},
    };
    const mach_port_t service = message.head.msgh_remote_port;

    if (service == MACH_PORT_NULL) {
        return false;
    }
    if (mach_msg(&message.head, MACH_SEND_MSG, sizeof(message), 0, MACH_PORT_NULL, 0,
                 MACH_PORT_NULL) != MACH_MSG_SUCCESS) {
        (void)mach_port_deallocate(mach_task_self(), service);
        return false;
    }
    return true;
}

bool send_number(mach_port_t to, mach_msg_id_t what, uint64_t number, mach_port_t reply)
{
    struct number_message message = {
        .head = {.msgh_bits =
                     MACH_MSGH_BITS(MACH_MSG_TYPE_COPY_SEND,
                                    reply == MACH_PORT_NULL ? 0 : MACH_MSG_TYPE_MAKE_SEND_ONCE),
                 .msgh_size = sizeof(message),
                 .msgh_remote_port = to,
                 .msgh_local_port = reply,
                 .msgh_id = what},
        .number = number,
    };

    return mach_msg(&message.head, MACH_SEND_MSG, sizeof(message), 0, MACH_PORT_NULL, 0,
                    MACH_PORT_NULL) == MACH_MSG_SUCCESS;
}

bool ask_number(mach_port_t to, mach_msg_id_t what, uint64_t *answer)
{
    const mach_port_t reply = reply_make();
    union inbox in;
    bool good = false;

    /* When the other side goes, the kernel uses its right to say so, which ends the wait. */
    if (send_number(to, what, 0, reply) && port_take(reply, &in, FOREVER)) {
        good = in.head.msgh_id != MACH_NOTIFY_SEND_ONCE;
        if (good) {
            *answer = in.number.number;
        }
        mach_msg_destroy(&in.head);
    }
    port_end(reply);
    return good;
}

void ask_for_end(mach_port_t events)
{
    mach_port_t before = MACH_PORT_NULL;

    (void)mach_port_request_notification(mach_task_self(), events, MACH_NOTIFY_NO_SENDERS, 0,
                                         events, MACH_MSG_TYPE_MAKE_SEND_ONCE, &before);
    if (before != MACH_PORT_NULL) {
        (void)mach_port_deallocate(mach_task_self(), before);
    }
}
