// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// MD5 (RFC 1321), which FLAC files have of their samples.

#ifndef AUDIOFILE_MD5_H
#define AUDIOFILE_MD5_H

#include <math.h>
#include <stdint.h>
#include <string.h>

struct md5 {
    uint32_t state[4];
    uint32_t factors[64];
    uint64_t count;
    uint8_t block[64];
};

static inline void md5_init(struct md5 *m)
{
    *m = (struct md5){.state = {0x67452301, 0xefcdab89, 0x98badcfe, 0x10325476}};
    for (int i = 0; i < 64; i++) {
        m->factors[i] = (uint32_t)(fabs(sin(i + 1)) * 0x1p32);
    }
}

static inline void md5_block(struct md5 *m)
{
    static const uint8_t turns[4][4] = {
        {7, 12, 17, 22}, {5, 9, 14, 20}, {4, 11, 16, 23}, {6, 10, 15, 21}};
    uint32_t a = m->state[0], b = m->state[1], c = m->state[2], d = m->state[3], words[16];
    for (int i = 0; i < 16; i++) {
        const uint8_t *p = m->block + 4 * i;
        words[i] = p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
    }
    for (uint32_t i = 0; i < 64; i++) {
        const uint32_t mix = i < 16   ? (b & c) | (~b & d)
                             : i < 32 ? (d & b) | (~d & c)
                             : i < 48 ? b ^ c ^ d
                                      : c ^ (b | ~d);
        const uint32_t word = i < 16 ? i : i < 32 ? 5 * i + 1 : i < 48 ? 3 * i + 5 : 7 * i;
        const uint32_t sum = a + mix + m->factors[i] + words[word % 16];
        const uint32_t turn = turns[i / 16][i % 4];
        a = d;
        d = c;
        c = b;
        b += sum << turn | sum >> (32 - turn);
    }
    m->state[0] += a;
    m->state[1] += b;
    m->state[2] += c;
    m->state[3] += d;
}

static inline void md5_add(struct md5 *m, const uint8_t *bytes, size_t count)
{
    for (size_t i = 0; i < count; i++) {
        m->block[m->count++ % 64] = bytes[i];
        if (m->count % 64 == 0) {
            md5_block(m);
        }
    }
}

static inline void md5_end(struct md5 *m, uint8_t sum[16])
{
    const uint64_t bits = m->count * 8;
    const uint8_t one = 0x80, zero = 0;
    md5_add(m, &one, 1);
    while (m->count % 64 != 56) {
        md5_add(m, &zero, 1);
    }
    for (int i = 0; i < 8; i++) {
        const uint8_t byte = (uint8_t)(bits >> (8 * i));
        md5_add(m, &byte, 1);
    }
    for (int i = 0; i < 16; i++) {
        sum[i] = (uint8_t)(m->state[i / 4] >> (8 * (i % 4)));
    }
}

#endif
