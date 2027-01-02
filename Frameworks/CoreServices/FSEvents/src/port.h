/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/* The messages to fseventsd (Services/fseventsd/src/protocol.h). Nothing here knows a stream. */

#ifndef FSEVENTS_PORT_H
#define FSEVENTS_PORT_H

#include "protocol.h"
#include "wire.h"

#include <stdbool.h>

/* Whatever can come to a port of a stream, with room for the trailer. */
union inbox {
    mach_msg_header_t head;
    struct opened_message opened;
    struct batch_message batch;
    struct number_message number;
    mach_no_senders_notification_t gone;
    unsigned char bytes[256];
};

/* With a receive right. They abort when the task has no room. */
mach_port_t port_make(void);
mach_port_t reply_make(void); /* the kernel wants such a port for an answer of a service */
void port_end(mach_port_t port);

#define FOREVER UINT32_MAX
/* Waits that many milliseconds; 0 takes only what is there. from: a port or a set. */
bool port_take(mach_port_t from, union inbox *in, mach_msg_timeout_t ms);

/* Asks for a stream. OPENED comes to `reply`, or to `events` without one. */
bool send_open(mach_port_t events, mach_port_t reply, const struct wire_request *request,
               size_t length);
/* reply: MACH_PORT_NULL for none. */
bool send_number(mach_port_t to, mach_msg_id_t what, uint64_t number, mach_port_t reply);
/* Sends, and waits for the answer. False when the other side is gone. */
bool ask_number(mach_port_t to, mach_msg_id_t what, uint64_t *answer);

mach_port_t service_find(void);
/*
 * A MACH_NOTIFY_NO_SENDERS comes to `events` when nobody has a right to it any more, and at once if
 * so. Its not_count is the number of OPENs that brought one.
 */
void ask_for_end(mach_port_t events);

#endif
