// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// Apple's "Core Audio Format Specification 1.0".

#include <math.h>
#include <string.h>

#include "parts.h"

enum {
    ID_DESCRIPTION = AUDIO_CODE('d', 'e', 's', 'c'),
    ID_LAYOUT = AUDIO_CODE('c', 'h', 'a', 'n'),
    ID_DATA = AUDIO_CODE('d', 'a', 't', 'a'),
    ID_PACKETS = AUDIO_CODE('p', 'a', 'k', 't'),
    ID_COOKIE = AUDIO_CODE('k', 'u', 'k', 'i'),

    FLAG_FLOAT = 1, // and integers are signed
    FLAG_LITTLE_ENDIAN = 2,

    HEAD = 8, // "caff", the version and flags
    DESCRIPTION = 32,
    LAYOUT = 12,  // and after that
    CHANNEL = 20, // for each channel that is described: a label, flags, and where it is
    PACKETS = 24, // before the table: how many, and which frames are sound
    EDITS = 4,    // before the samples: how often they were changed
};

static bool recognise(struct audio_file *file, const uint8_t *head, size_t count)
{
    file->type = AUDIO_FILE_CAF;
    return count >= HEAD && big32(head) == AUDIO_FILE_CAF && head[4] == 0 && head[5] == 1;
}

static bool chunk_at(const struct audio_file *file, uint64_t place, struct audio_chunk *chunk)
{
    uint8_t head[12];
    if (!audio_get(file, place, head, sizeof head)) {
        return false;
    }
    // A size below 0 is a large one here. The samples may have -1: up to the end.
    *chunk = (struct audio_chunk){big32(head), place + sizeof head, big64(head + 4)};
    const uint64_t left = file->size - chunk->place;
    if (chunk->id == ID_DATA && chunk->bytes > left && is_holder(file, chunk)) {
        chunk->bytes = left;
    }
    return true;
}

static size_t chunk_head(const struct audio_file *file, uint32_t id, uint64_t bytes, uint8_t *head)
{
    (void)file;
    put_big(head, id, 4);
    put_big(head + 4, bytes, 8);
    return 12;
}

static enum audio_file_error read_description(struct audio_file *file,
                                              const struct audio_chunk *chunk)
{
    uint8_t c[DESCRIPTION];
    if (chunk->bytes < sizeof c) {
        return AUDIO_FILE_INVALID;
    }
    if (!audio_get(file, chunk->place, c, sizeof c)) {
        return AUDIO_FILE_READ_FAILED;
    }
    struct audio_description *d = &file->description;
    const uint64_t rate = big64(c);
    memcpy(&d->sample_rate, &rate, sizeof rate);
    d->format_id = big32(c + 8);
    d->bytes_per_packet = d->bytes_per_frame = big32(c + 16);
    d->frames_per_packet = big32(c + 20);
    d->channels_per_frame = big32(c + 24);
    d->bits_per_channel = big32(c + 28);
    if (!(d->sample_rate > 0) || d->channels_per_frame == 0) {
        return AUDIO_FILE_INVALID;
    }
    if (d->format_id == AUDIO_ID_LINEAR_PCM) {
        const uint32_t flags = big32(c + 12);
        const uint64_t samples = (uint64_t)d->channels_per_frame * d->bits_per_channel;
        d->format_flags = flags & FLAG_FLOAT ? AUDIO_FLAG_FLOAT : AUDIO_FLAG_SIGNED_INTEGER;
        d->format_flags |= samples == (uint64_t)d->bytes_per_frame * 8 ? AUDIO_FLAG_PACKED
                                                                       : AUDIO_FLAG_ALIGNED_HIGH;
        if (!(flags & FLAG_LITTLE_ENDIAN) && d->bytes_per_frame > d->channels_per_frame) {
            d->format_flags |= AUDIO_FLAG_BIG_ENDIAN;
        }
    }
    struct audio_format format;
    if (d->format_id != AUDIO_ID_LINEAR_PCM) {
        struct audio_description one = *d; // mu-law or A-law?
        one.bits_per_channel = 8;
        if (audio_format_read(&one, &format)) {
            *d = one;
        }
        else {
            d->format_flags = big32(c + 12);
            d->bytes_per_frame = 0;
        }
        return isfinite(d->sample_rate) ? AUDIO_FILE_OK : AUDIO_FILE_BAD_FORMAT;
    }
    return audio_format_read(d, &format) ? AUDIO_FILE_OK : AUDIO_FILE_BAD_FORMAT;
}

static enum audio_file_error read_packets(struct audio_file *file, const struct audio_chunk *chunk)
{
    uint8_t c[PACKETS];
    if (chunk->bytes < sizeof c) {
        return AUDIO_FILE_INVALID;
    }
    if (!audio_get(file, chunk->place, c, sizeof c)) {
        return AUDIO_FILE_READ_FAILED;
    }
    struct audio_packet_table *p = &file->packets;
    if (big64(c) > INT64_MAX || big64(c + 8) > INT64_MAX || big32(c + 16) > INT32_MAX ||
        big32(c + 20) > INT32_MAX) {
        return AUDIO_FILE_INVALID;
    }
    p->count = big64(c);
    p->has_valid = true;
    p->valid = big64(c + 8);
    p->priming = big32(c + 16);
    p->remainder = big32(c + 20);
    p->sizes = (struct audio_chunk){ID_PACKETS, chunk->place + PACKETS, chunk->bytes - PACKETS};
    return AUDIO_FILE_OK;
}

// Packets of one size and one number of frames have no table, and others need one.
static enum audio_file_error complete_packets(struct audio_file *file)
{
    const struct audio_description *d = &file->description;
    if (d->bytes_per_frame != 0) {
        file->packets = (struct audio_packet_table){0};
        return AUDIO_FILE_OK;
    }
    file->packets.size = d->bytes_per_packet;
    if (d->bytes_per_packet != 0 && d->frames_per_packet != 0) {
        file->packets.count = file->data.bytes / d->bytes_per_packet;
        return AUDIO_FILE_OK;
    }
    return file->packets.sizes.place != 0 ? AUDIO_FILE_OK : AUDIO_FILE_INVALID;
}

// A layout that is not one of as many channels is as good as none.
static enum audio_file_error read_layout(struct audio_file *file, const struct audio_chunk *chunk)
{
    uint8_t c[LAYOUT];
    if (chunk->bytes < sizeof c) {
        return AUDIO_FILE_INVALID;
    }
    if (!audio_get(file, chunk->place, c, sizeof c)) {
        return AUDIO_FILE_READ_FAILED;
    }
    const uint32_t tag = big32(c);
    const uint32_t count = big32(c + 8);
    struct audio_layout layout;
    bool known;
    if (tag == AUDIO_TAG_USE_BITMAP) {
        known = audio_layout_from_bitmap(&layout, big32(c + 4));
    }
    else if (tag != AUDIO_TAG_USE_DESCRIPTIONS) {
        known = audio_layout_from_tag(&layout, tag);
    }
    else if (count > AUDIO_LAYOUT_CHANNELS) {
        known = false;
    }
    else {
        uint32_t labels[AUDIO_LAYOUT_CHANNELS];
        if ((chunk->bytes - LAYOUT) / CHANNEL < count) {
            return AUDIO_FILE_INVALID;
        }
        for (uint32_t i = 0; i < count; i++) {
            uint8_t label[4];
            if (!audio_get(file, chunk->place + LAYOUT + (uint64_t)i * CHANNEL, label, 4)) {
                return AUDIO_FILE_READ_FAILED;
            }
            labels[i] = big32(label);
        }
        known = audio_layout_from_labels(&layout, labels, count);
    }
    if (known && layout.channels == file->description.channels_per_frame) {
        file->has_layout = true;
        file->layout = layout;
    }
    return AUDIO_FILE_OK;
}

static enum audio_file_error open(struct audio_file *file)
{
    file->first_chunk = HEAD;
    struct audio_chunk chunk = {0};
    uint32_t count = 0;
    while (audio_chunk_next(file, file->size, &chunk)) {
        enum audio_file_error error = AUDIO_FILE_OK;
        if (++count > AUDIO_FILE_CHUNKS || (count == 1) != (chunk.id == ID_DESCRIPTION)) {
            return AUDIO_FILE_INVALID;
        }
        if (chunk.id == ID_DESCRIPTION) {
            error = read_description(file, &chunk);
        }
        else if (chunk.id == ID_LAYOUT && !file->has_layout) {
            error = read_layout(file, &chunk);
        }
        else if (chunk.id == ID_PACKETS && file->packets.sizes.place == 0) {
            error = read_packets(file, &chunk);
        }
        else if (chunk.id == ID_COOKIE) {
            file->packets.cookie = chunk;
        }
        else if (chunk.id == ID_DATA && file->holder.place == 0) {
            file->holder = chunk;
        }
        if (error != AUDIO_FILE_OK) {
            return error;
        }
        file->end = chunk.place + chunk.bytes;
    }
    if (file->holder.place == 0 || file->holder.bytes < EDITS) {
        return AUDIO_FILE_INVALID;
    }
    file->data =
        (struct audio_chunk){ID_DATA, file->holder.place + EDITS, file->holder.bytes - EDITS};
    return complete_packets(file);
}

static enum audio_file_error create(struct audio_file *file)
{
    const struct audio_description *d = &file->description;
    struct audio_format format;
    if (!audio_format_read(d, &format) || !format.interleaved || format.fraction != 0 ||
        format.encoding == AUDIO_UNSIGNED || !(format.rate > 0) ||
        (format.bits < format.bytes * 8 && !format.aligned_high)) {
        return AUDIO_FILE_BAD_FORMAT;
    }
    uint8_t head[HEAD + 12 + DESCRIPTION + 12 + LAYOUT + AUDIO_LAYOUT_CHANNELS * CHANNEL + 12 +
                 EDITS] = {0};
    put_big(head, AUDIO_FILE_CAF, 4);
    put_big(head + 4, 1, 2);
    size_t at = HEAD;

    at += chunk_head(file, ID_DESCRIPTION, DESCRIPTION, head + at);
    const bool linear = d->format_id == AUDIO_ID_LINEAR_PCM;
    uint64_t rate;
    memcpy(&rate, &d->sample_rate, sizeof rate);
    put_big(head + at, rate, 8);
    put_big(head + at + 8, d->format_id, 4);
    put_big(head + at + 12,
            linear ? (format.encoding == AUDIO_FLOAT ? FLAG_FLOAT : 0u) |
                         (format.big_endian ? 0u : FLAG_LITTLE_ENDIAN)
                   : 0u,
            4);
    put_big(head + at + 16, format.frame_bytes, 4);
    put_big(head + at + 20, 1, 4);
    put_big(head + at + 24, format.channels, 4);
    put_big(head + at + 28, linear ? format.bits : 0u, 4);
    at += DESCRIPTION;

    if (file->has_layout) {
        const uint32_t tag = audio_layout_tag(&file->layout);
        const uint32_t count = tag == AUDIO_TAG_USE_DESCRIPTIONS ? file->layout.channels : 0;
        at += chunk_head(file, ID_LAYOUT, LAYOUT + count * CHANNEL, head + at);
        put_big(head + at, tag, 4);
        put_big(head + at + 8, count, 4);
        at += LAYOUT;
        for (uint32_t i = 0; i < count; i++) {
            put_big(head + at, file->layout.labels[i], 4);
            at += CHANNEL;
        }
    }

    at += chunk_head(file, ID_DATA, UINT64_MAX, head + at);
    file->holder = (struct audio_chunk){ID_DATA, at, EDITS};
    at += EDITS;
    if (!audio_put(file, 0, head, at)) {
        return AUDIO_FILE_WRITE_FAILED;
    }
    file->first_chunk = HEAD;
    file->data = (struct audio_chunk){ID_DATA, at, 0};
    file->end = file->size = at;
    file->changed = true;
    return AUDIO_FILE_OK;
}

static enum audio_file_error finish(struct audio_file *file)
{
    uint8_t size[8];
    put_big(size, file->holder.bytes, sizeof size);
    return audio_put(file, file->holder.place - sizeof size, size, sizeof size)
               ? AUDIO_FILE_OK
               : AUDIO_FILE_WRITE_FAILED;
}

static enum audio_file_error touch(struct audio_file *file)
{
    uint8_t edits[EDITS];
    if (!audio_get(file, file->holder.place, edits, sizeof edits)) {
        return AUDIO_FILE_READ_FAILED;
    }
    put_big(edits, big32(edits) + 1, sizeof edits);
    return audio_put(file, file->holder.place, edits, sizeof edits) ? AUDIO_FILE_OK
                                                                    : AUDIO_FILE_WRITE_FAILED;
}

const struct audio_kind audio_kind_caf = {
    .recognise = recognise,
    .open = open,
    .create = create,
    .finish = finish,
    .touch = touch,
    .chunk_at = chunk_at,
    .chunk_head = chunk_head,
    .align = 1,
    .most = INT64_MAX,
};
