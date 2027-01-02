// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// Converting between sample rates (ADR-1240): each sample of the result is the sound at its time,
// seen through a filter that removes what the lower of the two rates cannot hold.

#ifndef AUDIO_RATE_H
#define AUDIO_RATE_H

#include <stddef.h>
#include <stdint.h>

// Docs/spec/audio.md, "The sound core", has the pass band, stop band and ripple of each.
enum audio_quality {
    AUDIO_QUALITY_LOW,
    AUDIO_QUALITY_MEDIUM,
    AUDIO_QUALITY_HIGH,
    AUDIO_QUALITY_MAX,
};

// One rate is at most this many times the other.
#define AUDIO_RATE_RATIO 256.0

struct audio_rate;

// The bytes that a converter needs, or 0 when the rates, the quality or the count of channels are
// not possible. Memory comes from the caller, aligned to 64 bytes.
size_t audio_rate_size(double from, double to, enum audio_quality quality, uint32_t channels);

// Makes the filter, which takes up to some milliseconds: not for a thread that plays. The
// arguments are those of audio_rate_size, which gave a size for them.
struct audio_rate *audio_rate_init(void *memory, double from, double to, enum audio_quality quality,
                                   uint32_t channels);

// As after audio_rate_init: silence came before, and the first frame made is at the time of the
// first frame taken.
void audio_rate_reset(struct audio_rate *rate);

// Takes up to `frames` of `source` and makes up to `room` of `target`, both with the channels side
// by side, until one of the two is used up. Returns how many it made; `used` is how many it took.
// How the sound is cut into calls does not change the result.
size_t audio_rate_run(struct audio_rate *rate, const float *source, size_t frames, size_t *used,
                      float *target, size_t room);

// How many frames audio_rate_run must be given to make `frames`.
size_t audio_rate_needs(const struct audio_rate *rate, size_t frames);

// A frame is made when this many after its time have come. At the end of a sound, as many frames
// of silence bring out the rest of it.
uint32_t audio_rate_ahead(const struct audio_rate *rate);

#endif
