// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// Apple Lossless: one packet after another, decoded into integers.

#ifndef AUDIO_ALAC_H
#define AUDIO_ALAC_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define AUDIO_ALAC_CHANNELS 8u
// Frames of a packet. Apple's encoder makes 4,096, and a decoder has to have room for all of them.
#define AUDIO_ALAC_FRAMES 65536u

// What the "magic cookie" says that goes with every stream.
struct audio_alac_info {
    uint32_t frames; // of a packet, unless it says that it has fewer
    uint32_t bits;   // 16, 20, 24 or 32
    uint32_t channels;
    uint32_t most_bytes; // of a packet, 0 when it is not known
    uint32_t rate;
    uint32_t layout_tag; // of CoreAudioTypes; 0 for channels in a row without a meaning
    uint8_t history, first_history, most_bits; // how the lengths of the codes follow the sound
};

// False when it is not such a cookie, or says what cannot be.
bool audio_alac_read_info(const uint8_t *cookie, size_t count, struct audio_alac_info *info);

// Decodes a packet. `samples` has room for info->frames frames, and gets the channels side by side
// in the order of the stream, each as an integer of info->bits. `work` has room for
// audio_alac_work(info) numbers. Returns how many frames there are, or 0 when it is damaged.
size_t audio_alac_work(const struct audio_alac_info *info);
uint32_t audio_alac_decode(const struct audio_alac_info *info, const uint8_t *bytes, size_t count,
                           int32_t *work, int32_t *samples);

#endif
