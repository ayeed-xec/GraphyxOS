// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

#include "audio_convert.h"

#include <math.h>
#include <string.h>

#include "kernels.h"

// Samples that need their bytes turned go through a buffer of this many, on the stack.
#define TURN 256u

static void turn_bytes(const uint8_t *source, uint8_t *target, size_t bytes, size_t count)
{
    switch (bytes) {
    case 2:
        for (size_t i = 0; i < count; i++) {
            uint16_t value;
            memcpy(&value, source + 2 * i, 2);
            value = __builtin_bswap16(value);
            memcpy(target + 2 * i, &value, 2);
        }
        break;
    case 3:
        for (size_t i = 0; i < count; i++) {
            target[3 * i] = source[3 * i + 2];
            target[3 * i + 1] = source[3 * i + 1];
            target[3 * i + 2] = source[3 * i];
        }
        break;
    case 4:
        for (size_t i = 0; i < count; i++) {
            uint32_t value;
            memcpy(&value, source + 4 * i, 4);
            value = __builtin_bswap32(value);
            memcpy(target + 4 * i, &value, 4);
        }
        break;
    default:
        for (size_t i = 0; i < count; i++) {
            uint64_t value;
            memcpy(&value, source + 8 * i, 8);
            value = __builtin_bswap64(value);
            memcpy(target + 8 * i, &value, 8);
        }
        break;
    }
}

// ITU-T G.711. The 14 bits of mu-law and the 13 of A-law, on the scale of 16 bits.
static int32_t decode_ulaw(uint8_t code)
{
    const uint32_t turned = (uint8_t)~code;
    const int32_t size = (int32_t)((((turned & 15) << 3) + 132) << ((turned >> 4) & 7)) - 132;
    return (turned & 128) ? -size : size;
}

static int32_t decode_alaw(uint8_t code)
{
    const uint32_t turned = code ^ 0x55u;
    const uint32_t segment = (turned >> 4) & 7;
    const uint32_t step = ((turned & 15) << 4) + 8;
    const int32_t size = (int32_t)(segment ? (step + 256) << (segment - 1) : step);
    return (turned & 128) ? size : -size;
}

static uint32_t top_bit(uint32_t value)
{
    return 31u - (uint32_t)__builtin_clz(value);
}

// From a value on the scale of 16 bits, limited to it.
static uint8_t encode_ulaw(int32_t value)
{
    const uint32_t sign = value < 0 ? 128 : 0;
    uint32_t size = (uint32_t)(value < 0 ? -value : value);
    size = (size > 32635 ? 32635 : size) + 132;
    const uint32_t segment = top_bit(size) - 7;
    return (uint8_t) ~(sign | segment << 4 | ((size >> (segment + 3)) & 15));
}

static uint8_t encode_alaw(int32_t value)
{
    // Below zero the steps begin one later, so that no code is for both sides.
    const uint32_t sign = value < 0 ? 0 : 128;
    uint32_t size = (uint32_t)(value < 0 ? -value - 1 : value);
    size = size > 32767 ? 32767 : size;
    const uint32_t segment = size < 256 ? 0 : top_bit(size) - 7;
    const uint32_t step = size >> (segment ? segment + 3 : 4);
    return (uint8_t)((sign | segment << 4 | (step & 15)) ^ 0x55u);
}

static int32_t whole16(float value)
{
    const float scaled = value * 32768.0f;
    if (scaled != scaled) {
        return 0;
    }
    return scaled >= 32767.0f ? 32767 : scaled <= -32768.0f ? -32768 : (int32_t)lrintf(scaled);
}

// Where the lowest bit that counts is in a little-endian sample.
static uint32_t low_bit(const struct audio_format *f)
{
    return f->aligned_high ? f->bytes * 8u - f->bits : 0;
}

static void integers_to_float(const struct audio_format *f, const uint8_t *source, float *target,
                              size_t count)
{
    const struct audio_reader reader = {
        .shift = 32u - f->bits - low_bit(f),
        .mask = ~UINT32_C(0) << (32 - f->bits),
        .flip = f->encoding == AUDIO_UNSIGNED ? 0x80000000u : 0,
        // The sample is at the top of 32 bits now, 32 - bits above its own place.
        .scale = ldexpf(1.0f, f->fraction ? f->bits - 32 - f->fraction : -31),
    };
    const struct audio_kernels *kernels = audio_kernels();
    (f->bytes == 2   ? kernels->load16
     : f->bytes == 3 ? kernels->load24
                     : kernels->load32)(source, target, count, &reader);
}

static void float_to_integers(const struct audio_format *f, const float *source, uint8_t *target,
                              size_t count)
{
    const struct audio_quantizer q = {
        .scale = ldexpf(1.0f, f->fraction ? f->fraction : f->bits - 1),
        .low = (int32_t) - (INT64_C(1) << (f->bits - 1)),
        .high = (int32_t)((INT64_C(1) << (f->bits - 1)) - 1),
        .middle = f->encoding == AUDIO_UNSIGNED ? 1u << (f->bits - 1) : 0,
        .shift = low_bit(f),
    };
    const struct audio_kernels *kernels = audio_kernels();
    (f->bytes == 2   ? kernels->store16
     : f->bytes == 3 ? kernels->store24
                     : kernels->store32)(source, target, count, &q);
}

static void bytes_to_float(const struct audio_format *f, const uint8_t *source, float *target,
                           size_t count)
{
    for (size_t i = 0; i < count; i++) {
        switch (f->encoding) {
        case AUDIO_ULAW:
            target[i] = (float)decode_ulaw(source[i]) * 0x1p-15f;
            break;
        case AUDIO_ALAW:
            target[i] = (float)decode_alaw(source[i]) * 0x1p-15f;
            break;
        default: {
            const int32_t value =
                f->encoding == AUDIO_UNSIGNED ? source[i] - 128 : (int8_t)source[i];
            target[i] = (float)value * ldexpf(1.0f, f->fraction ? -f->fraction : -7);
            break;
        }
        }
    }
}

static void float_to_bytes(const struct audio_format *f, const float *source, uint8_t *target,
                           size_t count)
{
    for (size_t i = 0; i < count; i++) {
        switch (f->encoding) {
        case AUDIO_ULAW:
            target[i] = encode_ulaw(whole16(source[i]));
            break;
        case AUDIO_ALAW:
            target[i] = encode_alaw(whole16(source[i]));
            break;
        default: {
            const float scaled = source[i] * ldexpf(1.0f, f->fraction ? f->fraction : 7);
            const int32_t value = scaled != scaled    ? 0
                                  : scaled >= 127.0f  ? 127
                                  : scaled <= -128.0f ? -128
                                                      : (int32_t)lrintf(scaled);
            target[i] = (uint8_t)(f->encoding == AUDIO_UNSIGNED ? value + 128 : value);
            break;
        }
        }
    }
}

static void to_float(const struct audio_format *f, const uint8_t *source, float *target,
                     size_t count)
{
    if (f->encoding == AUDIO_FLOAT && f->bytes == 4) {
        memcpy(target, source, count * 4);
    }
    else if (f->encoding == AUDIO_FLOAT) {
        for (size_t i = 0; i < count; i++) {
            double value;
            memcpy(&value, source + 8 * i, 8);
            target[i] = (float)value;
        }
    }
    else if (f->bytes == 1) {
        bytes_to_float(f, source, target, count);
    }
    else {
        integers_to_float(f, source, target, count);
    }
}

static void from_float(const struct audio_format *f, const float *source, uint8_t *target,
                       size_t count)
{
    if (f->encoding == AUDIO_FLOAT && f->bytes == 4) {
        memcpy(target, source, count * 4);
    }
    else if (f->encoding == AUDIO_FLOAT) {
        for (size_t i = 0; i < count; i++) {
            const double value = (double)source[i];
            memcpy(target + 8 * i, &value, 8);
        }
    }
    else if (f->bytes == 1) {
        float_to_bytes(f, source, target, count);
    }
    else {
        float_to_integers(f, source, target, count);
    }
}

void audio_to_float(const struct audio_format *f, const void *source, float *target, size_t count)
{
    const uint8_t *from = source;
    if (!f->big_endian) {
        to_float(f, from, target, count);
        return;
    }
    uint8_t turned[TURN * 8];
    while (count > 0) {
        const size_t some = count < TURN ? count : TURN;
        turn_bytes(from, turned, f->bytes, some);
        to_float(f, turned, target, some);
        from += some * f->bytes;
        target += some;
        count -= some;
    }
}

void audio_from_float(const struct audio_format *f, const float *source, void *target, size_t count)
{
    uint8_t *to = target;
    if (!f->big_endian) {
        from_float(f, source, to, count);
        return;
    }
    uint8_t turned[TURN * 8];
    while (count > 0) {
        const size_t some = count < TURN ? count : TURN;
        from_float(f, source, turned, some);
        turn_bytes(turned, to, f->bytes, some);
        source += some;
        to += some * f->bytes;
        count -= some;
    }
}

void audio_interleave(const float *const *sources, uint32_t channels, float *target, size_t frames)
{
    if (channels == 2) {
        // The compiler makes vectors of it when it knows the distance.
        const float *left = sources[0], *right = sources[1];
        for (size_t i = 0; i < frames; i++) {
            target[2 * i] = left[i];
            target[2 * i + 1] = right[i];
        }
        return;
    }
    for (uint32_t channel = 0; channel < channels; channel++) {
        const float *source = sources[channel];
        for (size_t i = 0; i < frames; i++) {
            target[i * channels + channel] = source[i];
        }
    }
}

void audio_deinterleave(const float *source, uint32_t channels, float *const *targets,
                        size_t frames)
{
    if (channels == 2) {
        float *left = targets[0], *right = targets[1];
        for (size_t i = 0; i < frames; i++) {
            left[i] = source[2 * i];
            right[i] = source[2 * i + 1];
        }
        return;
    }
    for (uint32_t channel = 0; channel < channels; channel++) {
        float *target = targets[channel];
        for (size_t i = 0; i < frames; i++) {
            target[i] = source[i * channels + channel];
        }
    }
}
