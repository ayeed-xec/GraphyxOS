// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// The Mach messages between programs and the service for sound (ADR-1260). A program sends CONNECT
// to the name that launchd knows, and gets a port of its own, on which it asks. The bytes of a
// question, of an answer and of a notice are those of audio_message.h, behind the header. Memory is
// handed over as rights to it, never as an address.

#ifndef AUDIO_PORT_H
#define AUDIO_PORT_H

#include <mach/mach.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "audio_message.h"

#define AUDIO_PORT_NAME "com.apple.audio.audiohald"
#define AUDIO_PORT_OTHER_NAME "com.apple.audio.coreaudiod"
#define AUDIO_PORT_VERSION 1u

enum {
    AUDIO_PORT_CONNECT = 0x41550001,
    AUDIO_PORT_ACCEPT,
    AUDIO_PORT_QUESTION,
    AUDIO_PORT_ANSWER,
    AUDIO_PORT_MAP,
    AUDIO_PORT_MAPPED,
    AUDIO_PORT_NOTICE,
};

// To the service, with a right to answer once.
struct audio_port_connect {
    mach_msg_header_t header;
    mach_msg_body_t body;
    mach_msg_port_descriptor_t notices; // a send right to where the program hears of changes
    uint32_t version;
};
struct audio_port_accept {
    mach_msg_header_t header;
    mach_msg_body_t body;
    mach_msg_port_descriptor_t connection; // null: refused
};

// On the connection: the memory of a stream that is open.
struct audio_port_map {
    mach_msg_header_t header;
    uint32_t device;
};
struct audio_port_mapped {
    mach_msg_header_t header;
    mach_msg_body_t body;
    mach_msg_port_descriptor_t ring; // both null: there is no such stream
    mach_msg_port_descriptor_t page; // can only be read
    uint64_t ring_size;
};

// Room for the longest message and what the kernel puts behind it.
union audio_port_buffer {
    mach_msg_header_t header;
    uint8_t bytes[sizeof(mach_msg_header_t) + AUDIO_MESSAGE_MOST + MAX_TRAILER_SIZE];
};

// The header of a message that carries no rights but those in the header itself.
mach_msg_header_t audio_port_header(mach_port_t to, mach_msg_type_name_t how, size_t size,
                                    mach_msg_id_t id);
mach_msg_port_descriptor_t audio_port_right(mach_port_t right, mach_msg_type_name_t how);

// Whether a message carries exactly that many send rights and has that size. Null and dead rights
// count.
bool audio_port_is(const mach_msg_header_t *header, mach_msg_id_t id, size_t size, uint32_t rights);

void audio_port_release(mach_port_t port); // one send right; null and dead ones are allowed

#endif
