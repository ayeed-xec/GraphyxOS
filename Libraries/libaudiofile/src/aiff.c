// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// Apple's "Audio Interchange File Format 1.3" and AIFF-C, which gives the samples a type.

#include <math.h>
#include <string.h>

#include "parts.h"

enum {
    ID_FORM = AUDIO_CODE('F', 'O', 'R', 'M'),
    ID_VERSION = AUDIO_CODE('F', 'V', 'E', 'R'),
    ID_COMMON = AUDIO_CODE('C', 'O', 'M', 'M'),
    ID_SOUND = AUDIO_CODE('S', 'S', 'N', 'D'),

    HEAD = 12,        // "FORM", a size, the type
    COMMON = 18,      // the contents of that chunk in AIFF
    SOUND = 8,        // an offset and the size of blocks, before the samples
    MOST_COMMON = 48, // with a type and the longest name that we write
};
#define VERSION 0xa2805140u    // the only one of AIFF-C
#define UNFINISHED 0xffffffffu // a size that nobody came back to write

// The types of samples. Those that are not written here are another name for one that is.
static const struct compression {
    uint32_t id;
    enum audio_encoding encoding;
    uint8_t bits; // 0: as the common chunk says
    bool little_endian;
    bool write;
    const char *name;
} compressions[] = {
    {AUDIO_CODE('N', 'O', 'N', 'E'), AUDIO_SIGNED, 0, false, true, "not compressed"},
    {AUDIO_CODE('s', 'o', 'w', 't'), AUDIO_SIGNED, 0, true, true, ""},
    {AUDIO_CODE('r', 'a', 'w', ' '), AUDIO_UNSIGNED, 8, false, true, ""},
    {AUDIO_CODE('f', 'l', '3', '2'), AUDIO_FLOAT, 32, false, true, "32-bit floating point"},
    {AUDIO_CODE('f', 'l', '6', '4'), AUDIO_FLOAT, 64, false, true, "64-bit floating point"},
    {AUDIO_CODE('u', 'l', 'a', 'w'), AUDIO_ULAW, 8, false, true, "\xb5Law 2:1"},
    {AUDIO_CODE('a', 'l', 'a', 'w'), AUDIO_ALAW, 8, false, true, "ALaw 2:1"},
    {AUDIO_CODE('t', 'w', 'o', 's'), AUDIO_SIGNED, 0, false, false, ""},
    {AUDIO_CODE('i', 'n', '2', '4'), AUDIO_SIGNED, 24, false, false, ""},
    {AUDIO_CODE('i', 'n', '3', '2'), AUDIO_SIGNED, 32, false, false, ""},
    {AUDIO_CODE('F', 'L', '3', '2'), AUDIO_FLOAT, 32, false, false, ""},
    {AUDIO_CODE('F', 'L', '6', '4'), AUDIO_FLOAT, 64, false, false, ""},
    {AUDIO_CODE('U', 'L', 'A', 'W'), AUDIO_ULAW, 8, false, false, ""},
    {AUDIO_CODE('A', 'L', 'A', 'W'), AUDIO_ALAW, 8, false, false, ""},
};
#define COMPRESSIONS (sizeof compressions / sizeof *compressions)

static uint32_t big16(const uint8_t *p)
{
    return (uint32_t)p[0] << 8 | p[1];
}

// A number of 80 bits: a sign, 15 bits of exponent, and 64 of which the first is before the point.
// What no rate can be becomes 0.
static double read_extended(const uint8_t *p)
{
    const uint64_t digits = (uint64_t)big32(p + 2) << 32 | big32(p + 6);
    const double value = ldexp((double)digits, (int)big16(p) - 16383 - 63);
    return big16(p) < 0x7fff && value <= AUDIO_MAX_RATE ? value : 0;
}

static void write_extended(uint8_t *p, double value)
{
    int exponent;
    const double part = frexp(value, &exponent); // from a half to one
    put_big(p, (uint32_t)(exponent - 1 + 16383), 2);
    put_big(p + 2, (uint64_t)ldexp(part, 64), 8);
}

static bool recognise(struct audio_file *file, const uint8_t *head, size_t count)
{
    if (count < HEAD || big32(head) != ID_FORM) {
        return false;
    }
    file->type = big32(head + 8);
    return file->type == AUDIO_FILE_AIFF || file->type == AUDIO_FILE_AIFC;
}

static bool chunk_at(const struct audio_file *file, uint64_t place, struct audio_chunk *chunk)
{
    uint8_t head[8];
    if (!audio_get(file, place, head, sizeof head)) {
        return false;
    }
    *chunk = (struct audio_chunk){big32(head), place + sizeof head, big32(head + 4)};
    const uint64_t left = file->size - chunk->place;
    if (chunk->id == ID_SOUND && chunk->bytes > left && is_holder(file, chunk)) {
        chunk->bytes = left;
    }
    return true;
}

static size_t chunk_head(const struct audio_file *file, uint32_t id, uint64_t bytes, uint8_t *head)
{
    (void)file;
    put_big(head, id, 4);
    put_big(head + 4, bytes, 4);
    return 8;
}

static enum audio_file_error read_common(struct audio_file *file, const struct audio_chunk *chunk,
                                         uint32_t *frames)
{
    uint8_t c[COMMON + 4];
    const size_t size = file->type == AUDIO_FILE_AIFC ? sizeof c : COMMON;
    if (chunk->bytes < size) {
        return AUDIO_FILE_INVALID;
    }
    if (!audio_get(file, chunk->place, c, size)) {
        return AUDIO_FILE_READ_FAILED;
    }
    size_t which = 0;
    if (file->type == AUDIO_FILE_AIFC) {
        while (which < COMPRESSIONS && compressions[which].id != big32(c + COMMON)) {
            which++;
        }
        if (which == COMPRESSIONS) {
            return AUDIO_FILE_BAD_FORMAT;
        }
    }
    const struct compression *kind = &compressions[which];
    const uint32_t channels = big16(c);
    const uint32_t bits = kind->bits != 0 ? kind->bits : big16(c + 6);
    const double rate = read_extended(c + 8);
    if (channels == 0 || !(rate > 0)) {
        return AUDIO_FILE_INVALID;
    }
    if (bits < 8 || bits > 64) {
        return AUDIO_FILE_BAD_FORMAT;
    }
    const uint32_t bytes = (bits + 7) / 8;
    const struct audio_format format = {
        .encoding = kind->encoding,
        .bytes = (uint8_t)bytes,
        .bits = (uint8_t)bits,
        .big_endian = bytes > 1 && !kind->little_endian,
        .aligned_high = bits < bytes * 8,
        .interleaved = true,
        .channels = channels,
        .frame_bytes = bytes * channels,
        .rate = rate,
    };
    file->description = audio_format_describe(&format);
    file->frame_count_at = chunk->place + 2;
    *frames = big32(c + 2);
    struct audio_format again;
    return audio_format_read(&file->description, &again) ? AUDIO_FILE_OK : AUDIO_FILE_BAD_FORMAT;
}

static enum audio_file_error open(struct audio_file *file)
{
    file->first_chunk = HEAD;
    struct audio_chunk chunk = {0};
    uint32_t frames = 0;
    uint32_t count = 0;
    while (audio_chunk_next(file, file->size, &chunk)) {
        if (++count > AUDIO_FILE_CHUNKS) {
            return AUDIO_FILE_INVALID;
        }
        if (chunk.id == ID_COMMON && file->frame_count_at == 0) {
            const enum audio_file_error error = read_common(file, &chunk, &frames);
            if (error != AUDIO_FILE_OK) {
                return error;
            }
        }
        else if (chunk.id == ID_SOUND && file->holder.place == 0) {
            file->holder = chunk;
        }
        file->end = chunk.place + chunk.bytes;
    }
    if (file->frame_count_at == 0) {
        return AUDIO_FILE_INVALID;
    }
    if (file->holder.place == 0) { // which a file without samples may leave out
        return frames == 0 ? AUDIO_FILE_OK : AUDIO_FILE_INVALID;
    }
    uint8_t sound[SOUND];
    if (file->holder.bytes < SOUND) {
        return AUDIO_FILE_INVALID;
    }
    if (!audio_get(file, file->holder.place, sound, sizeof sound)) {
        return AUDIO_FILE_READ_FAILED;
    }
    const uint32_t offset = big32(sound);
    if (offset > file->holder.bytes - SOUND) {
        return AUDIO_FILE_INVALID;
    }
    const uint32_t frame = file->description.bytes_per_frame;
    const uint64_t there = (file->holder.bytes - SOUND - offset) / frame * frame;
    const uint64_t said = (uint64_t)frames * frame;
    file->data = (struct audio_chunk){ID_SOUND, file->holder.place + SOUND + offset,
                                      there < said ? there : said};
    return AUDIO_FILE_OK;
}

// The contents of the common chunk for the description, or 0 when the type cannot hold it.
static size_t make_common(const struct audio_file *file, uint8_t c[MOST_COMMON])
{
    struct audio_format format;
    if (!audio_format_read(&file->description, &format) || !format.interleaved ||
        format.fraction != 0 || format.channels > INT16_MAX || !(format.rate > 0) ||
        format.bytes != (format.bits + 7) / 8 ||
        (format.bits < format.bytes * 8 && !format.aligned_high)) {
        return 0;
    }
    // The order of more than two channels is not written down, so a layout would be lost.
    if (file->has_layout && !file->layout.discrete) {
        const uint32_t tag = audio_layout_tag(&file->layout);
        if (tag != AUDIO_TAG_MONO && tag != AUDIO_TAG_STEREO) {
            return 0;
        }
    }
    size_t which = 0;
    while (which < COMPRESSIONS &&
           (!compressions[which].write || compressions[which].encoding != format.encoding ||
            (compressions[which].bits != 0 && compressions[which].bits != format.bits) ||
            (format.bytes > 1 && compressions[which].little_endian == format.big_endian))) {
        which++;
    }
    if (which == COMPRESSIONS || (file->type == AUDIO_FILE_AIFF && which != 0)) {
        return 0;
    }
    memset(c, 0, MOST_COMMON);
    put_big(c, format.channels, 2);
    put_big(c + 2, UNFINISHED, 4);
    put_big(c + 6, format.bits, 2);
    write_extended(c + 8, format.rate);
    if (file->type == AUDIO_FILE_AIFF) {
        return COMMON;
    }
    const size_t name = strlen(compressions[which].name);
    put_big(c + COMMON, compressions[which].id, 4);
    c[COMMON + 4] = (uint8_t)name;
    memcpy(c + COMMON + 5, compressions[which].name, name);
    return (COMMON + 5 + name + 1) / 2 * 2;
}

static enum audio_file_error create(struct audio_file *file)
{
    uint8_t common[MOST_COMMON];
    const size_t bytes = make_common(file, common);
    if (bytes == 0) {
        return AUDIO_FILE_BAD_FORMAT;
    }
    uint8_t head[HEAD + 8 + 4 + 8 + MOST_COMMON + 8 + SOUND] = {0};
    put_big(head, ID_FORM, 4);
    put_big(head + 4, UNFINISHED, 4);
    put_big(head + 8, file->type, 4);
    size_t at = HEAD;
    if (file->type == AUDIO_FILE_AIFC) {
        at += chunk_head(file, ID_VERSION, 4, head + at);
        put_big(head + at, VERSION, 4);
        at += 4;
    }
    at += chunk_head(file, ID_COMMON, bytes, head + at);
    file->frame_count_at = at + 2;
    memcpy(head + at, common, bytes);
    at += bytes;
    at += chunk_head(file, ID_SOUND, UNFINISHED, head + at);
    file->holder = (struct audio_chunk){ID_SOUND, at, SOUND};
    at += SOUND;
    if (!audio_put(file, 0, head, at)) {
        return AUDIO_FILE_WRITE_FAILED;
    }
    file->first_chunk = HEAD;
    file->data = (struct audio_chunk){ID_SOUND, at, 0};
    file->end = file->size = at;
    file->changed = true;
    return AUDIO_FILE_OK;
}

static enum audio_file_error finish(struct audio_file *file)
{
    uint8_t form[4], sound[4], frames[4];
    put_big(form, file->end + file->end % 2 - 8, 4);
    put_big(sound, file->holder.bytes, 4);
    put_big(frames, file->data.bytes / file->description.bytes_per_frame, 4);
    return audio_put(file, 4, form, 4) &&
                   (file->holder.place == 0 || (audio_put(file, file->holder.place - 4, sound, 4) &&
                                                audio_put(file, file->frame_count_at, frames, 4)))
               ? AUDIO_FILE_OK
               : AUDIO_FILE_WRITE_FAILED;
}

const struct audio_kind audio_kind_aiff = {
    .recognise = recognise,
    .open = open,
    .create = create,
    .finish = finish,
    .chunk_at = chunk_at,
    .chunk_head = chunk_head,
    .align = 2,
    .most = UNFINISHED - 1,
};
