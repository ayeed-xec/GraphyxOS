// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// MP3 and the two older layers of MPEG sound: one packet after another, decoded into floats.

#ifndef AUDIO_MP3_H
#define AUDIO_MP3_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define AUDIO_MP3_FRAMES 1152u // the most of a packet
// A packet of layer 3 uses bytes of those before it. Who begins in the middle of a file decodes
// this many packets first, and drops what they give.
#define AUDIO_MP3_BEFORE 10u

// What a decoder remembers from one packet to the next. All zeros before the first one.
struct audio_mp3 {
    _Alignas(16) uint8_t state[6688];
};

// Decodes a packet, with its header, into `channels` channels side by side: 1 or 2, whatever the
// packet has. `samples` has room for AUDIO_MP3_FRAMES frames. Returns how many there are, or 0
// when it is no packet. When the packet is damaged, or needs bytes of one that was not decoded,
// its frames are silent and `whole` is false.
uint32_t audio_mp3_decode(struct audio_mp3 *decoder, const uint8_t *bytes, size_t count,
                          uint32_t channels, float *samples, bool *whole);

#endif
