// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// Files of packets with headers, for the suite and for the seeds of the fuzzer. What is in the
// packets is no sound: each is filled with its number.

#ifndef STREAMS_H
#define STREAMS_H

#include <string.h>

#include "audio_packets.h"

struct stream {
    uint8_t bytes[65536];
    size_t at;
    uint32_t packets;
};

static inline void stream_add(struct stream *s, const void *bytes, size_t count)
{
    memcpy(s->bytes + s->at, bytes, count);
    s->at += count;
}

// One packet with this header.
static inline uint8_t *stream_packet(struct stream *s, uint32_t head, uint32_t bytes)
{
    uint8_t *p = s->bytes + s->at;
    memset(p, (int)(s->packets++ % 200 + 1), bytes);
    for (int i = 0; i < 4; i++) {
        p[i] = (uint8_t)(head >> (24 - 8 * i));
    }
    s->at += bytes;
    return p;
}

// AAC of 44,100 Hz with two channels. `bytes` are without the header.
static inline void stream_adts(struct stream *s, uint32_t bytes, uint32_t blocks, bool checked)
{
    const uint32_t head = checked ? 9 : 7, all = bytes + head;
    uint8_t *p = stream_packet(s, 0xfff15080 - (checked ? 0x10000 : 0), all);
    p[3] = (uint8_t)(0x80 | all >> 11);
    p[4] = (uint8_t)(all >> 3);
    p[5] = (uint8_t)(all << 5 | 31);
    p[6] = (uint8_t)(0xfc | (blocks - 1));
}

static inline void stream_id3(struct stream *s, uint32_t bytes)
{
    const uint8_t head[10] = {
        'I', 'D', '3', 4, 0, 0, 0, 0, (uint8_t)(bytes >> 7), (uint8_t)(bytes & 127)};
    stream_add(s, head, sizeof head);
    memset(s->bytes + s->at, 0xff, bytes); // nobody may look for packets in here
    s->at += bytes;
}

// A frame of a tag. `stuff` puts zeros behind bytes of 255, which the size then does not count in
// version 3 and does in version 4.
static inline void stream_frame(struct stream *s, uint32_t version, const char *code,
                                const char *text, uint32_t bytes, bool stuff)
{
    const size_t begin = s->at, head = version == 2 ? 6 : 10;
    s->at += head;
    for (uint32_t i = 0; i < bytes; i++) {
        s->bytes[s->at++] = (uint8_t)text[i];
        if (stuff && (uint8_t)text[i] == 0xff) {
            s->bytes[s->at++] = 0;
        }
    }
    const size_t size = version == 4 ? s->at - begin - head : bytes;
    memset(s->bytes + begin, 0, head);
    memcpy(s->bytes + begin, code, version == 2 ? 3 : 4);
    const uint32_t shift = version == 4 ? 7 : 8;
    const size_t last = version == 2 ? 5 : 7;
    for (uint32_t i = 0; i < 3; i++) {
        s->bytes[begin + last - i] = (uint8_t)(size >> (shift * i) & (version == 4 ? 127 : 255));
    }
}
// The header, and once the frames are there, its size.
static inline size_t stream_tag(struct stream *s, uint8_t version, uint8_t flags)
{
    const uint8_t head[10] = {'I', 'D', '3', version, 0, flags};
    stream_add(s, head, sizeof head);
    return s->at;
}
static inline void stream_tag_end(struct stream *s, size_t begin)
{
    const size_t size = s->at - begin;
    for (uint32_t i = 0; i < 4; i++) {
        s->bytes[begin - 1 - i] = (uint8_t)(size >> (7 * i) & 127);
    }
}

// Packets of 417 and 418 bytes at 128 kbit/s and 44,100 Hz, behind one that counts them.
static inline void stream_lame(struct stream *s, uint32_t packets, uint32_t before, uint32_t behind)
{
    uint8_t *p = stream_packet(s, 0xfffb9000, 417);
    memset(p + 4, 0, 413);
    memcpy(p + 36, "Info\0\0\0\xf", 8);
    p[46] = (uint8_t)(packets >> 8);
    p[47] = (uint8_t)packets;
    memcpy(p + 156, "LAME3.100", 9);
    p[177] = (uint8_t)(before >> 4);
    p[178] = (uint8_t)(before << 4 | behind >> 8);
    p[179] = (uint8_t)behind;
    for (uint32_t i = 0; i < packets; i++) {
        stream_packet(s, i % 2 == 0 ? 0xfffb9000 : 0xfffb9200, 417 + i % 2);
    }
}

#endif
