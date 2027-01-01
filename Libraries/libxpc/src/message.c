// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

#include "message.h"

static unsigned char *put(unsigned char *cursor, const void *bytes, size_t length)
{
    memcpy(cursor, bytes, length);
    return cursor + length;
}

static unsigned char *put_port(unsigned char *cursor, mach_port_t name,
                               mach_msg_type_name_t disposition)
{
    mach_msg_port_descriptor_t port;

    memset(&port, 0, sizeof(port));
    port.name = name;
    port.disposition = disposition;
    port.type = MACH_MSG_PORT_DESCRIPTOR;
    return put(cursor, &port, sizeof(port));
}

unsigned char *xpc_message_build(mach_port_t remote, mach_port_t reply_port, mach_port_t inbox,
                                 const struct xpc_serialized *serialized, size_t capacity)
{
    bool out_of_line =
        serialized->port_count != 0 || (serialized->length > XPC_INLINE_MAX && !serialized->inside);
    size_t rights = serialized->port_count + (inbox != MACH_PORT_NULL ? 1 : 0);
    size_t total = sizeof(mach_msg_header_t);
    mach_msg_header_t *header;
    unsigned char *buffer;
    unsigned char *cursor;

    if (out_of_line || rights != 0) {
        total += sizeof(mach_msg_body_t) + rights * sizeof(mach_msg_port_descriptor_t);
    }
    total += out_of_line ? sizeof(mach_msg_ool_descriptor_t) : serialized->length;
    total = (total + 7) & ~(size_t)7;
    buffer = calloc(1, total > capacity ? total : capacity);
    if (buffer == NULL) {
        return NULL;
    }
    header = (mach_msg_header_t *)(void *)buffer;
    header->msgh_bits = MACH_MSGH_BITS(
        MACH_MSG_TYPE_COPY_SEND, reply_port != MACH_PORT_NULL ? MACH_MSG_TYPE_MAKE_SEND_ONCE : 0);
    header->msgh_size = (mach_msg_size_t)total;
    header->msgh_remote_port = remote;
    header->msgh_local_port = reply_port;
    header->msgh_id = (mach_msg_id_t)XPC_MESSAGE_ID;
    cursor = buffer + sizeof(*header);
    if (out_of_line || rights != 0) {
        mach_msg_body_t body = {.msgh_descriptor_count =
                                    (mach_msg_size_t)(rights + (out_of_line ? 1 : 0))};

        header->msgh_bits |= MACH_MSGH_BITS_COMPLEX;
        cursor = put(cursor, &body, sizeof(body));
    }
    if (out_of_line) {
        mach_msg_ool_descriptor_t ool;

        memset(&ool, 0, sizeof(ool));
        ool.address = serialized->data;
        ool.size = (mach_msg_size_t)serialized->length;
        ool.deallocate = FALSE;
        ool.copy = MACH_MSG_VIRTUAL_COPY;
        ool.type = MACH_MSG_OOL_DESCRIPTOR;
        cursor = put(cursor, &ool, sizeof(ool));
    }
    for (size_t i = 0; i < serialized->port_count; i++) {
        cursor = put_port(cursor, serialized->ports[i], MACH_MSG_TYPE_COPY_SEND);
    }
    if (inbox != MACH_PORT_NULL) {
        /* The last one: a message that is refused for another made no right to it. */
        cursor = put_port(cursor, inbox, MACH_MSG_TYPE_MAKE_SEND);
    }
    if (!out_of_line) {
        (void)put(cursor, serialized->data, serialized->length);
    }
    return buffer;
}

mach_msg_return_t xpc_message_send(mach_port_t remote, mach_port_t inbox,
                                   const struct xpc_serialized *serialized,
                                   mach_msg_timeout_t timeout)
{
    unsigned char *buffer = xpc_message_build(remote, MACH_PORT_NULL, inbox, serialized, 0);
    mach_msg_header_t *header = (mach_msg_header_t *)(void *)buffer;
    mach_msg_return_t kr;

    if (buffer == NULL) {
        return MACH_SEND_NO_BUFFER;
    }
    kr =
        mach_msg(header, MACH_SEND_MSG | (timeout != MACH_MSG_TIMEOUT_NONE ? MACH_SEND_TIMEOUT : 0),
                 header->msgh_size, 0, MACH_PORT_NULL, timeout, MACH_PORT_NULL);
    if (kr == MACH_SEND_TIMED_OUT) {
        /* The kernel handed the message back, with references of its own. */
        mach_msg_destroy(header);
    }
    free(buffer);
    return kr;
}

/*
 * Accepts what xpc_message_build() makes: a payload out of line or at the end,
 * the send rights the payload counts, and at most one more, the inbox. Takes
 * nothing from the message.
 */
bool xpc_message_parse(const mach_msg_header_t *header, const unsigned char *buffer,
                       struct xpc_received *received)
{
    size_t size = header->msgh_size;
    size_t offset = sizeof(*header);
    size_t rights = 0;
    size_t last = 0;
    mach_port_t names[XPC_MAX_PORTS + 1];

    memset(received, 0, sizeof(*received));
    if ((header->msgh_bits & MACH_MSGH_BITS_COMPLEX) != 0) {
        mach_msg_body_t body;
        mach_msg_ool_descriptor_t ool;
        mach_msg_port_descriptor_t port;

        if (size < offset + sizeof(body) + sizeof(port)) {
            return false;
        }
        memcpy(&body, buffer + offset, sizeof(body));
        offset += sizeof(body);
        rights = body.msgh_descriptor_count;
        /* Every kind of descriptor has its type in the same place. */
        memcpy(&port, buffer + offset, sizeof(port));
        if (rights != 0 && port.type == MACH_MSG_OOL_DESCRIPTOR) {
            if (size < offset + sizeof(ool)) {
                return false;
            }
            memcpy(&ool, buffer + offset, sizeof(ool));
            offset += sizeof(ool);
            received->payload = ool.address;
            received->payload_length = ool.size;
            rights--;
        }
        if (rights > XPC_MAX_PORTS + 1 || size < offset + rights * sizeof(port)) {
            return false;
        }
        for (size_t i = 0; i < rights; i++) {
            memcpy(&port, buffer + offset, sizeof(port));
            if (port.type != MACH_MSG_PORT_DESCRIPTOR ||
                port.disposition != MACH_MSG_TYPE_PORT_SEND) {
                return false;
            }
            names[i] = port.name;
            last = offset;
            offset += sizeof(port);
        }
    }
    if (received->payload_length == 0) {
        received->payload = buffer + offset;
        received->payload_length = size > offset ? size - offset : 0;
    }
    if (received->payload == NULL || received->payload_length < sizeof(received->wire)) {
        return false;
    }
    memcpy(&received->wire, received->payload, sizeof(received->wire));
    received->port_count = received->wire.port_count;
    if (received->wire.magic != XPC_WIRE_MAGIC || received->wire.version != XPC_WIRE_VERSION ||
        received->port_count > XPC_MAX_PORTS || rights < received->port_count ||
        rights > received->port_count + 1 ||
        received->wire.body_length > received->payload_length - sizeof(received->wire)) {
        return false;
    }
    for (size_t i = 0; i < received->port_count; i++) {
        received->ports[i] = names[i];
    }
    if (rights > received->port_count) {
        received->inbox = names[received->port_count];
        received->inbox_offset = last;
    }
    return true;
}

mach_port_t xpc_message_take_inbox(unsigned char *buffer, struct xpc_received *received)
{
    static const mach_port_t none = MACH_PORT_NULL;
    mach_port_t inbox = received->inbox;

    if (inbox != MACH_PORT_NULL) {
        memcpy(buffer + received->inbox_offset + offsetof(mach_msg_port_descriptor_t, name), &none,
               sizeof(none));
        received->inbox = MACH_PORT_NULL;
    }
    return inbox;
}

const audit_token_t *xpc_message_sender(const mach_msg_header_t *header,
                                        const unsigned char *buffer,
                                        mach_msg_audit_trailer_t *trailer)
{
    size_t end = (header->msgh_size + 3u) & ~(size_t)3;

    if (header->msgh_size < sizeof(*header) || end + sizeof(*trailer) > XPC_RECEIVE_BUFFER) {
        return NULL;
    }
    memcpy(trailer, buffer + end, sizeof(*trailer));
    if (trailer->msgh_trailer_type != MACH_MSG_TRAILER_FORMAT_0 ||
        trailer->msgh_trailer_size < sizeof(*trailer)) {
        return NULL;
    }
    return &trailer->msgh_audit;
}
