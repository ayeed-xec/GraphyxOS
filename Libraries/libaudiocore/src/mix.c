// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// The loops are written so that the compiler makes vectors of them: each sample is worked on alone,
// so every width gives the same bits. Forms by hand were not faster (Tests/host/audiocore_bench).

#include "audio_mix.h"

#include <math.h>
#include <string.h>

static float clean(float sample)
{
    const float number = sample == sample ? sample : 0.0f;
    const float above = number < -AUDIO_LOUDEST ? -AUDIO_LOUDEST : number;
    return above > AUDIO_LOUDEST ? AUDIO_LOUDEST : above;
}

void audio_gain_init(struct audio_gain *gain, float value)
{
    audio_gain_move(gain, value, 0);
}

void audio_gain_move(struct audio_gain *gain, float value, uint32_t frames)
{
    const float to = value > 0.0f ? value : 0.0f; // also when it is not a number
    const float from = frames > 0 ? audio_gain_now(gain) : to;
    *gain = (struct audio_gain){from, to, frames, 0};
}

// The volume of the frame `done` steps on the way.
static float gain_at(const struct audio_gain *gain, uint32_t done)
{
    return gain->from + (gain->to - gain->from) * ((float)done / (float)gain->frames);
}

float audio_gain_now(const struct audio_gain *gain)
{
    return gain->done < gain->frames ? gain_at(gain, gain->done) : gain->to;
}

bool audio_gain_is_one(const struct audio_gain *gain)
{
    return gain->done >= gain->frames && gain->to == 1.0f;
}

// Frames that are left of the way, at most `frames`.
static size_t moving(const struct audio_gain *gain, size_t frames)
{
    const size_t left = gain->frames - gain->done;
    return left < frames ? left : frames;
}

void audio_mix(float *restrict sum, const float *restrict source, uint32_t channels, size_t frames,
               struct audio_gain *gain)
{
    const size_t ramp = moving(gain, frames);
    for (size_t i = 0; i < ramp; i++) {
        const float now = gain_at(gain, ++gain->done);
        for (uint32_t c = 0; c < channels; c++) {
            sum[i * channels + c] += clean(source[i * channels + c]) * now;
        }
    }
    const float to = gain->to;
    const size_t end = frames * channels;
    if (to == 1.0f) {
        for (size_t i = ramp * channels; i < end; i++) {
            sum[i] += clean(source[i]);
        }
    }
    else if (to != 0.0f) {
        for (size_t i = ramp * channels; i < end; i++) {
            sum[i] += clean(source[i]) * to;
        }
    }
}

void audio_scale(float *samples, uint32_t channels, size_t frames, struct audio_gain *gain)
{
    const size_t ramp = moving(gain, frames);
    for (size_t i = 0; i < ramp; i++) {
        const float now = gain_at(gain, ++gain->done);
        for (uint32_t c = 0; c < channels; c++) {
            samples[i * channels + c] *= now;
        }
    }
    const float to = gain->to;
    if (to != 1.0f) {
        const size_t end = frames * channels;
        for (size_t i = ramp * channels; i < end; i++) {
            samples[i] *= to;
        }
    }
}

uint32_t audio_mix_tail(float *restrict sum, const float *restrict last, uint32_t channels,
                        size_t frames, uint32_t place)
{
    for (size_t i = 0; i < frames && place < AUDIO_TAIL; i++) {
        const float now = (float)(AUDIO_TAIL - ++place) / (float)AUDIO_TAIL;
        for (uint32_t c = 0; c < channels; c++) {
            sum[i * channels + c] += clean(last[c]) * now;
        }
    }
    return place;
}

// Every bit of the answer depends on every bit of the place. The steps are those at the end of
// Austin Appleby's MurmurHash3, which is in the public domain.
static uint32_t scatter(uint32_t value)
{
    value ^= value >> 16;
    value *= 0x85ebca6bu;
    value ^= value >> 13;
    value *= 0xc2b2ae35u;
    return value ^ value >> 16;
}

void audio_dither(float *samples, size_t count, unsigned bits, uint32_t *place)
{
    const float step = ldexpf(1.0f, 1 - (int)bits - 16);
    const uint32_t first = *place;
    for (size_t i = 0; i < count; i++) {
        // The difference of two even spreads, each of 16 bits, is the triangle.
        const uint32_t noise = scatter(first + (uint32_t)i);
        samples[i] += (float)((int32_t)(noise >> 16) - (int32_t)(noise & 0xffff)) * step;
    }
    *place = first + (uint32_t)count;
}

void audio_peaks(const float *samples, uint32_t channels, size_t frames, float *peaks)
{
    memset(peaks, 0, channels * sizeof *peaks);
    for (size_t i = 0; i < frames; i++) {
        for (uint32_t c = 0; c < channels; c++) {
            const float size = fabsf(samples[i * channels + c]);
            peaks[c] = size > peaks[c] ? size : peaks[c];
        }
    }
}
