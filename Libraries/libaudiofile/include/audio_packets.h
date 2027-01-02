// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// Files whose sound is compressed: where each packet is and how many frames it gives.

#ifndef AUDIO_PACKETS_H
#define AUDIO_PACKETS_H

#include "audio_file.h"

#define AUDIO_ID_AAC AUDIO_CODE('a', 'a', 'c', ' ')
#define AUDIO_ID_ALAC AUDIO_CODE('a', 'l', 'a', 'c')
#define AUDIO_ID_MP1 AUDIO_CODE('.', 'm', 'p', '1')
#define AUDIO_ID_MP2 AUDIO_CODE('.', 'm', 'p', '2')
#define AUDIO_ID_MP3 AUDIO_CODE('.', 'm', 'p', '3')

// Bytes of a table, read ahead.
struct audio_ahead {
    uint64_t place;
    uint32_t filled;
    uint8_t bytes[256];
};

// A packet. Begin with one that is all zeros.
struct audio_packet {
    uint64_t place;
    uint32_t bytes;
    uint32_t frames; // 0 when the file does not say it
    uint64_t index;
    uint64_t
        first_frame; // counted from the first packet, with what the encoder put before the sound

    // Where the walk goes on.
    bool begun;
    uint64_t next_place;
    uint64_t at;
    uint64_t used; // bytes of all packets so far
    uint32_t chunk, chunk_left, run, per_chunk, time, time_left, delta;
    struct audio_ahead sizes, chunks, runs, times;
};

// The next packet, or false behind the last one. Packets that together are larger than the file end
// it too, as they would have to lie in one another. So every packet of a file is found in one pass,
// and a caller that jumps about keeps a list of them.
bool audio_file_next_packet(const struct audio_file *file, struct audio_packet *packet);

#endif
