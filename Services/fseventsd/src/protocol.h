/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * The Mach messages between FSEvents.framework and fseventsd. What is in the memory they carry is
 * in wire.h.
 *
 * A client sends OPEN to the service with a send right to a port of its own, where the events go.
 * The reply brings a right to a port of the daemon's that stands for the stream. When nobody has
 * such a right any more, the stream is over.
 */

#ifndef FSEVENTSD_PROTOCOL_H
#define FSEVENTSD_PROTOCOL_H

#include <mach/mach.h>
#include <stdint.h>

/* To be the name that probe R480 finds on the Mac. */
#define FSEVENTS_SERVICE "org.graphyx.fseventsd"

/* No number of a kernel interface: the daemon sends to rights that a client gave it. */
enum {
    MESSAGE_OPEN = 0x46534500, /* to the service */
    MESSAGE_OPENED,            /* the reply */
    MESSAGE_ANSWER,            /* to the stream's port: the client has dealt with a batch */
    MESSAGE_FLUSH,             /* to the stream's port */
    MESSAGE_BATCH,             /* to the client's port */
    MESSAGE_FLUSHED,           /* to the client's port: all from before the flush was sent */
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
};

/* ANSWER, FLUSH (sequence is 0) and FLUSHED. */
struct number_message {
    mach_msg_header_t head;
    uint64_t sequence;
};

struct batch_message {
    mach_msg_header_t head;
    mach_msg_body_t body;
    mach_msg_ool_descriptor_t batch;
};

#endif
