// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

#include "message.h"

unsigned char *xpc_message_build(mach_port_t remote, mach_port_t local,
                                 mach_msg_type_name_t local_type,
                                 const struct xpc_serialized *serialized, size_t capacity)
{
    int complex = serialized->port_count != 0 || serialized->length > XPC_INLINE_MAX;
    size_t total = sizeof(mach_msg_header_t);
    mach_msg_header_t *header;
    unsigned char *buffer;

    if (complex) {
        total += sizeof(mach_msg_body_t) + sizeof(mach_msg_ool_descriptor_t) +
                 serialized->port_count * sizeof(mach_msg_port_descriptor_t);
    }
    else {
        total += serialized->length;
    }
    total = (total + 7) & ~(size_t)7;
    buffer = calloc(1, total > capacity ? total : capacity);
    if (buffer == NULL) {
        return NULL;
    }
    header = (mach_msg_header_t *)(void *)buffer;
    header->msgh_bits =
        MACH_MSGH_BITS(MACH_MSG_TYPE_COPY_SEND, local != MACH_PORT_NULL ? local_type : 0);
    header->msgh_size = (mach_msg_size_t)total;
    header->msgh_remote_port = remote;
    header->msgh_local_port = local;
    header->msgh_id = (mach_msg_id_t)XPC_MESSAGE_ID;
    if (complex) {
        unsigned char *cursor = buffer + sizeof(*header);
        mach_msg_body_t body = {.msgh_descriptor_count =
                                    1 + (mach_msg_size_t)serialized->port_count};
        mach_msg_ool_descriptor_t ool;

        header->msgh_bits |= MACH_MSGH_BITS_COMPLEX;
        memcpy(cursor, &body, sizeof(body));
        cursor += sizeof(body);
        memset(&ool, 0, sizeof(ool));
        ool.address = serialized->data;
        ool.size = (mach_msg_size_t)serialized->length;
        ool.deallocate = FALSE;
        ool.copy = MACH_MSG_VIRTUAL_COPY;
        ool.type = MACH_MSG_OOL_DESCRIPTOR;
        memcpy(cursor, &ool, sizeof(ool));
        cursor += sizeof(ool);
        for (size_t i = 0; i < serialized->port_count; i++) {
            mach_msg_port_descriptor_t port;

            memset(&port, 0, sizeof(port));
            port.name = serialized->ports[i];
            port.disposition = MACH_MSG_TYPE_COPY_SEND;
            port.type = MACH_MSG_PORT_DESCRIPTOR;
            memcpy(cursor, &port, sizeof(port));
            cursor += sizeof(port);
        }
    }
    else {
        memcpy(buffer + sizeof(*header), serialized->data, serialized->length);
    }
    return buffer;
}

mach_msg_return_t xpc_message_send(mach_port_t remote, mach_port_t inbox,
                                   const struct xpc_serialized *serialized,
                                   mach_msg_timeout_t timeout)
{
    unsigned char *buffer =
        xpc_message_build(remote, inbox, MACH_MSG_TYPE_MAKE_SEND, serialized, 0);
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
 * Accepts the two shapes xpc_message_build() makes: a payload after the header, or one
 * out-of-line payload followed by send rights. Takes nothing from the message.
 */
bool xpc_message_parse(const mach_msg_header_t *header, const unsigned char *buffer,
                       struct xpc_received *received)
{
    size_t offset = sizeof(*header);

    memset(received, 0, sizeof(*received));
    if ((header->msgh_bits & MACH_MSGH_BITS_COMPLEX) == 0) {
        received->payload = buffer + offset;
        received->payload_length = header->msgh_size - offset;
    }
    else {
        mach_msg_body_t body;
        mach_msg_ool_descriptor_t ool;

        if (header->msgh_size < offset + sizeof(body) + sizeof(ool)) {
            return false;
        }
        memcpy(&body, buffer + offset, sizeof(body));
        offset += sizeof(body);
        memcpy(&ool, buffer + offset, sizeof(ool));
        offset += sizeof(ool);
        if (body.msgh_descriptor_count == 0 || body.msgh_descriptor_count > 1 + XPC_MAX_PORTS ||
            ool.type != MACH_MSG_OOL_DESCRIPTOR) {
            return false;
        }
        received->payload = ool.address;
        received->payload_length = ool.size;
        received->port_count = body.msgh_descriptor_count - 1;
        if (header->msgh_size <
            offset + received->port_count * sizeof(mach_msg_port_descriptor_t)) {
            return false;
        }
        for (size_t i = 0; i < received->port_count; i++) {
            mach_msg_port_descriptor_t port;

            memcpy(&port, buffer + offset, sizeof(port));
            offset += sizeof(port);
            if (port.type != MACH_MSG_PORT_DESCRIPTOR ||
                port.disposition != MACH_MSG_TYPE_PORT_SEND) {
                return false;
            }
            received->ports[i] = port.name;
        }
    }
    if (received->payload == NULL || received->payload_length < sizeof(received->wire)) {
        return false;
    }
    memcpy(&received->wire, received->payload, sizeof(received->wire));
    return received->wire.magic == XPC_WIRE_MAGIC && received->wire.version == XPC_WIRE_VERSION &&
           received->wire.port_count == received->port_count &&
           received->wire.body_length <= received->payload_length - sizeof(received->wire);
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
