// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// The sound that packets.h was made from: two waves of whole numbers and a little noise, with a
// piece of silence.

#ifndef ALAC_SIGNAL_H
#define ALAC_SIGNAL_H

#include <stdint.h>

static inline void make_signal(int32_t *samples, uint32_t frames, uint32_t channels, uint32_t bits)
{
    uint32_t noise = 1;
    for (uint32_t i = 0; i < frames * channels; i++) {
        const int32_t frame = (int32_t)(i / channels), channel = (int32_t)(i % channels);
        const int32_t slow = (frame * (5 + channel)) % 200, fast = (frame * 31) % 64;
        int32_t value = (slow < 100 ? slow : 200 - slow) * 40 + (fast < 32 ? fast : 64 - fast) * 9;
        noise = noise * 1103515245 + 12345;
        value += (int32_t)(noise >> 28) - 2000;
        const uint32_t more = noise >> 8 & ((1u << (bits - 16)) - 1);
        value = value * (1 << (bits - 16)) + (int32_t)more;
        samples[i] = frame % 100 < 30 ? 0 : value;
    }
}

#endif
