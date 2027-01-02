// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// Samples of any format to 32-bit floats and back. Full scale is 1.0: an integer of n bits is
// divided by 2^(n-1). Back, it is rounded to the nearest, ties to even, and limited; what is not a
// number becomes 0. Integers of up to 25 bits survive the way through float.
//
// Nothing here takes memory, waits or fails. The vector forms give the bytes of the scalar one, for
// every length and alignment (ADR-1241). Source and target must not overlap.

#ifndef AUDIO_CONVERT_H
#define AUDIO_CONVERT_H

#include "audio_format.h"

// `count` samples that lie one after the other, `format->bytes` each, at any address.
void audio_to_float(const struct audio_format *format, const void *source, float *target,
                    size_t count);
void audio_from_float(const struct audio_format *format, const float *source, void *target,
                      size_t count);

// One buffer of `channels` side by side, and one buffer for each channel.
void audio_interleave(const float *const *sources, uint32_t channels, float *target, size_t frames);
void audio_deinterleave(const float *source, uint32_t channels, float *const *targets,
                        size_t frames);

#endif
