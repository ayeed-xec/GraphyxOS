// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// Reads the bits of a compressed stream one after another. Nothing is read behind the end, however
// many bits are asked for.

#ifndef AUDIO_BITS_H
#define AUDIO_BITS_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

// Bits, the highest of each byte first. `cache` has `have` of them at its top. What is below is
// zeros, or the bits that come next, which bits_fill() puts there again. Behind the end come zeros,
// and `over` is set once one of them was taken.
struct bits {
    const uint8_t *next;
    const uint8_t *end;
    uint64_t cache;
    uint32_t have;
    bool over;
};

// At least 56 bits, unless the end is near.
static inline void bits_fill(struct bits *b)
{
    if (b->end - b->next >= 8) {
        uint64_t more;
        memcpy(&more, b->next, sizeof more);
        b->cache |= __builtin_bswap64(more) >> b->have;
        b->next += (63 - b->have) >> 3;
        b->have |= 56;
        return;
    }
    while (b->have <= 56 && b->next < b->end) {
        b->cache |= (uint64_t)*b->next++ << (56 - b->have);
        b->have += 8;
    }
}

static inline void bits_drop(struct bits *b, uint32_t count)
{
    if (count > b->have) {
        b->over = true;
        b->cache = 0;
        b->have = 0;
        return;
    }
    b->cache = count < 64 ? b->cache << count : 0;
    b->have -= count;
}

// 0 to 56 bits
static inline uint64_t bits_take(struct bits *b, uint32_t count)
{
    if (count == 0) {
        return 0;
    }
    if (b->have < count) {
        bits_fill(b);
    }
    const uint64_t value = b->cache >> (64 - count);
    bits_drop(b, count);
    return value;
}

static inline int64_t bits_take_signed(struct bits *b, uint32_t count)
{
    const uint64_t value = bits_take(b, count);
    const uint64_t sign = count == 0 ? 0 : 1ull << (count - 1);
    return (int64_t)((value ^ sign) - sign);
}

// How many zeros come before a one, which is taken as well.
static inline uint32_t bits_take_zeros(struct bits *b)
{
    uint32_t zeros = 0;
    for (;;) {
        if (b->have < 32) {
            bits_fill(b);
        }
        if (b->have == 0) {
            b->over = true;
            return zeros;
        }
        const uint32_t some = b->cache == 0 ? 64 : (uint32_t)__builtin_clzll(b->cache);
        if (some < b->have) {
            bits_drop(b, some + 1);
            return zeros + some;
        }
        zeros += b->have;
        bits_drop(b, b->have);
    }
}

static inline struct bits bits_of(const uint8_t *bytes, size_t count)
{
    return (struct bits){bytes, bytes + count, 0, 0, false};
}

#endif
