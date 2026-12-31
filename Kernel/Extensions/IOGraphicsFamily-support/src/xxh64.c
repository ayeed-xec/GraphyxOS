// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors
#include "xxh64.h"

static const uint64_t PRIME1 = 0x9E3779B185EBCA87;
static const uint64_t PRIME2 = 0xC2B2AE3D27D4EB4F;
static const uint64_t PRIME3 = 0x165667B19E3779F9;
static const uint64_t PRIME4 = 0x85EBCA77C2B2AE63;
static const uint64_t PRIME5 = 0x27D4EB2F165667C5;

static uint64_t rotate(uint64_t value, unsigned bits)
{
    return (value << bits) | (value >> (64 - bits));
}

// The input is a string of bytes; lanes are little-endian on every machine.
static uint64_t lane(const uint8_t *bytes, unsigned size)
{
    uint64_t value = 0;
    for (unsigned i = 0; i < size; i++)
        value |= (uint64_t)bytes[i] << (8 * i);
    return value;
}

static uint64_t mix(uint64_t accumulator, uint64_t input)
{
    return rotate(accumulator + input * PRIME2, 31) * PRIME1;
}

static uint64_t merge(uint64_t hash, uint64_t accumulator)
{
    return (hash ^ mix(0, accumulator)) * PRIME1 + PRIME4;
}

uint64_t xxh64(const void *data, size_t length, uint64_t seed)
{
    const uint8_t *bytes = data;
    size_t left = length;
    uint64_t hash;

    if (left >= 32) {
        uint64_t a = seed + PRIME1 + PRIME2;
        uint64_t b = seed + PRIME2;
        uint64_t c = seed;
        uint64_t d = seed - PRIME1;
        for (; left >= 32; left -= 32, bytes += 32) {
            a = mix(a, lane(bytes, 8));
            b = mix(b, lane(bytes + 8, 8));
            c = mix(c, lane(bytes + 16, 8));
            d = mix(d, lane(bytes + 24, 8));
        }
        hash = rotate(a, 1) + rotate(b, 7) + rotate(c, 12) + rotate(d, 18);
        hash = merge(hash, a);
        hash = merge(hash, b);
        hash = merge(hash, c);
        hash = merge(hash, d);
    }
    else {
        hash = seed + PRIME5;
    }
    hash += length;

    for (; left >= 8; left -= 8, bytes += 8)
        hash = rotate(hash ^ mix(0, lane(bytes, 8)), 27) * PRIME1 + PRIME4;
    if (left >= 4) {
        hash = rotate(hash ^ (lane(bytes, 4) * PRIME1), 23) * PRIME2 + PRIME3;
        left -= 4;
        bytes += 4;
    }
    for (; left > 0; left--, bytes++)
        hash = rotate(hash ^ (*bytes * PRIME5), 11) * PRIME1;

    hash = (hash ^ (hash >> 33)) * PRIME2;
    hash = (hash ^ (hash >> 29)) * PRIME3;
    return hash ^ (hash >> 32);
}
