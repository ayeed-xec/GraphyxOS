// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// What a program and the service say to each other (ADR-1238): a head of fixed size, then a
// qualifier and a value, each filled up to a multiple of 8. Values are the bytes that CoreAudio
// documents for a property, but strings are UTF-8 and no address is ever in one. How the bytes
// travel is not known here.

#ifndef AUDIO_MESSAGE_H
#define AUDIO_MESSAGE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define AUDIO_MESSAGE_VERSION 1u

enum audio_message_kind {
    AUDIO_MESSAGE_HELLO = 1, // the first one of a program
    AUDIO_MESSAGE_SETTABLE,  // is there such a property, and can it be set? The value is a 32-bit 0
                             // or 1
    AUDIO_MESSAGE_SIZE,      // the value is a 32-bit number
    AUDIO_MESSAGE_GET,       // a value in the question is one to convert
    AUDIO_MESSAGE_SET,
    AUDIO_MESSAGE_OPEN,  // a stream to the device `object`. The answer has a struct audio_opened
    AUDIO_MESSAGE_CLOSE, // the same
    AUDIO_MESSAGE_START,
    AUDIO_MESSAGE_STOP,
    AUDIO_MESSAGE_NOTICE, // from the service: a list of struct audio_address, or none when some
                          // were lost
    AUDIO_MESSAGE_KINDS
};

struct audio_address {
    uint32_t object;
    uint32_t selector;
    uint32_t scope;
    uint32_t element;
};

struct audio_message {
    uint32_t size; // of all
    uint16_t version;
    uint16_t kind;
    uint32_t turn;  // the program counts its questions; an answer has the number of its question
    int32_t status; // of an answer: 0, or an error of CoreAudio
    struct audio_address address;
    uint32_t room; // of a question: how large the value may be
    uint32_t qualifier_size;
    uint32_t value_size;
    uint32_t reserved;
};

struct audio_opened {
    uint32_t channels;
    uint32_t ring_frames;
};

#define AUDIO_MESSAGE_MOST_QUALIFIER 1024u
#define AUDIO_MESSAGE_MOST_VALUE 16384u
#define AUDIO_MESSAGE_MOST                                                                         \
    (sizeof(struct audio_message) + AUDIO_MESSAGE_MOST_QUALIFIER + AUDIO_MESSAGE_MOST_VALUE)

// The size that it has with these two sizes, which are within their limits.
size_t audio_message_size(uint32_t qualifier_size, uint32_t value_size);

// Writes it, with size and version filled in. `to` has room for audio_message_size. Gives the size.
size_t audio_message_write(void *to, const struct audio_message *head, const void *qualifier,
                           const void *value);

// Takes a message apart. False when it is not one, whatever the bytes are. The qualifier and the
// value stay where they are and may lie at any address.
bool audio_message_read(const void *bytes, size_t size, struct audio_message *head,
                        const void **qualifier, const void **value);

#endif
