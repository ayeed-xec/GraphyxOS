// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// What the bytes of a linear or companded sample mean (Docs/spec/audio.md, "The sound core").

#ifndef AUDIO_FORMAT_H
#define AUDIO_FORMAT_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

// The fields and the numbers of CoreAudioTypes' AudioStreamBasicDescription. The public header is
// CoreAudioTypes.framework's; a test there holds the two together.
struct audio_description {
    double sample_rate;
    uint32_t format_id;
    uint32_t format_flags;
    uint32_t bytes_per_packet;
    uint32_t frames_per_packet;
    uint32_t bytes_per_frame;
    uint32_t channels_per_frame;
    uint32_t bits_per_channel;
    uint32_t reserved;
};

enum {
    AUDIO_ID_LINEAR_PCM = 0x6c70636d, // 'lpcm'
    AUDIO_ID_ULAW = 0x756c6177,       // 'ulaw'
    AUDIO_ID_ALAW = 0x616c6177,       // 'alaw'
};

enum {
    AUDIO_FLAG_FLOAT = 1u << 0,
    AUDIO_FLAG_BIG_ENDIAN = 1u << 1,
    AUDIO_FLAG_SIGNED_INTEGER = 1u << 2,
    AUDIO_FLAG_PACKED = 1u << 3,
    AUDIO_FLAG_ALIGNED_HIGH = 1u << 4,
    AUDIO_FLAG_NON_INTERLEAVED = 1u << 5,
    AUDIO_FLAG_NON_MIXABLE = 1u << 6,
    AUDIO_FLAG_FRACTION_SHIFT = 7, // of an integer with a fixed point: the bits behind the point
    AUDIO_FLAG_FRACTION_MASK = 0x3fu << AUDIO_FLAG_FRACTION_SHIFT,
};

#define AUDIO_MAX_CHANNELS 1024u
#define AUDIO_MAX_RATE 3072000.0

enum audio_encoding {
    AUDIO_SIGNED,
    AUDIO_UNSIGNED, // the middle is 2^(bits-1)
    AUDIO_FLOAT,    // 32 or 64 bits
    AUDIO_ULAW,     // G.711, 8 bits
    AUDIO_ALAW,
};

// One sample, and how samples lie beside each other. audio_format_read makes only valid ones.
struct audio_format {
    enum audio_encoding encoding;
    uint8_t bytes;    // that one sample takes: 1 to 4, or 8
    uint8_t bits;     // of them that count: 8 to 32, or 64
    uint8_t fraction; // bits behind the point: full scale is 2^(bits-1-fraction)
    bool big_endian;
    bool aligned_high; // the bits that count are the high ones
    bool interleaved;
    uint32_t channels;
    uint32_t frame_bytes; // in one buffer: of all channels, or of one when they are apart
    double rate;
};

// false: the description contradicts itself, or is not of a format that is read here.
bool audio_format_read(const struct audio_description *description, struct audio_format *format);

// The description of a valid format, as audio_format_read takes it.
struct audio_description audio_format_describe(const struct audio_format *format);

#endif
