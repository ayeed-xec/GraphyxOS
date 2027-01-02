// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// The headers of packets in MP3 and AAC files.

#ifndef AUDIO_FILE_STREAM_H
#define AUDIO_FILE_STREAM_H

#include "audio_packets.h"

#define AUDIO_STREAM_HEAD 7u // bytes of the longer kind, without its checksum
#define AUDIO_STREAM_MPEG 4u

// What a header says.
struct stream_packet {
    uint32_t format;
    uint32_t object; // the kind of AAC
    uint32_t rate;
    uint32_t channels;
    uint32_t frames;
    uint32_t head;    // bytes that a decoder does not get
    uint32_t bytes;   // with them, or 0 when the header does not say it
    uint32_t padding; // in `bytes`, when `free`
    bool free;        // the header does not say how long the packet is
};

// A header's bytes at `place`, or NULL when fewer are left before `end`.
const uint8_t *audio_stream_look(const struct audio_file *file, struct audio_ahead *ahead,
                                 uint64_t place, uint64_t end);

bool audio_stream_next(const struct audio_file *file, struct audio_packet *packet);

#endif
