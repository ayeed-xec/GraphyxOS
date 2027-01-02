// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// MPEG-4 files, as Apple's "QuickTime File Format Specification" describes the atoms they are made
// of, and ISO/IEC 14496-1 the description of a stream (esds). Files in fragments are not read.

#include <math.h>
#include <string.h>

#include "audio_packets.h"
#include "parts.h"

enum {
    ID_TYPE = AUDIO_CODE('f', 't', 'y', 'p'),
    ID_MOVIE = AUDIO_CODE('m', 'o', 'o', 'v'),
    ID_DATA = AUDIO_CODE('m', 'd', 'a', 't'),
    ID_TRACK = AUDIO_CODE('t', 'r', 'a', 'k'),
    ID_MEDIA = AUDIO_CODE('m', 'd', 'i', 'a'),
    ID_SOUND = AUDIO_CODE('s', 'o', 'u', 'n'),
    ID_COOKIE = AUDIO_CODE('e', 's', 'd', 's'),

    ENTRY = 36,       // the description of a sound before the atoms in it
    ENTRY_1 = 16,     // more in version 1
    ENTRY_2 = 36,     // and in version 2
    LOSSLESS = 24,    // the cookie of Apple Lossless
    MOST_STREAM = 64, // bytes of a stream description that are looked at
};

bool audio_atom_at(const struct audio_file *file, uint64_t place, uint64_t end,
                   struct audio_chunk *atom)
{
    uint8_t head[16];
    if (place > end || end - place < 8 || !audio_get(file, place, head, 8)) {
        return false;
    }
    uint64_t bytes = big32(head), used = 8;
    if (bytes == 1) { // the size is behind the name
        if (end - place < 16 || !audio_get(file, place + 8, head + 8, 8)) {
            return false;
        }
        bytes = big64(head + 8);
        used = 16;
    }
    else if (bytes == 0) { // the last one
        bytes = end - place;
    }
    if (bytes < used || bytes > end - place) {
        return false;
    }
    *atom = (struct audio_chunk){big32(head + 4), place + used, bytes - used};
    return true;
}

bool audio_atom_find(const struct audio_file *file, const struct audio_chunk *parent, uint32_t skip,
                     uint32_t id, struct audio_chunk *atom)
{
    const uint64_t end = parent->place + parent->bytes;
    uint64_t place = parent->place + skip;
    for (uint32_t count = 0; count < AUDIO_FILE_CHUNKS && audio_atom_at(file, place, end, atom);
         count++) {
        if (atom->id == id) {
            return true;
        }
        place = atom->place + atom->bytes;
    }
    return false;
}

// Goes down through atoms with these names, which end with a zero.
static bool find_path(const struct audio_file *file, const struct audio_chunk *from,
                      const char *path, struct audio_chunk *atom)
{
    *atom = *from;
    for (; *path != 0; path += 4) {
        const struct audio_chunk parent = *atom;
        if (!audio_atom_find(file, &parent, 0, big32((const uint8_t *)path), atom)) {
            return false;
        }
    }
    return true;
}

static bool recognise(struct audio_file *file, const uint8_t *head, size_t count)
{
    if (count < 12 || big32(head + 4) != ID_TYPE) {
        return false;
    }
    const uint32_t brand = big32(head + 8);
    file->type = brand == AUDIO_CODE('M', '4', 'A', ' ')   ? AUDIO_FILE_M4A
                 : brand == AUDIO_CODE('M', '4', 'B', ' ') ? AUDIO_FILE_M4B
                                                           : AUDIO_FILE_MPEG4;
    return true;
}

static bool chunk_at(const struct audio_file *file, uint64_t place, struct audio_chunk *chunk)
{
    return audio_atom_at(file, place, file->size, chunk);
}

static size_t chunk_head(const struct audio_file *file, uint32_t id, uint64_t bytes, uint8_t *head)
{
    (void)file;
    put_big(head, bytes + 8, 4);
    put_big(head + 4, id, 4);
    return 8;
}

// The units in a second, of a movie or of a track: after the times of making and of changing it.
static uint32_t read_rate(const struct audio_file *file, const struct audio_chunk *atom)
{
    uint8_t h[24];
    if (atom->bytes < sizeof h || !audio_get(file, atom->place, h, sizeof h)) {
        return 0;
    }
    return big32(h + (h[0] == 1 ? 20 : 12));
}

// What kind of sound a stream description names: ISO/IEC 14496-1, 7.2.6. Every descriptor is a
// number, a size of up to four bytes with seven bits in each, and what it has.
static uint32_t read_stream(const struct audio_file *file, const struct audio_chunk *cookie)
{
    uint8_t d[MOST_STREAM] = {0};
    const size_t count = cookie->bytes < sizeof d ? (size_t)cookie->bytes : sizeof d;
    if (!audio_get(file, cookie->place, d, count)) {
        return 0;
    }
    size_t at = 0;
    for (uint32_t tag = 3; tag <= 4; tag++) {
        if (at + 8 > count || d[at++] != tag) {
            return 0;
        }
        for (int i = 0; i < 3 && d[at] >> 7 != 0; i++) {
            at++;
        }
        at++;
        if (tag == 3) { // the number of the stream, and what else there is
            const uint8_t flags = d[at + 2];
            at += 3 + (flags >> 7) * 2u;
            if ((flags & 0x40) != 0) {
                at += at < count ? 1u + d[at] : 1u;
            }
            at += (flags >> 5 & 1) * 2u;
        }
    }
    switch (at < count ? d[at] : 0) {
    case 0x40:
    case 0x66:
    case 0x67:
    case 0x68:
        return AUDIO_ID_AAC;
    case 0x69:
    case 0x6b:
        return AUDIO_ID_MP3;
    default:
        return 0;
    }
}

// The first description of a track. Its cookie is what follows the version in its atom.
static bool read_description(struct audio_file *file, const struct audio_chunk *atom)
{
    uint8_t e[ENTRY + ENTRY_2] = {0};
    struct audio_chunk entry, inside, cookie;
    if (atom->bytes < 8 ||
        !audio_atom_at(file, atom->place + 8, atom->place + atom->bytes, &entry)) {
        return false;
    }
    const size_t count = entry.bytes < sizeof e - 8 ? (size_t)entry.bytes : sizeof e - 8;
    if (count < ENTRY - 8 || !audio_get(file, entry.place, e + 8, count)) {
        return false;
    }
    const uint32_t version = big16(e + 16);
    struct audio_description d = {
        .sample_rate = big32(e + 32) / 65536.0,
        .format_id = entry.id,
        .channels_per_frame = big16(e + 24),
    };
    uint32_t skip = ENTRY - 8;
    if (version == 1) {
        skip += ENTRY_1;
    }
    else if (version == 2) {
        const uint64_t rate = big64(e + 40);
        skip += ENTRY_2;
        memcpy(&d.sample_rate, &rate, sizeof rate);
        d.channels_per_frame = big32(e + 48);
    }
    if (skip > entry.bytes) {
        return false;
    }

    const uint32_t name = entry.id == AUDIO_ID_ALAC ? AUDIO_ID_ALAC : ID_COOKIE;
    bool has = audio_atom_find(file, &entry, skip, name, &cookie);
    if (!has && audio_atom_find(file, &entry, skip, AUDIO_CODE('w', 'a', 'v', 'e'), &inside)) {
        has = audio_atom_find(file, &inside, 0, name, &cookie);
    }
    if (has && cookie.bytes >= 4) {
        cookie.place += 4;
        cookie.bytes -= 4;
        file->packets.cookie = cookie;
    }

    if (entry.id == AUDIO_ID_ALAC) {
        uint8_t c[LOSSLESS];
        if (!has || cookie.bytes < sizeof c || !audio_get(file, cookie.place, c, sizeof c)) {
            return false;
        }
        d.sample_rate = big32(c + 20);
        d.frames_per_packet = big32(c);
        d.channels_per_frame = c[9];
        d.format_flags = c[5] == 16 ? 1 : c[5] == 20 ? 2 : c[5] == 24 ? 3 : c[5] == 32 ? 4 : 0;
    }
    else if (entry.id == AUDIO_CODE('m', 'p', '4', 'a')) {
        d.format_id = has ? read_stream(file, &cookie) : 0;
        d.frames_per_packet = d.format_id == AUDIO_ID_AAC ? 1024 : 0;
    }
    if (d.format_id == 0 || !(d.sample_rate > 0) || !isfinite(d.sample_rate) ||
        d.channels_per_frame == 0) {
        return false;
    }
    file->description = d;
    return true;
}

// A table whose count is behind `head` bytes, and its entries behind that.
static bool read_table(const struct audio_file *file, const struct audio_chunk *parent, uint32_t id,
                       uint32_t head, struct audio_chunk *table, uint32_t *count)
{
    uint8_t n[4];
    if (!audio_atom_find(file, parent, 0, id, table) || table->bytes < head + 4 ||
        !audio_get(file, table->place + head, n, sizeof n)) {
        return false;
    }
    *count = big32(n);
    table->place += head + 4;
    table->bytes -= head + 4;
    return true;
}

static void shorten(struct audio_chunk *table, uint64_t bytes)
{
    table->bytes = bytes < table->bytes ? bytes : table->bytes;
}

static bool read_tables(struct audio_file *file, const struct audio_chunk *samples)
{
    struct audio_packet_table *p = &file->packets;
    uint32_t count, chunks, runs, times;
    uint8_t size[4];
    if (read_table(file, samples, AUDIO_CODE('s', 't', 's', 'z'), 8, &p->sizes, &count) &&
        audio_get(file, p->sizes.place - 8, size, sizeof size)) {
        p->size = big32(size);
        p->size_bits = 32;
    }
    else if (read_table(file, samples, AUDIO_CODE('s', 't', 'z', '2'), 8, &p->sizes, &count) &&
             audio_get(file, p->sizes.place - 8, size, sizeof size)) {
        p->size_bits = size[3];
        if (p->size_bits != 4 && p->size_bits != 8 && p->size_bits != 16) {
            return false;
        }
    }
    else {
        return false;
    }
    p->count = count;
    if (!read_table(file, samples, AUDIO_CODE('s', 't', 'c', 'o'), 4, &p->chunks, &chunks)) {
        p->wide_chunks = true;
        if (!read_table(file, samples, AUDIO_CODE('c', 'o', '6', '4'), 4, &p->chunks, &chunks)) {
            return false;
        }
    }
    if (!read_table(file, samples, AUDIO_CODE('s', 't', 's', 'c'), 4, &p->runs, &runs) ||
        !read_table(file, samples, AUDIO_CODE('s', 't', 't', 's'), 4, &p->times, &times)) {
        return false;
    }
    shorten(&p->chunks, (uint64_t)chunks * (p->wide_chunks ? 8 : 4));
    shorten(&p->runs, (uint64_t)runs * 12);
    shorten(&p->times, (uint64_t)times * 8);
    return true;
}

// All frames of the packets.
static uint64_t count_frames(const struct audio_file *file)
{
    const struct audio_chunk *times = &file->packets.times;
    uint8_t piece[256];
    uint64_t sum = 0;
    for (uint64_t at = 0; times->bytes - at >= 8;) {
        const uint64_t left = (times->bytes - at) / 8 * 8;
        const size_t some = left < sizeof piece ? (size_t)left : sizeof piece;
        if (!audio_get(file, times->place + at, piece, some)) {
            return 0;
        }
        for (size_t i = 0; i < some; i += 8) {
            const uint64_t frames = (uint64_t)big32(piece + i) * big32(piece + i + 4);
            if (frames > INT64_MAX - sum) {
                return 0;
            }
            sum += frames;
        }
        at += some;
    }
    return sum;
}

// The sound begins and ends where the first edit of the track says.
static void read_edit(struct audio_file *file, const struct audio_chunk *track, uint32_t movie_rate,
                      uint64_t frames)
{
    struct audio_packet_table *p = &file->packets;
    struct audio_chunk edit;
    uint8_t e[28] = {0};
    if (!find_path(file, track, "edtselst", &edit)) {
        return;
    }
    const size_t count = edit.bytes < sizeof e ? (size_t)edit.bytes : sizeof e;
    if (!audio_get(file, edit.place, e, count) || big32(e + 4) != 1) {
        return;
    }
    const bool wide = e[0] == 1;
    if (count < (wide ? 28u : 20u)) {
        return;
    }
    const uint64_t length = wide ? big64(e + 8) : big32(e + 8);
    const uint64_t begin = wide ? big64(e + 16) : big32(e + 12);
    if (begin > frames) { // also when nothing is played, which is written as -1
        return;
    }
    p->priming = begin;
    // Another unit than that of the track is too coarse for an end.
    p->valid = frames - begin;
    if (movie_rate == p->time_rate && length > 0 && length < p->valid) {
        p->valid = length;
    }
    p->remainder = frames - begin - p->valid;
}

// The same in a text that Apple's encoders add: numbers in hexadecimal, of which the second to the
// fourth are the frames before, those behind, and the sound.
static void read_gapless(struct audio_file *file, uint64_t frames)
{
    static const char name[8] = {'i', 'T', 'u', 'n', 'S', 'M', 'P', 'B'};
    struct audio_chunk atom, part;
    const uint64_t end = file->tags.place + file->tags.bytes;
    uint64_t place = file->tags.place;
    for (uint32_t n = 0; n < AUDIO_FILE_CHUNKS && audio_atom_at(file, place, end, &atom); n++) {
        uint8_t text[8 + 1 + 9 + 9 + 9 + 16];
        place = atom.place + atom.bytes;
        if (atom.id != AUDIO_CODE('-', '-', '-', '-') ||
            !audio_atom_find(file, &atom, 0, AUDIO_CODE('n', 'a', 'm', 'e'), &part) ||
            part.bytes != 4 + sizeof name || !audio_get(file, part.place + 4, text, sizeof name) ||
            memcmp(text, name, sizeof name) != 0 ||
            !audio_atom_find(file, &atom, 0, AUDIO_CODE('d', 'a', 't', 'a'), &part) ||
            part.bytes < sizeof text || !audio_get(file, part.place, text, sizeof text)) {
            continue;
        }
        uint64_t numbers[4] = {0};
        const uint8_t *c = text + 8;
        for (int i = 0; i < 4; i++) {
            if (*c++ != ' ') {
                return;
            }
            for (int digit = 0; digit < (i < 3 ? 8 : 16); digit++, c++) {
                const uint8_t low = *c | 32;
                if (!(*c >= '0' && *c <= '9') && !(low >= 'a' && low <= 'f')) {
                    return;
                }
                numbers[i] = numbers[i] << 4 | (uint32_t)(*c <= '9' ? *c - '0' : low - 'a' + 10);
            }
        }
        if (numbers[1] <= frames && numbers[3] <= frames - numbers[1]) {
            file->packets.priming = numbers[1];
            file->packets.valid = numbers[3];
            file->packets.remainder = frames - numbers[1] - numbers[3];
        }
        return;
    }
}

static bool read_track(struct audio_file *file, const struct audio_chunk *track,
                       uint32_t movie_rate)
{
    struct audio_chunk media, atom, samples;
    uint8_t kind[12];
    file->packets = (struct audio_packet_table){0};
    if (!audio_atom_find(file, track, 0, ID_MEDIA, &media) ||
        !find_path(file, &media, "hdlr", &atom) || atom.bytes < sizeof kind ||
        !audio_get(file, atom.place, kind, sizeof kind) || big32(kind + 8) != ID_SOUND ||
        !find_path(file, &media, "minfstbl", &samples) ||
        !find_path(file, &samples, "stsd", &atom) || !read_description(file, &atom) ||
        !find_path(file, &media, "mdhd", &atom)) {
        return false;
    }
    file->packets.time_rate = read_rate(file, &atom);
    if (file->packets.time_rate == 0 || !read_tables(file, &samples)) {
        return false;
    }
    const uint64_t frames = count_frames(file);
    file->packets.has_valid = frames > 0;
    file->packets.valid = frames;
    read_edit(file, track, movie_rate, frames);
    read_gapless(file, frames);
    return true;
}

static enum audio_file_error open(struct audio_file *file)
{
    struct audio_chunk chunk = {0}, movie = {0}, atom;
    uint32_t count = 0;
    while (audio_chunk_next(file, file->size, &chunk)) {
        if (++count > AUDIO_FILE_CHUNKS) {
            return AUDIO_FILE_INVALID;
        }
        if (chunk.id == ID_MOVIE && movie.place == 0) {
            movie = chunk;
        }
        else if (chunk.id == ID_DATA && file->data.place == 0) {
            file->data = chunk;
        }
        file->end = chunk.place + chunk.bytes;
    }
    if (movie.place == 0 || file->data.place == 0) {
        return AUDIO_FILE_INVALID;
    }
    uint32_t movie_rate = 0;
    if (find_path(file, &movie, "mvhd", &atom)) {
        movie_rate = read_rate(file, &atom);
    }
    // The texts are in an atom that began with a version in the files of MPEG, and without one in
    // those of QuickTime.
    if (find_path(file, &movie, "udtameta", &atom) &&
        (audio_atom_find(file, &atom, 4, AUDIO_CODE('i', 'l', 's', 't'), &file->tags) ||
         audio_atom_find(file, &atom, 0, AUDIO_CODE('i', 'l', 's', 't'), &file->tags))) {
        file->tags.id = AUDIO_CODE('i', 'l', 's', 't');
    }
    else {
        file->tags = (struct audio_chunk){0};
    }

    uint64_t place = movie.place;
    for (count = 0;
         count < AUDIO_FILE_CHUNKS && audio_atom_at(file, place, movie.place + movie.bytes, &atom);
         count++) {
        if (atom.id == ID_TRACK && read_track(file, &atom, movie_rate)) {
            return AUDIO_FILE_OK;
        }
        place = atom.place + atom.bytes;
    }
    return AUDIO_FILE_BAD_FORMAT;
}

static enum audio_file_error refuse(struct audio_file *file)
{
    (void)file;
    return AUDIO_FILE_BAD_FORMAT;
}

static enum audio_file_error finish(struct audio_file *file)
{
    (void)file;
    return AUDIO_FILE_OK;
}

const struct audio_kind audio_kind_mpeg4 = {
    .recognise = recognise,
    .open = open,
    .create = refuse,
    .finish = finish,
    .chunk_at = chunk_at,
    .chunk_head = chunk_head,
    .align = 1,
    .most = 0,
};
