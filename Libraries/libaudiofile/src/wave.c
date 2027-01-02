// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// WAV as Microsoft's "Multimedia Programming Interface and Data Specifications 1.0" and its
// WAVEFORMATEXTENSIBLE describe it, and the forms with 64-bit sizes: RF64 of EBU Tech 3306 and BW64
// of ITU-R BS.2088.

#include <string.h>

#include "parts.h"

enum {
    ID_RIFF = AUDIO_CODE('R', 'I', 'F', 'F'),
    ID_DS64 = AUDIO_CODE('d', 's', '6', '4'),
    ID_FORMAT = AUDIO_CODE('f', 'm', 't', ' '),
    ID_FACT = AUDIO_CODE('f', 'a', 'c', 't'),
    ID_DATA = AUDIO_CODE('d', 'a', 't', 'a'),

    TAG_PCM = 1,
    TAG_FLOAT = 3,
    TAG_ALAW = 6,
    TAG_ULAW = 7,
    TAG_EXTENSIBLE = 0xfffe,

    HEAD = 12, // "RIFF", a size, "WAVE"
    DS64 = 28, // the contents of that chunk, without a table
    MOST_FORMAT = 40,
    MOST_ENTRIES = 16, // of the table of a ds64 chunk that are looked at
};
#define ELSEWHERE 0xffffffffu // a size that is in the ds64 chunk, or not known yet

// The tail of every GUID that stands for a format tag.
static const uint8_t guid[14] = {0, 0, 0, 0, 0x10, 0, 0x80, 0, 0, 0xaa, 0, 0x38, 0x9b, 0x71};

static bool recognise(struct audio_file *file, const uint8_t *head, size_t count)
{
    if (count < HEAD || big32(head + 8) != AUDIO_FILE_WAVE) {
        return false;
    }
    const uint32_t id = big32(head);
    file->type = id == ID_RIFF ? AUDIO_FILE_WAVE : id;
    return id == ID_RIFF || id == AUDIO_FILE_RF64 || id == AUDIO_FILE_BW64;
}

// The chunk with the 64-bit sizes, which is the first one.
static bool read_ds64(const struct audio_file *file, uint8_t ds64[8 + DS64])
{
    return file->type != AUDIO_FILE_WAVE && audio_get(file, HEAD, ds64, 8 + DS64) &&
           big32(ds64) == ID_DS64 && little32(ds64 + 4) >= DS64 && little32(ds64 + 4) != ELSEWHERE;
}

// The size of the samples, or of another chunk, that did not fit into its header.
static bool size_elsewhere(const struct audio_file *file, uint32_t id, uint64_t *bytes)
{
    uint8_t ds64[8 + DS64];
    if (!read_ds64(file, ds64)) {
        return false;
    }
    if (id == ID_DATA) {
        *bytes = little64(ds64 + 8 + 8);
        return true;
    }
    const uint32_t size = little32(ds64 + 4);
    const uint32_t entries = little32(ds64 + 8 + 24);
    for (uint32_t i = 0; i < entries && i < MOST_ENTRIES; i++) {
        uint8_t entry[12];
        if (size < DS64 + (i + 1) * sizeof entry ||
            !audio_get(file, HEAD + sizeof ds64 + i * sizeof entry, entry, sizeof entry)) {
            return false;
        }
        if (big32(entry) == id) {
            *bytes = little64(entry + 4);
            return true;
        }
    }
    return false;
}

static bool chunk_at(const struct audio_file *file, uint64_t place, struct audio_chunk *chunk)
{
    uint8_t head[8];
    if (!audio_get(file, place, head, sizeof head)) {
        return false;
    }
    *chunk = (struct audio_chunk){big32(head), place + sizeof head, little32(head + 4)};
    const uint64_t left = file->size - chunk->place;
    // There is one size for the samples, so another chunk of that name has none: it would change
    // with every write of ours.
    if (chunk->bytes == ELSEWHERE && chunk->id == ID_DATA && !is_holder(file, chunk)) {
        return false;
    }
    if (chunk->bytes == ELSEWHERE && !size_elsewhere(file, chunk->id, &chunk->bytes) &&
        chunk->id != ID_DATA) {
        return false;
    }
    if (chunk->id == ID_DATA && chunk->bytes > left && is_holder(file, chunk)) {
        chunk->bytes = left;
    }
    return true;
}

static size_t chunk_head(const struct audio_file *file, uint32_t id, uint64_t bytes, uint8_t *head)
{
    (void)file;
    put_big(head, id, 4);
    put_little(head + 4, bytes, 4);
    return 8;
}

void audio_read_mask(struct audio_file *file, uint32_t mask)
{
    uint32_t labels[AUDIO_LAYOUT_CHANNELS];
    const uint32_t channels = file->description.channels_per_frame;
    if (mask == 0 || channels > AUDIO_LAYOUT_CHANNELS) {
        return;
    }
    for (uint32_t i = 0; i < channels; i++) {
        labels[i] = mask != 0 ? (uint32_t)__builtin_ctz(mask) + 1 : AUDIO_LABEL_UNKNOWN;
        if (labels[i] > AUDIO_LABEL_TOP_BACK_RIGHT) {
            labels[i] = AUDIO_LABEL_UNKNOWN;
        }
        mask &= mask - 1;
    }
    file->has_layout = audio_layout_from_labels(&file->layout, labels, channels);
}

static enum audio_file_error read_format(struct audio_file *file, const struct audio_chunk *chunk)
{
    uint8_t f[MOST_FORMAT] = {0};
    if (chunk->bytes < 16) {
        return AUDIO_FILE_INVALID;
    }
    const size_t size = chunk->bytes < sizeof f ? (size_t)chunk->bytes : sizeof f;
    if (!audio_get(file, chunk->place, f, size)) {
        return AUDIO_FILE_READ_FAILED;
    }
    uint32_t tag = little16(f);
    const uint32_t channels = little16(f + 2);
    const uint32_t frame = little16(f + 12);
    uint32_t bits = little16(f + 14);
    uint32_t mask = 0;
    if (tag == TAG_EXTENSIBLE) {
        if (size < MOST_FORMAT) {
            return AUDIO_FILE_INVALID;
        }
        if (memcmp(f + 26, guid, sizeof guid) != 0) {
            return AUDIO_FILE_BAD_FORMAT;
        }
        tag = little16(f + 24);
        const uint32_t valid = little16(f + 18);
        if (tag == TAG_PCM && valid != 0) {
            if (valid > bits) {
                return AUDIO_FILE_INVALID;
            }
            bits = valid;
        }
        mask = little32(f + 20);
    }
    if (channels == 0 || frame == 0 || frame % channels != 0 || little32(f + 4) == 0) {
        return AUDIO_FILE_INVALID;
    }

    struct audio_description *d = &file->description;
    *d = (struct audio_description){
        .sample_rate = little32(f + 4),
        .format_id = AUDIO_ID_LINEAR_PCM,
        .bytes_per_packet = frame,
        .frames_per_packet = 1,
        .bytes_per_frame = frame,
        .channels_per_frame = channels,
        .bits_per_channel = bits,
    };
    const uint32_t whole = frame / channels * 8;
    switch (tag) {
    case TAG_PCM:
        // Samples of one byte are unsigned, and the bits that count are the high ones.
        d->format_flags = (whole > 8 ? AUDIO_FLAG_SIGNED_INTEGER : 0) |
                          (bits == whole ? AUDIO_FLAG_PACKED : AUDIO_FLAG_ALIGNED_HIGH);
        break;
    case TAG_FLOAT:
        d->format_flags = AUDIO_FLAG_FLOAT | AUDIO_FLAG_PACKED;
        break;
    case TAG_ALAW:
        d->format_id = AUDIO_ID_ALAW;
        break;
    case TAG_ULAW:
        d->format_id = AUDIO_ID_ULAW;
        break;
    default:
        return AUDIO_FILE_BAD_FORMAT;
    }
    struct audio_format format;
    if (!audio_format_read(d, &format)) {
        return AUDIO_FILE_BAD_FORMAT;
    }
    audio_read_mask(file, mask);
    return AUDIO_FILE_OK;
}

static enum audio_file_error open(struct audio_file *file)
{
    file->first_chunk = HEAD;
    struct audio_chunk chunk = {0};
    bool format = false;
    uint32_t count = 0;
    while (audio_chunk_next(file, file->size, &chunk)) {
        if (++count > AUDIO_FILE_CHUNKS) {
            return AUDIO_FILE_INVALID;
        }
        if (chunk.id == ID_FORMAT && !format) {
            const enum audio_file_error error = read_format(file, &chunk);
            if (error != AUDIO_FILE_OK) {
                return error;
            }
            format = true;
        }
        else if (chunk.id == ID_DATA && file->data.place == 0) {
            file->holder = file->data = chunk;
        }
        else if (chunk.id == ID_FACT && chunk.bytes >= 4) {
            file->frame_count_at = chunk.place;
        }
        file->end = chunk.place + chunk.bytes;
    }
    return format && file->data.place != 0 ? AUDIO_FILE_OK : AUDIO_FILE_INVALID;
}

// The fields of a format chunk for the description, or 0 when WAV cannot hold it.
static size_t make_format(const struct audio_file *file, uint8_t f[MOST_FORMAT])
{
    const struct audio_description *d = &file->description;
    struct audio_format format;
    if (!audio_format_read(d, &format) || !format.interleaved || format.big_endian ||
        format.fraction != 0 || format.channels > UINT16_MAX || format.frame_bytes > UINT16_MAX ||
        format.rate < 1 || format.rate != (double)(uint32_t)format.rate) {
        return 0;
    }
    uint32_t tag = TAG_PCM;
    switch (format.encoding) {
    case AUDIO_SIGNED:
    case AUDIO_UNSIGNED:
        if ((format.encoding == AUDIO_SIGNED) != (format.bytes > 1) ||
            (format.bits < format.bytes * 8 && !format.aligned_high)) {
            return 0;
        }
        break;
    case AUDIO_FLOAT:
        tag = TAG_FLOAT;
        break;
    case AUDIO_ALAW:
        tag = TAG_ALAW;
        break;
    case AUDIO_ULAW:
        tag = TAG_ULAW;
        break;
    }

    // The loudspeakers have to be in the order of their bits.
    uint32_t mask = 0;
    const struct audio_layout *layout = &file->layout;
    bool usual = format.channels <= 2;
    if (file->has_layout && !layout->discrete) {
        for (uint32_t i = 0; i < layout->channels; i++) {
            uint32_t label = layout->labels[i];
            if (label == AUDIO_LABEL_MONO && layout->channels == 1) {
                label = AUDIO_LABEL_CENTER;
            }
            if (label == 0 || label > AUDIO_LABEL_TOP_BACK_RIGHT || mask >> (label - 1) != 0) {
                return 0;
            }
            mask |= 1u << (label - 1);
        }
        usual = mask == (format.channels == 1 ? 1u << (AUDIO_LABEL_CENTER - 1) : 3u);
    }

    const uint64_t second = (uint64_t)format.rate * format.frame_bytes;
    const uint32_t whole = format.bytes * 8u;
    memset(f, 0, MOST_FORMAT);
    put_little(f, tag, 2);
    put_little(f + 2, format.channels, 2);
    put_little(f + 4, (uint32_t)format.rate, 4);
    put_little(f + 8, second < UINT32_MAX ? second : UINT32_MAX, 4);
    put_little(f + 12, format.frame_bytes, 2);
    put_little(f + 14, whole, 2);
    if (usual && format.bits == whole) {
        return tag == TAG_PCM ? 16 : 18;
    }
    put_little(f, TAG_EXTENSIBLE, 2);
    put_little(f + 16, 22, 2);
    put_little(f + 18, format.bits, 2);
    put_little(f + 20, mask, 4);
    put_little(f + 24, tag, 2);
    memcpy(f + 26, guid, sizeof guid);
    return MOST_FORMAT;
}

static enum audio_file_error create(struct audio_file *file)
{
    uint8_t format[MOST_FORMAT];
    const size_t bytes = make_format(file, format);
    if (bytes == 0) {
        return AUDIO_FILE_BAD_FORMAT;
    }
    uint8_t head[HEAD + 8 + DS64 + 8 + MOST_FORMAT + 8 + 4 + 8] = {0};
    const bool wide = file->type != AUDIO_FILE_WAVE;
    put_big(head, wide ? file->type : ID_RIFF, 4);
    put_little(head + 4, ELSEWHERE, 4);
    put_big(head + 8, AUDIO_FILE_WAVE, 4);
    size_t at = HEAD;
    if (wide) {
        at += chunk_head(file, ID_DS64, DS64, head + at);
        put_little(head + at, UINT64_MAX, 8);
        put_little(head + at + 8, UINT64_MAX, 8);
        at += DS64;
    }
    at += chunk_head(file, ID_FORMAT, bytes, head + at);
    memcpy(head + at, format, bytes);
    at += bytes;
    if (little16(format) != TAG_PCM) {
        at += chunk_head(file, ID_FACT, 4, head + at);
        file->frame_count_at = at;
        at += 4;
    }
    at += chunk_head(file, ID_DATA, ELSEWHERE, head + at);
    if (!audio_put(file, 0, head, at)) {
        return AUDIO_FILE_WRITE_FAILED;
    }
    file->first_chunk = HEAD;
    file->holder = file->data = (struct audio_chunk){ID_DATA, at, 0};
    file->end = file->size = at;
    file->changed = true;
    return AUDIO_FILE_OK;
}

static enum audio_file_error finish(struct audio_file *file)
{
    const bool wide = file->type != AUDIO_FILE_WAVE;
    const uint64_t riff = file->end + file->end % 2 - 8;
    const uint64_t frames = file->data.bytes / file->description.bytes_per_frame;
    uint8_t size[24];
    if (wide) {
        uint8_t ds64[8 + DS64];
        if (!read_ds64(file, ds64)) {
            return AUDIO_FILE_INVALID;
        }
        put_little(size, riff, 8);
        put_little(size + 8, file->holder.bytes, 8);
        put_little(size + 16, frames, 8);
        if (!audio_put(file, HEAD + 8, size, sizeof size)) {
            return AUDIO_FILE_WRITE_FAILED;
        }
    }
    put_little(size, wide ? ELSEWHERE : riff, 4);
    put_little(size + 4, wide ? ELSEWHERE : file->holder.bytes, 4);
    put_little(size + 8, frames < ELSEWHERE ? frames : ELSEWHERE, 4);
    return audio_put(file, 4, size, 4) && audio_put(file, file->holder.place - 4, size + 4, 4) &&
                   (file->frame_count_at == 0 || audio_put(file, file->frame_count_at, size + 8, 4))
               ? AUDIO_FILE_OK
               : AUDIO_FILE_WRITE_FAILED;
}

const struct audio_kind audio_kind_wave = {
    .recognise = recognise,
    .open = open,
    .create = create,
    .finish = finish,
    .chunk_at = chunk_at,
    .chunk_head = chunk_head,
    .align = 2,
    .most = ELSEWHERE - 1,
};

const struct audio_kind audio_kind_wave64 = {
    .recognise = recognise,
    .open = open,
    .create = create,
    .finish = finish,
    .chunk_at = chunk_at,
    .chunk_head = chunk_head,
    .align = 2,
    .most = INT64_MAX,
};
