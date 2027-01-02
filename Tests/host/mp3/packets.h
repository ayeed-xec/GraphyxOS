// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// Makes packets of MPEG sound (ISO 11172-3) with one line of the spectrum in each channel, for the
// suite and for the seeds of the fuzzer. The rate is 44,100 Hz.

#ifndef MP3_PACKETS_H
#define MP3_PACKETS_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

struct bits {
    uint8_t *bytes;
    size_t at;
};

static inline void put(struct bits *b, uint32_t value, uint32_t count)
{
    while (count-- > 0) {
        b->bytes[b->at / 8] |= (uint8_t)((value >> count & 1) << (7 - b->at % 8));
        b->at++;
    }
}

#define PACKET 417u // bytes, at 128 kbit/s

// The spectrum of a granule: lines in pairs, with the codes of Huffman table 1.
static inline void put_line(struct bits *b, uint32_t line, bool negative)
{
    for (uint32_t pair = 0; pair < line / 2; pair++) {
        put(b, 1, 1);
    }
    put(b, 1, line % 2 == 0 ? 2 : 3);
    put(b, negative, 1);
}
static inline uint32_t line_bits(uint32_t line)
{
    return line / 2 + (line % 2 == 0 ? 2 : 3) + 1;
}

// Layer 3: lines[channel], with the spectrum of each packet `early` bytes before its own place, in
// what the packet before has left over. `packets` has room for `count` packets and is all zeros.
static inline void make_layer3(uint8_t *packets, uint32_t count, uint32_t channels,
                               const uint32_t *lines, uint32_t gain, uint32_t early)
{
    const uint32_t side = channels == 1 ? 17 : 32, room = PACKET - 4 - side;
    uint8_t spectrum[PACKET] = {0};
    struct bits s = {spectrum, 0};
    for (uint32_t i = 0; i < 2 * channels; i++) {
        put_line(&s, lines[i % channels], i >= channels);
    }
    for (uint32_t k = 0; k < count; k++) {
        uint8_t *packet = packets + (size_t)k * PACKET;
        const uint32_t begin = k == 0 ? 0 : early;
        struct bits b = {packet, 0};
        put(&b, channels == 1 ? 0xfffb90c0 : 0xfffb9000, 32);
        put(&b, begin, 9);
        put(&b, 0, channels == 1 ? 5 : 3);
        put(&b, 0, 4 * channels);
        for (uint32_t i = 0; i < 2 * channels; i++) {
            const uint32_t line = lines[i % channels];
            put(&b, line_bits(line), 12);
            put(&b, line / 2 + 1, 9); // pairs
            put(&b, gain, 8);
            put(&b, 0, 4 + 1);
            put(&b, 1 << 10 | 1 << 5 | 1, 15); // table 1 everywhere
            put(&b, 7 << 3 | 7, 7);
            put(&b, 0, 3);
        }
        for (uint32_t i = 0; i < (s.at + 7) / 8; i++) {
            if (i < begin) {
                *(packet - begin + i) = spectrum[i]; // at the end of the packet before
            }
            else if (i - begin < room) {
                packet[4 + side + i - begin] = spectrum[i];
            }
        }
    }
}

// Layer 1 with two channels: one band of the 32, always at its highest value.
#define PACKET1 104u // bytes, at 96 kbit/s
static inline void make_layer1(uint8_t *packet, uint32_t band)
{
    struct bits b = {packet, 0};
    put(&b, 0xffff3000, 32);
    for (uint32_t i = 0; i < 64; i++) {
        put(&b, i / 2 == band ? 3 : 0, 4);
    }
    put(&b, 9 << 6 | 9, 12); // an eighth of the most
    for (uint32_t i = 0; i < 24; i++) {
        put(&b, 14, 4);
    }
}

#endif
