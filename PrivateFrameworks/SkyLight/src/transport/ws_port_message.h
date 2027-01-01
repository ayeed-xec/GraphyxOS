// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// The Mach messages that carry ws_wire.h (Docs/design/WINDOWSERVER-TRANSPORT.md, ADR-650). One
// protocol message is one Mach message, inline: the bytes follow the header, or the one port
// descriptor of an ADD_SURFACE. CONNECT and ACCEPT begin a connection.

#ifndef WS_PORT_MESSAGE_H
#define WS_PORT_MESSAGE_H

#include <mach/mach.h>

#include "../server/ws_server.h"

#define WS_PORT_VERSION 1u // of CONNECT and ACCEPT; the bytes have their own (HELLO)
#define WS_PORT_MESSAGE_ID 0x57530001
#define WS_PORT_CONNECT_ID 0x57530002
#define WS_PORT_ACCEPT_ID 0x57530003

struct ws_port_connect { // to the service
    mach_msg_header_t header;
    mach_msg_body_t body;
    mach_msg_port_descriptor_t client; // a send right to where the client receives
    uint32_t version;
};

struct ws_port_accept { // to the client
    mach_msg_header_t header;
    mach_msg_body_t body;
    mach_msg_port_descriptor_t server; // a send right to this connection, null unless WS_OK
    uint32_t version;
    uint32_t status; // enum ws_status: WS_OK, WS_ERR_VERSION, _LIMIT, _NO_MEMORY, _NOT_OWNER
};

struct ws_port_surface { // an ADD_SURFACE; every other message is a header alone
    mach_msg_header_t header;
    mach_msg_body_t body;
    mach_msg_port_descriptor_t memory;
};

// Room for the longest message and what the kernel puts behind it.
union ws_port_buffer {
    mach_msg_header_t header;
    uint8_t bytes[sizeof(struct ws_port_surface) + WS_WIRE_MAX_MESSAGE + MAX_TRAILER_SIZE];
};

// What to ask for in every receive: who sent it.
#define WS_PORT_RECEIVE_OPTIONS                                                                    \
    (MACH_RCV_MSG | MACH_RCV_TRAILER_TYPE(MACH_MSG_TRAILER_FORMAT_0) |                             \
     MACH_RCV_TRAILER_ELEMENTS(MACH_RCV_TRAILER_AUDIT))

enum ws_port_kind {
    WS_PORT_BAD, // none of the others; also a notification that is not from the kernel
    WS_PORT_CONNECT,
    WS_PORT_ACCEPT,
    WS_PORT_MESSAGE,
    WS_PORT_NO_SENDERS,
    WS_PORT_SEND_POSSIBLE,
    WS_PORT_DEAD_NAME, // `name` has one reference more, to be let go
    WS_PORT_OTHER_NOTICE,
};

struct ws_port_content {
    enum ws_port_kind kind;
    struct ws_program_id sender;
    const uint8_t *bytes; // of a WS_PORT_MESSAGE
    size_t length;
    mach_port_name_t name; // that a notification is about
    uint32_t version;
    uint32_t status;
};

// Reads a message that was received with the options above. It takes nothing out of it and changes
// nothing: whatever the kind is, the caller ends with mach_msg_destroy.
struct ws_port_content ws_port_read(const mach_msg_header_t *header);

// Takes the right of a CONNECT, an ACCEPT or a MESSAGE out, so that mach_msg_destroy leaves it.
// Null when there is none; it may be a dead one.
mach_port_t ws_port_take_right(mach_msg_header_t *header);

// Makes a message of `length` bytes for `port`, which must be a multiple of 4. `memory` is moved
// into it when it is not null. Returns its size for mach_msg.
mach_msg_size_t ws_port_write(union ws_port_buffer *buffer, mach_port_t port, const void *bytes,
                              size_t length, mach_port_t memory);

// Sends without waiting. WS_SEND_FULL and WS_SEND_GONE leave every right that was in it there, and
// maybe others: the caller takes out what is its own and calls mach_msg_destroy. After
// WS_SEND_FULL the SEND_POSSIBLE request of the port, if it has one, tells when there is room.
enum ws_send_result ws_port_send(mach_msg_header_t *header, mach_msg_size_t size);

// Asks that `notify` is told, once, when a send to `port` that had no room has it, or when the port
// dies. false: it is dead already, or there is no memory.
bool ws_port_watch_room(mach_port_t port, mach_port_t notify);
// Asks that `notify` is told, once, when nobody has a right to send to `port` any more.
bool ws_port_watch_senders(mach_port_t port, mach_port_t notify);

// Whether a right that somebody gave us is one to a plain message queue of somebody else that we do
// not have yet. The kernel ends a task that sends to a kernel object by mistake (ADR-651).
bool ws_port_is_queue(mach_port_t port);

void ws_port_release(mach_port_t port); // one send right or dead name; null is allowed
// Ends a right whose room was watched, and the watch: with every reference to it, that of a dead
// name's notification too, which may still be under way. Nobody else in the program may have it.
void ws_port_forget(mach_port_t port);

uint64_t ws_port_now(void); // ns, as mach_absolute_time counts
uint64_t ws_port_ticks(uint64_t ns);

#endif
