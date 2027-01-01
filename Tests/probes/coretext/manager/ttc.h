// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// A TrueType collection made of two TrueType files, for the probes that ask what
// CoreText does with a file of more than one face.
//
// The collection is the 'ttcf' header, version 1.0, with the offsets of two table
// directories, then the two files whole, each starting on a four-byte boundary. A table
// record holds its table's offset from the start of the file, so every record has the
// place of its file in the collection added to it. Nothing else is recomputed: the
// checksums of the tables still hold, and the whole-file checksum in 'head' is not one a
// reader of a collection checks.

#ifndef CORETEXT_MANAGER_TTC_H
#define CORETEXT_MANAGER_TTC_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

enum {
    TTC_HEADER_LENGTH = 12,
    TTC_FACES = 2,
    SFNT_DIRECTORY_LENGTH = 12,
    SFNT_RECORD_LENGTH = 16,
    SFNT_RECORD_OFFSET = 8,
};

static inline uint32_t ttc_get32(const unsigned char *at)
{
    return (uint32_t)at[0] << 24 | (uint32_t)at[1] << 16 | (uint32_t)at[2] << 8 | (uint32_t)at[3];
}

static inline void ttc_put32(unsigned char *at, uint32_t value)
{
    at[0] = (unsigned char)(value >> 24);
    at[1] = (unsigned char)(value >> 16);
    at[2] = (unsigned char)(value >> 8);
    at[3] = (unsigned char)value;
}

// ttc_place copies one file to `place` in the collection and moves its table records.
// It is false when the file is too short to hold the table directory it declares.
static inline bool ttc_place(unsigned char *collection, size_t place, const unsigned char *file,
                             size_t length)
{
    if (length < SFNT_DIRECTORY_LENGTH)
        return false;
    size_t const tables = (size_t)file[4] << 8 | file[5];

    if (SFNT_DIRECTORY_LENGTH + tables * SFNT_RECORD_LENGTH > length)
        return false;
    memcpy(collection + place, file, length);
    for (size_t i = 0; i < tables; i++) {
        unsigned char *const offset = collection + place + SFNT_DIRECTORY_LENGTH +
                                      i * SFNT_RECORD_LENGTH + SFNT_RECORD_OFFSET;

        ttc_put32(offset, ttc_get32(offset) + (uint32_t)place);
    }
    return true;
}

// ttc_wrap returns the collection, which the caller frees, and its length, or NULL when
// a file is malformed or there is no memory.
static inline unsigned char *ttc_wrap(const unsigned char *first, size_t first_length,
                                      const unsigned char *second, size_t second_length,
                                      size_t *length)
{
    size_t const first_place = TTC_HEADER_LENGTH + TTC_FACES * 4;
    size_t const second_place = (first_place + first_length + 3) & ~(size_t)3;
    unsigned char *const collection = calloc(1, second_place + second_length);

    if (collection == NULL)
        return NULL;
    memcpy(collection, "ttcf", 4);
    ttc_put32(collection + 4, 0x00010000);
    ttc_put32(collection + 8, TTC_FACES);
    ttc_put32(collection + 12, (uint32_t)first_place);
    ttc_put32(collection + 16, (uint32_t)second_place);
    if (!ttc_place(collection, first_place, first, first_length) ||
        !ttc_place(collection, second_place, second, second_length)) {
        free(collection);
        return NULL;
    }
    *length = second_place + second_length;
    return collection;
}

#endif
