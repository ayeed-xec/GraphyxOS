/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * The Mach messages between FSEvents.framework and fseventsd. What is in the memory they carry is
 * in wire.h.
 *
 * A client sends OPEN to the service with a send right to a port of its own, where the events go.
 * The reply goes to the same port when OPEN has no port for it. It brings a right to a port of the
 * daemon's that stands for the stream. When nobody has such a right any more, the stream is over.
 */

#ifndef FSEVENTSD_PROTOCOL_H
#define FSEVENTSD_PROTOCOL_H

#include <mach/mach.h>
#include <stdint.h>

/* The name on macOS (probe R480), because sandbox profiles of programs allow it by name. */
#define FSEVENTS_SERVICE "com.apple.FSEvents"

/* No number of a kernel interface: the daemon sends to rights that a client gave it. */
enum {
    MESSAGE_OPEN = 0x46534500, /* to the service */
    MESSAGE_OPENED,            /* the reply */
    MESSAGE_ANSWER,            /* to the stream's port: the client has dealt with a batch */
    MESSAGE_FLUSH,             /* to the stream's port; FLUSHED answers it when all is sent */
    MESSAGE_BATCH,             /* to the client's port */
    MESSAGE_FLUSHED,           /* the answer: all from before the flush was sent */
    MESSAGE_CURRENT,           /* to the service, and its answer: the latest event's number */
    MESSAGE_PUSH,              /* to the stream's port: a flush that is answered at once, */
    MESSAGE_PUSHED,            /* with the number of the stream's latest event, or 0 */
};

struct open_message {
    mach_msg_header_t head;
    mach_msg_body_t body;
    mach_msg_port_descriptor_t events;
    mach_msg_ool_descriptor_t request;
};

struct opened_message {
    mach_msg_header_t head;
    mach_msg_body_t body;
    mach_msg_port_descriptor_t stream; /* MACH_PORT_NULL with an error */
    int32_t error;
    uint32_t zero;
    uint64_t latest; /* the last event before the stream */
    uint64_t session;
};

/*
 * ANSWER and FLUSHED say the number of a batch. FLUSH, CURRENT and PUSH have none, and each brings
 * a right for its answer. When FLUSH_WAITERS flushes of a stream wait, one more takes the place of
 * the oldest, and the kernel tells that one that its right is gone.
 */
#define FLUSH_WAITERS 8

struct number_message {
    mach_msg_header_t head;
    uint64_t number;
};

struct batch_message {
    mach_msg_header_t head;
    mach_msg_body_t body;
    mach_msg_ool_descriptor_t batch;
};

#endif
