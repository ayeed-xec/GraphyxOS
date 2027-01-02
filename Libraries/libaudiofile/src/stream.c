// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// Files that are nothing but packets with a header each: MPEG layers 1 to 3 (ISO 11172-3 and
// 13818-3, with the low rates that Fraunhofer added), and AAC as ADTS (ISO 13818-7).

#include "stream.h"

#include <string.h>

#include "audio_packets.h"
#include "parts.h"

enum {
    HEAD = AUDIO_STREAM_HEAD,
    LOOK_FOR = 65536, // bytes in which the first packet has to begin
    FREE_LEAST = 8,   // a header of an MPEG packet, and something behind it
    FREE_MOST = 4608, // bytes of a packet whose header does not say how long it is
    DECODER = 529,    // frames by which a decoder of layer 3 is late
    OLD_TAG = 128,    // ID3v1, at the end of the file
    APE_TAG = 32,     // the head or the foot of an APE tag
    TAGS = 16,        // more of them in a row are not skipped
};

static bool is_adts(uint32_t type)
{
    return type == AUDIO_FILE_ADTS;
}

// What the header of an MPEG packet says.
static bool read_mpeg(const uint8_t *h, uint32_t free_bytes, struct stream_packet *p)
{
    static const uint8_t rates[5][14] = {
        // in units of 8 kbit/s
        {4, 8, 12, 16, 20, 24, 28, 32, 36, 40, 44, 48, 52, 56},
        {4, 6, 7, 8, 10, 12, 14, 16, 20, 24, 28, 32, 40, 48},
        {4, 5, 6, 7, 8, 10, 12, 14, 16, 20, 24, 28, 32, 40},
        {4, 6, 7, 8, 10, 12, 14, 16, 18, 20, 22, 24, 28, 32},
        {1, 2, 3, 4, 5, 6, 7, 8, 10, 12, 14, 16, 18, 20},
    };
    static const uint32_t samples[3] = {44100, 48000, 32000};
    const uint32_t version = h[1] >> 3 & 3, layer = 4 - (h[1] >> 1 & 3);
    const uint32_t rate = h[2] >> 4, sample_rate = h[2] >> 2 & 3, pad = h[2] >> 1 & 1;
    if (h[0] != 0xff || h[1] >> 5 != 7 || version == 1 || layer == 4 ||
        (version == 0 && layer != 3) || rate == 15 || sample_rate == 3) {
        return false;
    }
    const bool first = version == 3;
    p->format = layer == 1 ? AUDIO_ID_MP1 : layer == 2 ? AUDIO_ID_MP2 : AUDIO_ID_MP3;
    p->rate = samples[sample_rate] >> (first ? 0 : version == 2 ? 1 : 2);
    p->channels = h[3] >> 6 == 3 ? 1 : 2;
    p->frames = layer == 1 ? 384 : layer == 2 || first ? 1152 : 576;
    p->head = 0; // the decoder needs it
    p->free = rate == 0;
    const uint32_t padding = layer == 1 ? pad * 4 : pad;
    if (p->free) {
        p->padding = padding;
        p->bytes = free_bytes == 0 ? 0 : free_bytes + padding;
        return true;
    }
    const uint32_t row = first ? layer - 1 : layer == 1 ? 3 : 4;
    const uint32_t bits = rates[row][rate - 1] * 8000u;
    p->bytes = layer == 1 ? 12 * bits / p->rate * 4 : p->frames / 8 * bits / p->rate;
    p->bytes += padding;
    return true;
}

static bool read_adts(const uint8_t *h, struct stream_packet *p)
{
    static const uint32_t rates[13] = {96000, 88200, 64000, 48000, 44100, 32000, 24000,
                                       22050, 16000, 12000, 11025, 8000,  7350};
    const uint32_t rate = h[2] >> 2 & 15, channels = (h[2] & 1u) << 2 | h[3] >> 6;
    const uint32_t blocks = (h[6] & 3u) + 1;
    const bool checked = (h[1] & 1) == 0;
    // Checksums between several blocks are not read, and neither are channels that only the packets
    // tell.
    if (h[0] != 0xff || (h[1] & 0xf6) != 0xf0 || rate >= 13 || channels == 0 ||
        (checked && blocks > 1)) {
        return false;
    }
    *p = (struct stream_packet){.format = AUDIO_ID_AAC,
                                .object = (h[2] >> 6) + 1u,
                                .rate = rates[rate],
                                .channels = channels == 7 ? 8 : channels,
                                .frames = blocks * 1024,
                                .head = checked ? 9 : 7,
                                .bytes = (h[3] & 3u) << 11 | (uint32_t)h[4] << 3 | h[5] >> 5};
    return p->bytes > p->head;
}

static bool read_head(uint32_t type, const uint8_t *h, uint32_t free_bytes, struct stream_packet *p)
{
    return is_adts(type) ? read_adts(h, p) : read_mpeg(h, free_bytes, p);
}

// Whether two headers can be of one file. Rates in bits and the number of channels may change.
static bool same_file(uint32_t type, const uint8_t *a, const uint8_t *b)
{
    const bool same = a[0] == b[0] && ((a[1] ^ b[1]) & 0xfe) == 0;
    if (is_adts(type)) {
        return same && ((a[2] ^ b[2]) & 0xfd) == 0 && ((a[3] ^ b[3]) & 0xc0) == 0;
    }
    return same && ((a[2] ^ b[2]) & 0x0c) == 0 && (a[2] >> 4 == 0) == (b[2] >> 4 == 0);
}

const uint8_t *audio_stream_look(const struct audio_file *file, struct audio_ahead *ahead,
                                 uint64_t place, uint64_t end)
{
    if (place >= end || end - place < HEAD) {
        return NULL;
    }
    if (place < ahead->place || place + HEAD > ahead->place + ahead->filled) {
        const uint64_t left = end - place;
        ahead->place = place;
        ahead->filled = left < sizeof ahead->bytes ? (uint32_t)left : (uint32_t)sizeof ahead->bytes;
        if (!audio_get(file, place, ahead->bytes, ahead->filled)) {
            ahead->filled = 0;
            return NULL;
        }
    }
    return ahead->bytes + (place - ahead->place);
}

// Whether `more` packets of the same kind follow a packet, or those up to the end.
static bool followed(const struct audio_file *file, const uint8_t *head, uint64_t place,
                     uint64_t end, uint32_t free_bytes, uint32_t more)
{
    struct audio_ahead ahead = {0};
    struct stream_packet packet;
    uint8_t h[HEAD];
    memcpy(h, head, sizeof h);
    while (read_head(file->type, h, free_bytes, &packet) && packet.bytes >= HEAD &&
           packet.bytes <= end - place) {
        place += packet.bytes;
        if (more == 0 || place == end) {
            return true;
        }
        const uint8_t *next = audio_stream_look(file, &ahead, place, end);
        if (next == NULL || !same_file(file->type, head, next)) {
            return false;
        }
        memcpy(h, next, sizeof h);
        more--;
    }
    return false;
}

// Three headers at the same distance tell how long the packets are, or 0.
static uint32_t find_free_bytes(const struct audio_file *file, const uint8_t *head, uint64_t place,
                                uint64_t end, uint32_t padding)
{
    struct audio_ahead ahead = {0};
    for (uint32_t k = FREE_LEAST + padding; k <= FREE_MOST; k++) {
        const uint8_t *next = audio_stream_look(file, &ahead, place + k, end);
        if (next == NULL) {
            return 0;
        }
        if (same_file(file->type, head, next) && followed(file, head, place, end, k - padding, 2)) {
            return k - padding;
        }
    }
    return 0;
}

// Behind the ID3v2 tags at the beginning.
static uint64_t skip_tags(const struct audio_file *file)
{
    uint64_t place = 0;
    uint8_t h[10];
    for (int i = 0; i < TAGS && audio_get(file, place, h, sizeof h) && memcmp(h, "ID3", 3) == 0 &&
                    h[3] != 0xff && h[4] != 0xff && ((h[6] | h[7] | h[8] | h[9]) & 0x80) == 0;
         i++) {
        const uint64_t bytes =
            (uint32_t)h[6] << 21 | (uint32_t)h[7] << 14 | (uint32_t)h[8] << 7 | h[9];
        place += sizeof h + bytes + ((h[5] & 0x10) != 0 ? sizeof h : 0);
    }
    return place < file->size ? place : file->size;
}

// Before the tags at the end.
static uint64_t cut_tags(const struct audio_file *file, uint64_t begin)
{
    uint64_t end = file->size;
    uint8_t h[APE_TAG];
    if (end - begin >= OLD_TAG && audio_get(file, end - OLD_TAG, h, 3) &&
        memcmp(h, "TAG", 3) == 0) {
        end -= OLD_TAG;
    }
    if (end - begin >= APE_TAG && audio_get(file, end - APE_TAG, h, APE_TAG) &&
        memcmp(h, "APETAGEX", 8) == 0) {
        const uint64_t bytes = (uint64_t)little32(h + 12) + (h[23] >> 7 != 0 ? APE_TAG : 0);
        end = bytes >= APE_TAG && bytes <= end - begin ? end - bytes : end;
    }
    return end;
}

// Looks for the first packet, and sets where the packets are, and how long if they do not say it.
static bool find(struct audio_file *file)
{
    const uint64_t begin = skip_tags(file), end = cut_tags(file, begin);
    struct audio_ahead ahead = {0};
    struct stream_packet packet;
    uint32_t searches = 0;
    const uint8_t *h;
    for (uint64_t place = begin; place - begin < LOOK_FOR; place++) {
        if ((h = audio_stream_look(file, &ahead, place, end)) == NULL) {
            return false;
        }
        file->type = AUDIO_FILE_ADTS;
        if (!read_adts(h, &packet)) {
            if (!read_mpeg(h, 0, &packet)) {
                continue;
            }
            file->type = packet.format == AUDIO_ID_MP1   ? AUDIO_FILE_MP1
                         : packet.format == AUDIO_ID_MP2 ? AUDIO_FILE_MP2
                                                         : AUDIO_FILE_MP3;
        }
        uint32_t free_bytes = 0;
        if (packet.free && (searches++ >= 16 || (free_bytes = find_free_bytes(
                                                     file, h, place, end, packet.padding)) == 0)) {
            continue;
        }
        if (followed(file, h, place, end, free_bytes, 3)) {
            file->data = (struct audio_chunk){.place = place, .bytes = end - place};
            file->packets.size = free_bytes;
            return true;
        }
    }
    return false;
}

static bool recognise(struct audio_file *file, const uint8_t *head, size_t count)
{
    (void)head;
    return count >= HEAD && find(file);
}

// The first packet of layer 3 is often silence that holds the number of packets: "Xing" or "Info"
// with what LAME adds to them, or "VBRI" by Fraunhofer. It is then not one of the sound.
static bool read_count(struct audio_file *file, const uint8_t *h, const struct stream_packet *first)
{
    uint8_t b[200] = {0};
    const uint32_t side =
        (h[1] & 8) != 0 ? (first->channels == 1 ? 17 : 32) : (first->channels == 1 ? 9 : 17);
    const uint32_t count = first->bytes < sizeof b ? first->bytes : (uint32_t)sizeof b;
    struct audio_packet_table *t = &file->packets;
    if (!audio_get(file, file->data.place, b, count)) {
        return false;
    }
    if (big32(b + 36) == AUDIO_CODE('V', 'B', 'R', 'I')) {
        t->count = big32(b + 36 + 14);
        return true;
    }
    uint32_t at = AUDIO_STREAM_MPEG + side;
    for (int i = 0; big32(b + at) != AUDIO_CODE('X', 'i', 'n', 'g') &&
                    big32(b + at) != AUDIO_CODE('I', 'n', 'f', 'o');
         i++) {
        if (i == 1) {
            return false;
        }
        at += 2; // a checksum
    }
    const uint32_t has = big32(b + at + 4);
    at += 8;
    if ((has & 1) != 0) {
        t->count = big32(b + at);
        at += 4;
    }
    at += ((has & 2) != 0 ? 4u : 0) + ((has & 4) != 0 ? 100u : 0) + ((has & 8) != 0 ? 4u : 0);
    // What the encoder put before the sound and behind it
    const uint32_t gaps = at + 24 <= count ? (uint32_t)b[at + 21] << 16 | big16(b + at + 22) : 0;
    const uint32_t behind = gaps & 0xfff;
    const uint64_t all = t->count * first->frames;
    if (gaps != 0 && all != 0) {
        const uint64_t priming = (gaps >> 12) + DECODER;
        const uint64_t remainder = behind > DECODER ? behind - DECODER : 0;
        if (priming + remainder < all) {
            t->priming = priming;
            t->remainder = remainder;
            t->valid = all - priming - remainder;
            t->has_valid = true;
        }
    }
    return true;
}

static enum audio_file_error open(struct audio_file *file)
{
    uint8_t h[HEAD];
    struct stream_packet first;
    if (!audio_get(file, file->data.place, h, sizeof h) ||
        !read_head(file->type, h, file->packets.size, &first)) {
        return AUDIO_FILE_READ_FAILED;
    }
    file->first_chunk = file->end = file->size;
    file->holder = file->data;
    file->description = (struct audio_description){
        .sample_rate = first.rate,
        .format_id = first.format,
        .format_flags = first.object,
        .frames_per_packet = first.frames,
        .channels_per_frame = first.channels,
    };
    memcpy(file->packets.head, h, sizeof h);
    struct audio_packet_table *t = &file->packets;
    if (file->type == AUDIO_FILE_MP3 && read_count(file, h, &first)) {
        file->data.place += first.bytes;
        file->data.bytes -= first.bytes;
    }
    if (t->count == 0 || t->count > file->data.bytes / HEAD) {
        // A guess: as if all packets were like the first.
        t->has_valid = false;
        t->priming = t->remainder = t->valid = 0;
        t->count = file->data.bytes / first.bytes;
    }
    t->guessed = true;
    return AUDIO_FILE_OK;
}

bool audio_stream_next(const struct audio_file *file, struct audio_packet *p)
{
    const struct audio_chunk *data = &file->data;
    const uint64_t end = data->place + data->bytes;
    struct stream_packet packet;
    bool lost = false;
    for (uint64_t place = data->place + p->next_place;; place++, lost = true) {
        const uint8_t *h = audio_stream_look(file, &p->sizes, place, end);
        if (h == NULL) {
            return false;
        }
        // What is broken is skipped. Behind it, a header counts when another one follows.
        if (!same_file(file->type, file->packets.head, h) ||
            !read_head(file->type, h, file->packets.size, &packet) || packet.bytes < HEAD ||
            packet.bytes > end - place ||
            (lost && !followed(file, h, place, end, file->packets.size, 1))) {
            continue;
        }
        p->place = place + packet.head;
        p->bytes = packet.bytes - packet.head;
        p->frames = packet.frames;
        p->next_place = place - data->place + packet.bytes;
        return true;
    }
}

static enum audio_file_error refuse(struct audio_file *file)
{
    (void)file;
    return AUDIO_FILE_BAD_FORMAT;
}

static bool no_chunk(const struct audio_file *file, uint64_t place, struct audio_chunk *chunk)
{
    (void)file;
    (void)place;
    (void)chunk;
    return false;
}

static size_t no_head(const struct audio_file *file, uint32_t id, uint64_t bytes, uint8_t *head)
{
    (void)file;
    (void)id;
    (void)bytes;
    (void)head;
    return 0;
}

const struct audio_kind audio_kind_stream = {
    .recognise = recognise,
    .open = open,
    .create = refuse,
    .finish = refuse,
    .chunk_at = no_chunk,
    .chunk_head = no_head,
    .align = 1,
    .most = 0, // nothing can be added
};
