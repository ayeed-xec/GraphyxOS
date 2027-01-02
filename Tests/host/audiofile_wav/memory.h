// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// A file in memory for the tests of Libraries/libaudiofile, that can fail when it is told
// to, and the means to check.

#ifndef AUDIOFILE_MEMORY_H
#define AUDIOFILE_MEMORY_H

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "audio_file.h"

struct memory {
    uint8_t *bytes; // always of the exact size, so that a sanitizer sees what goes past it
    size_t size;
    long left; // calls until one fails; less than 0: none does
};

static inline ptrdiff_t memory_read(void *context, uint64_t place, void *bytes, size_t count)
{
    struct memory *m = context;
    if (m->left == 0) {
        return -1;
    }
    m->left--;
    if (place > m->size) {
        return 0;
    }
    const size_t some = count < m->size - place ? count : m->size - (size_t)place;
    memcpy(bytes, m->bytes + place, some);
    return (ptrdiff_t)some;
}

static inline bool memory_write(void *context, uint64_t place, const void *bytes, size_t count)
{
    struct memory *m = context;
    if (m->left == 0) {
        return false;
    }
    m->left--;
    if (place > m->size) {
        printf("a write behind the end of the file\n");
        abort();
    }
    if (place + count > m->size) {
        uint8_t *more = malloc((size_t)place + count);
        if (more == NULL) {
            abort();
        }
        if (m->size > 0) {
            memcpy(more, m->bytes, m->size);
        }
        free(m->bytes);
        m->bytes = more;
        m->size = (size_t)place + count;
    }
    if (count > 0) {
        memcpy(m->bytes + place, bytes, count);
    }
    return true;
}

static inline bool memory_cut(void *context, uint64_t size)
{
    struct memory *m = context;
    if (m->left == 0) {
        return false;
    }
    m->left--;
    if (size > m->size) {
        printf("a cut behind the end of the file\n");
        abort();
    }
    m->size = (size_t)size;
    return true;
}

static inline struct audio_store memory_store(struct memory *m)
{
    return (struct audio_store){m, memory_read, memory_write, memory_cut};
}

static inline struct memory memory_copy(const void *bytes, size_t size)
{
    struct memory m = {malloc(size > 0 ? size : 1), size, -1};
    if (m.bytes == NULL) {
        abort();
    }
    if (size > 0) {
        memcpy(m.bytes, bytes, size);
    }
    return m;
}

static inline enum audio_file_error memory_open(struct memory *m, struct audio_file *file)
{
    return audio_file_open(file, memory_store(m), m->size);
}

static unsigned long checks, failures;

#define CHECK(condition, ...)                                                                      \
    do {                                                                                           \
        checks++;                                                                                  \
        if (!(condition)) {                                                                        \
            failures++;                                                                            \
            if (failures <= 20) {                                                                  \
                printf("line %d: ", __LINE__);                                                     \
                printf(__VA_ARGS__);                                                               \
                printf("\n");                                                                      \
            }                                                                                      \
        }                                                                                          \
    } while (0)

static inline size_t put(uint8_t *to, size_t at, const char *text, size_t count)
{
    memcpy(to + at, text, count);
    return at + count;
}
// Adds a text to `bytes`, of which `at` are filled.
#define PUT(text) at = put(bytes, at, text, sizeof(text) - 1)

// The same format, as far as a file can say it.
static inline bool same_format(const struct audio_description *a, const struct audio_description *b)
{
    return a->sample_rate == b->sample_rate && a->format_id == b->format_id &&
           a->format_flags == b->format_flags && a->bytes_per_packet == b->bytes_per_packet &&
           a->frames_per_packet == b->frames_per_packet &&
           a->bytes_per_frame == b->bytes_per_frame &&
           a->channels_per_frame == b->channels_per_frame &&
           a->bits_per_channel == b->bits_per_channel;
}

static inline struct audio_description describe(enum audio_encoding encoding, uint32_t bytes,
                                                uint32_t bits, uint32_t channels, double rate)
{
    const struct audio_format format = {
        .encoding = encoding,
        .bytes = (uint8_t)bytes,
        .bits = (uint8_t)bits,
        .aligned_high = bits != bytes * 8,
        .interleaved = true,
        .channels = channels,
        .frame_bytes = bytes * channels,
        .rate = rate,
    };
    return audio_format_describe(&format);
}

#endif
