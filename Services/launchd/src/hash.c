/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * SipHash-2-4, written from "SipHash: a fast short-input PRF" (Aumasson, Bernstein, 2012).
 * Without its key the values that somebody sees or guesses say nothing about the others.
 */

#include "hash.h"

#include <stdbool.h>
#include <stddef.h>
#include <string.h>
#include <sys/random.h>
#include <unistd.h>

#define BLOCK 8

struct sip {
    uint64_t v0, v1, v2, v3;
};

static uint64_t rotate(uint64_t x, unsigned bits)
{
    return x << bits | x >> (64 - bits);
}

static void sip_rounds(struct sip *s, int count)
{
    while (count-- > 0) {
        s->v0 += s->v1;
        s->v1 = rotate(s->v1, 13) ^ s->v0;
        s->v0 = rotate(s->v0, 32);
        s->v2 += s->v3;
        s->v3 = rotate(s->v3, 16) ^ s->v2;
        s->v0 += s->v3;
        s->v3 = rotate(s->v3, 21) ^ s->v0;
        s->v2 += s->v1;
        s->v1 = rotate(s->v1, 17) ^ s->v2;
        s->v2 = rotate(s->v2, 32);
    }
}

static void sip_block(struct sip *s, uint64_t block)
{
    s->v3 ^= block;
    sip_rounds(s, 2);
    s->v0 ^= block;
}

/* Up to BLOCK bytes, lowest first. */
static uint64_t load(const unsigned char *bytes, size_t length)
{
    uint64_t block = 0;

    for (size_t i = 0; i < length; i++) {
        block |= (uint64_t)bytes[i] << (8 * i);
    }
    return block;
}

uint64_t hash_with_key(const uint64_t key[2], uint64_t scope, const char *string)
{
    const unsigned char *bytes = (const unsigned char *)string;
    size_t length = strlen(string);
    size_t whole = length - length % BLOCK;
    struct sip s = {
        .v0 = key[0] ^ 0x736f6d6570736575ull,
        .v1 = key[1] ^ 0x646f72616e646f6dull,
        .v2 = key[0] ^ 0x6c7967656e657261ull,
        .v3 = key[1] ^ 0x7465646279746573ull,
    };

    sip_block(&s, scope);
    for (size_t at = 0; at < whole; at += BLOCK) {
        sip_block(&s, load(bytes + at, BLOCK));
    }
    /* The last block has what is left and the length of all, modulo 256. */
    sip_block(&s, load(bytes + whole, length - whole) | (uint64_t)(BLOCK + length) << 56);
    s.v2 ^= 0xff;
    sip_rounds(&s, 4);
    return s.v0 ^ s.v1 ^ s.v2 ^ s.v3;
}

uint64_t hash_string(uint64_t scope, const char *string)
{
    /* Made once, by the first call: a table would lose its nodes if the key changed. */
    static uint64_t key[2];
    static bool made;

    if (!made) {
        if (getentropy(key, sizeof(key)) != 0) {
            /* It cannot fail for 16 bytes. If it does, an address that the kernel chose is
             * better than a process 1 that ends. */
            key[0] = (uint64_t)(uintptr_t)&key;
            key[1] = (uint64_t)(uintptr_t)&scope;
        }
        made = true;
    }
    return hash_with_key(key, scope, string);
}
