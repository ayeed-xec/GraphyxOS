/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * The other direction of Kernel/libapfs/src/lzvn.c, where the operations are explained by what
 * they decode to. The longest of the matches a hash chain offers is taken, and the shortest
 * operation that holds its distance.
 */

#include "lzvn.h"

#include <stdint.h>
#include <string.h>

#define HASH_BITS 14
#define CHAIN 64
#define MATCH_MIN 4u
#define END_LENGTH 8u

struct output {
    unsigned char *at;
    size_t length;
    size_t room;
};

static void out(struct output *o, size_t byte)
{
    if (o->length < o->room)
        o->at[o->length] = (unsigned char)byte;
    o->length++;
}

static uint32_t hash(const unsigned char *p)
{
    uint32_t word;

    memcpy(&word, p, sizeof(word));
    return word * 2654435761u >> (32 - HASH_BITS);
}

/* A run of 1 to 271, of literals (0xe0) or of a match that goes on (0xf0). */
static size_t out_run(struct output *o, size_t kind, size_t length)
{
    const size_t n = length < 271 ? length : 271;

    if (n >= 16) {
        out(o, kind);
        out(o, n - 16);
    }
    else {
        out(o, kind | n);
    }
    return n;
}

static void out_literals(struct output *o, const unsigned char *from, size_t length)
{
    for (size_t i = 0; i < length; i++)
        out(o, from[i]);
}

/* Up to three literals go with the match; the others go before it. */
static void out_match(struct output *o, const unsigned char *literals, size_t count, size_t match,
                      size_t distance)
{
    size_t now;

    while (count > 3) {
        const size_t n = out_run(o, 0xe0, count);

        out_literals(o, literals, n);
        literals += n;
        count -= n;
    }
    if (match == 0) {
        if (count != 0) {
            out_run(o, 0xe0, count);
            out_literals(o, literals, count);
        }
        return;
    }
    if (distance >= 0x600 && distance < 0x4000) {
        now = match < 34 ? match : 34;
        out(o, 0xa0 | count << 3 | (now - 3) >> 2);
        out(o, ((now - 3) & 3) | (distance & 0x3f) << 2);
        out(o, distance >> 6);
    }
    else {
        /* Other operations have the codes a longer match with literals would take. */
        now = match < 10 - 2 * count ? match : 10 - 2 * count;
        if (distance < 0x600) {
            out(o, count << 6 | (now - 3) << 3 | distance >> 8);
            out(o, distance & 0xff);
        }
        else {
            out(o, count << 6 | (now - 3) << 3 | 7);
            out(o, distance & 0xff);
            out(o, distance >> 8);
        }
    }
    out_literals(o, literals, count);
    for (match -= now; match != 0;)
        match -= out_run(o, 0xf0, match);
}

size_t lzvn_encode(const unsigned char *from, size_t length, unsigned char *to, size_t room)
{
    static uint32_t first[1u << HASH_BITS]; /* a position and one, or 0 */
    static uint32_t before[LZVN_CHUNK];
    struct output o = {to, 0, room};
    size_t literals = 0;
    size_t at = 0;

    if (length > LZVN_CHUNK)
        return 0;
    memset(first, 0, sizeof(first));
    while (at < length) {
        size_t best = 0;
        size_t distance = 0;

        if (length - at >= MATCH_MIN) {
            uint32_t old = first[hash(from + at)];

            for (int tries = CHAIN; old != 0 && tries != 0; tries--, old = before[old - 1]) {
                const unsigned char *candidate = from + old - 1;
                size_t n = 0;

                while (n < length - at && candidate[n] == from[at + n])
                    n++;
                if (n > best) {
                    best = n;
                    distance = at - (old - 1);
                }
            }
        }
        if (best < MATCH_MIN)
            best = 1;
        else
            out_match(&o, from + literals, at - literals, best, distance);
        for (size_t end = at + best; at < end; at++) {
            if (length - at >= MATCH_MIN) {
                const uint32_t h = hash(from + at);

                before[at] = first[h];
                first[h] = (uint32_t)at + 1;
            }
        }
        if (best != 1)
            literals = at;
    }
    out_match(&o, from + literals, at - literals, 0, 0);
    out(&o, 0x06);
    for (size_t i = 1; i < END_LENGTH; i++)
        out(&o, 0);
    return o.length <= room ? o.length : 0;
}
