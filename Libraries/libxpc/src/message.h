// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

#ifndef XPC_MESSAGE_H
#define XPC_MESSAGE_H

#include "internal.h"

/* The Mach messages that carry XPC objects, for connections and pipes. */

#define XPC_MESSAGE_ID 0x58504331u
#define XPC_MAX_PORTS 32
#define XPC_RECEIVE_BUFFER 8192
/* A longer payload travels out of line, so a message always fits the buffer. */
#define XPC_INLINE_MAX 4096

#define XPC_RECEIVE_TRAILER                                                                        \
    (MACH_RCV_TRAILER_TYPE(MACH_MSG_TRAILER_FORMAT_0) |                                            \
     MACH_RCV_TRAILER_ELEMENTS(MACH_RCV_TRAILER_AUDIT))
#define XPC_RECEIVE_OPTIONS (MACH_RCV_MSG | MACH_RCV_TIMEOUT | XPC_RECEIVE_TRAILER)

/* One received message, taken apart. */
struct xpc_received {
    const unsigned char *payload;
    size_t payload_length;
    mach_port_t ports[XPC_MAX_PORTS];
    size_t port_count;
    /* The sender's inbox, still the message's own; MACH_PORT_NULL without one. */
    mach_port_t inbox;
    size_t inbox_offset; /* of its descriptor */
    struct xpc_wire_header wire;
};

/*
 * A message in a zeroed buffer of at least `capacity` bytes, for free(), or
 * NULL. A send-once right to `reply_port` goes in the header, a send right to
 * `inbox` in the body: the kernel lets a service port have nothing but reply
 * ports in the header, and kills a client that sends another.
 */
unsigned char *xpc_message_build(mach_port_t remote, mach_port_t reply_port, mach_port_t inbox,
                                 const struct xpc_serialized *serialized, size_t capacity);
/* Sends one message with a send right to `inbox`, unless that is MACH_PORT_NULL. */
mach_msg_return_t xpc_message_send(mach_port_t remote, mach_port_t inbox,
                                   const struct xpc_serialized *serialized,
                                   mach_msg_timeout_t timeout);
/* Takes a received message apart; false for one xpc_message_build() does not
 * make. Takes nothing from the message. */
bool xpc_message_parse(const mach_msg_header_t *header, const unsigned char *buffer,
                       struct xpc_received *received);
/* Takes the right to the sender's inbox out of the message. */
mach_port_t xpc_message_take_inbox(unsigned char *buffer, struct xpc_received *received);
/* The kernel's record of who sent a message received into a buffer of
 * XPC_RECEIVE_BUFFER bytes, or NULL. */
const audit_token_t *xpc_message_sender(const mach_msg_header_t *header,
                                        const unsigned char *buffer,
                                        mach_msg_audit_trailer_t *trailer);

#endif
