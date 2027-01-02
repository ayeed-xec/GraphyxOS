// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// Adding programs together, volume, and what hides an edge: ramps, tails and dither. Samples are
// 32-bit floats side by side, a frame of `channels` after the other. Nothing here takes memory or
// waits, and no result depends on how a length of sound is cut into calls.

#ifndef AUDIO_MIX_H
#define AUDIO_MIX_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

// No sample of a program counts for more than this, +36 dB. A sum of 2^20 programs is far from the
// end of what a float holds, so one that plays nonsense cannot turn the others into it.
#define AUDIO_LOUDEST 64.0f

// A volume that moves in a straight line to where it was last told to be.
struct audio_gain {
    float from;
    float to;
    uint32_t frames; // of the whole way
    uint32_t done;
};

void audio_gain_init(struct audio_gain *gain, float value);
// Begins where the volume is now. Without frames it is there at once. What is not a number, or is
// below 0, is 0.
void audio_gain_move(struct audio_gain *gain, float value, uint32_t frames);
float audio_gain_now(const struct audio_gain *gain);
// Whether samples pass through it unchanged.
bool audio_gain_is_one(const struct audio_gain *gain);

// sum += source * gain. Samples of the source may be any bits: what is not a number counts as 0,
// and the others are limited to AUDIO_LOUDEST.
void audio_mix(float *sum, const float *source, uint32_t channels, size_t frames,
               struct audio_gain *gain);

// samples *= gain
void audio_scale(float *samples, uint32_t channels, size_t frames, struct audio_gain *gain);

// What is played in place of a program that stopped in the middle: its last frame, going to 0 in a
// straight line over AUDIO_TAIL frames. `place` is where in the tail `sum` begins. Returns the
// place after it.
#define AUDIO_TAIL 64u
uint32_t audio_mix_tail(float *sum, const float *last, uint32_t channels, size_t frames,
                        uint32_t place);

// Adds noise of up to one step of an integer of `bits` to each side, spread as a triangle, so that
// the error of the rounding that follows does not depend on the sound. `place` counts samples, and
// the same place has the same noise.
void audio_dither(float *samples, size_t count, unsigned bits, uint32_t *place);

// The largest size of any sample of each channel, 0 when there is none.
void audio_peaks(const float *samples, uint32_t channels, size_t frames, float *peaks);

#endif
