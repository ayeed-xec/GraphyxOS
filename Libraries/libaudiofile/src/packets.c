// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

#include "audio_packets.h"

#include <string.h>

#include "parts.h"
#include "stream.h"

// `count` bytes of a table, which are then in `ahead`, or NULL at its end.
static const uint8_t *look(const struct audio_file *file, const struct audio_chunk *table,
                           struct audio_ahead *ahead, uint64_t at, uint32_t count)
{
    if (at > table->bytes || count > table->bytes - at) {
        return NULL;
    }
    const uint64_t place = table->place + at;
    if (place < ahead->place || place + count > ahead->place + ahead->filled) {
        const uint64_t left = table->bytes - at;
        ahead->place = place;
        ahead->filled = left < sizeof ahead->bytes ? (uint32_t)left : (uint32_t)sizeof ahead->bytes;
        if (!audio_get(file, place, ahead->bytes, ahead->filled)) {
            ahead->filled = 0;
            return NULL;
        }
    }
    return ahead->bytes + (place - ahead->place);
}

// A number in the table of a CAF file: seven bits in each byte, the highest first.
static bool take_number(const struct audio_file *file, struct audio_packet *p, uint32_t *number)
{
    uint64_t value = 0;
    const uint8_t *byte;
    do {
        byte = look(file, &file->packets.sizes, &p->sizes, p->at, 1);
        if (byte == NULL || value > UINT32_MAX >> 7) {
            return false;
        }
        p->at++;
        value = value << 7 | (*byte & 0x7f);
    } while (*byte >> 7 != 0);
    *number = (uint32_t)value;
    return true;
}

static bool next_caf(const struct audio_file *file, struct audio_packet *p)
{
    const struct audio_description *d = &file->description;
    const struct audio_chunk *data = &file->data;
    p->bytes = d->bytes_per_packet;
    p->frames = d->frames_per_packet;
    if ((p->bytes == 0 && !take_number(file, p, &p->bytes)) ||
        (p->frames == 0 && !take_number(file, p, &p->frames)) ||
        p->bytes > data->bytes - p->next_place) {
        return false;
    }
    p->place = data->place + p->next_place;
    p->next_place += p->bytes;
    return true;
}

// Apple's "QuickTime File Format", "Sample Atoms": the packets lie in chunks, whose places are in
// one table, and another says how many packets each of them has.
static bool next_mpeg4(const struct audio_file *file, struct audio_packet *p)
{
    const struct audio_packet_table *t = &file->packets;
    const uint8_t *e;
    p->bytes = t->size;
    if (p->bytes == 0) {
        const uint64_t bit = p->index * t->size_bits;
        e = look(file, &t->sizes, &p->sizes, bit / 8, t->size_bits < 8 ? 1 : t->size_bits / 8);
        if (e == NULL) {
            return false;
        }
        p->bytes = t->size_bits == 32   ? big32(e)
                   : t->size_bits == 16 ? big16(e)
                   : t->size_bits == 8  ? *e
                                        : (uint32_t)(*e >> (bit % 8 == 0 ? 4 : 0)) & 15;
    }

    while (p->chunk_left == 0) {
        const uint32_t width = t->wide_chunks ? 8 : 4;
        const uint8_t *place =
            look(file, &t->chunks, &p->chunks, (uint64_t)p->chunk * width, width);
        if (place == NULL) {
            return false;
        }
        p->next_place = width == 8 ? big64(place) : big32(place);
        p->chunk++; // they are counted from 1 in the other table
        while ((e = look(file, &t->runs, &p->runs, (uint64_t)p->run * 12, 12)) != NULL &&
               big32(e) <= p->chunk) {
            p->per_chunk = big32(e + 4);
            p->run++;
        }
        p->chunk_left = p->per_chunk;
    }
    p->chunk_left--;

    while (p->time_left == 0 &&
           (e = look(file, &t->times, &p->times, (uint64_t)p->time * 8, 8)) != NULL) {
        p->time_left = big32(e);
        p->delta = big32(e + 4);
        p->time++;
    }
    p->frames = 0;
    if (p->time_left > 0) {
        p->time_left--;
        p->frames = p->delta;
    }
    if (p->next_place > file->size || p->bytes > file->size - p->next_place) {
        return false;
    }
    p->place = p->next_place;
    p->next_place += p->bytes;
    return true;
}

bool audio_file_next_packet(const struct audio_file *file, struct audio_packet *packet)
{
    if (packet->begun) {
        packet->index++;
        packet->first_frame += packet->frames;
    }
    packet->begun = true;
    if (!file->packets.guessed && packet->index >= file->packets.count) {
        return false;
    }
    if (!(file->type == AUDIO_FILE_CAF ? next_caf(file, packet)
          : file->packets.guessed      ? audio_stream_next(file, packet)
                                       : next_mpeg4(file, packet))) {
        return false;
    }
    packet->used += packet->bytes;
    return packet->used <= file->size;
}
