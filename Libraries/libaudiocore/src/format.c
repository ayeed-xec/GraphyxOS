// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

#include "audio_format.h"

// false when the sample is none that a description can have.
static bool read_linear(const struct audio_description *d, struct audio_format *f, uint32_t bytes)
{
    const uint32_t flags = d->format_flags;
    const uint32_t bits = d->bits_per_channel;
    const uint32_t fraction = (flags & AUDIO_FLAG_FRACTION_MASK) >> AUDIO_FLAG_FRACTION_SHIFT;

    if (flags & AUDIO_FLAG_FLOAT) {
        if ((bits != 32 && bits != 64) || bytes != bits / 8 || fraction != 0) {
            return false;
        }
        f->encoding = AUDIO_FLOAT;
    }
    else {
        if (bits < 8 || bits > 32 || bytes > 4 || bits > bytes * 8 || fraction >= bits) {
            return false;
        }
        f->encoding = (flags & AUDIO_FLAG_SIGNED_INTEGER) ? AUDIO_SIGNED : AUDIO_UNSIGNED;
    }
    if ((flags & AUDIO_FLAG_PACKED) && bits != bytes * 8) {
        return false;
    }
    f->bits = (uint8_t)bits;
    f->bytes = (uint8_t)bytes;
    f->fraction = (uint8_t)fraction;
    f->big_endian = bytes > 1 && (flags & AUDIO_FLAG_BIG_ENDIAN);
    f->aligned_high = bits != bytes * 8 && (flags & AUDIO_FLAG_ALIGNED_HIGH);
    f->interleaved = !(flags & AUDIO_FLAG_NON_INTERLEAVED);
    return true;
}

bool audio_format_read(const struct audio_description *d, struct audio_format *format)
{
    // Written so that a rate that is not a number fails as well.
    if (!(d->sample_rate >= 0.0 && d->sample_rate <= AUDIO_MAX_RATE)) {
        return false;
    }
    if (d->channels_per_frame == 0 || d->channels_per_frame > AUDIO_MAX_CHANNELS ||
        d->frames_per_packet != 1 || d->bytes_per_packet != d->bytes_per_frame) {
        return false;
    }

    struct audio_format f = {
        .channels = d->channels_per_frame,
        .frame_bytes = d->bytes_per_frame,
        .rate = d->sample_rate,
        .interleaved = true,
    };
    switch (d->format_id) {
    case AUDIO_ID_LINEAR_PCM: {
        const uint32_t apart = d->format_flags & AUDIO_FLAG_NON_INTERLEAVED;
        const uint32_t beside = apart ? 1 : d->channels_per_frame;
        if (d->bytes_per_frame == 0 || d->bytes_per_frame % beside != 0 ||
            !read_linear(d, &f, d->bytes_per_frame / beside)) {
            return false;
        }
        break;
    }
    case AUDIO_ID_ULAW:
    case AUDIO_ID_ALAW:
        if (d->bytes_per_frame != d->channels_per_frame ||
            (d->bits_per_channel != 8 && d->bits_per_channel != 0)) {
            return false;
        }
        f.encoding = d->format_id == AUDIO_ID_ULAW ? AUDIO_ULAW : AUDIO_ALAW;
        f.bits = 8;
        f.bytes = 1;
        break;
    default:
        return false;
    }
    *format = f;
    return true;
}

struct audio_description audio_format_describe(const struct audio_format *f)
{
    struct audio_description d = {
        .sample_rate = f->rate,
        .format_id = AUDIO_ID_LINEAR_PCM,
        .bytes_per_packet = f->frame_bytes,
        .frames_per_packet = 1,
        .bytes_per_frame = f->frame_bytes,
        .channels_per_frame = f->channels,
        .bits_per_channel = f->bits,
    };
    switch (f->encoding) {
    case AUDIO_ULAW:
        d.format_id = AUDIO_ID_ULAW;
        return d;
    case AUDIO_ALAW:
        d.format_id = AUDIO_ID_ALAW;
        return d;
    case AUDIO_FLOAT:
        d.format_flags |= AUDIO_FLAG_FLOAT;
        break;
    case AUDIO_SIGNED:
        d.format_flags |= AUDIO_FLAG_SIGNED_INTEGER;
        break;
    case AUDIO_UNSIGNED:
        break;
    }
    if (f->bits == f->bytes * 8) {
        d.format_flags |= AUDIO_FLAG_PACKED;
    }
    else if (f->aligned_high) {
        d.format_flags |= AUDIO_FLAG_ALIGNED_HIGH;
    }
    if (f->big_endian) {
        d.format_flags |= AUDIO_FLAG_BIG_ENDIAN;
    }
    if (!f->interleaved) {
        d.format_flags |= AUDIO_FLAG_NON_INTERLEAVED;
    }
    d.format_flags |= (uint32_t)f->fraction << AUDIO_FLAG_FRACTION_SHIFT;
    return d;
}
