// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// What the kinds of files share, and what each of them provides.

#ifndef AUDIO_FILE_PARTS_H
#define AUDIO_FILE_PARTS_H

#include "audio_file.h"

struct audio_kind {
    // Whether a file begins like this one. Sets the type.
    bool (*recognise)(struct audio_file *file, const uint8_t *head, size_t count);
    enum audio_file_error (*open)(struct audio_file *file);
    enum audio_file_error (*create)(struct audio_file *file);
    enum audio_file_error (*finish)(struct audio_file *file);
    // Notes in the file that samples of it were written again, or NULL.
    enum audio_file_error (*touch)(struct audio_file *file);
    // The chunk whose header is at `place`, with the size that the file says. Samples that were cut
    // short, or whose size nobody wrote, go on to the end of the file; a second chunk that says so
    // does not.
    bool (*chunk_at)(const struct audio_file *file, uint64_t place, struct audio_chunk *chunk);
    // The header of a chunk, as bytes. Returns how many.
    size_t (*chunk_head)(const struct audio_file *file, uint32_t id, uint64_t bytes, uint8_t *head);
    uint32_t align; // of a chunk: 2 when one of an odd size is followed by a byte
    uint64_t most;  // bytes that a file can have
};
#define AUDIO_CHUNK_HEAD 12u         // the most bytes of a header
#define AUDIO_CHUNK_MOST 0xfffffffeu // bytes of a chunk that is added

// The kind of a type, or NULL.
const struct audio_kind *audio_kind_of(uint32_t type);

extern const struct audio_kind audio_kind_wave;
extern const struct audio_kind audio_kind_wave64; // RF64 and BW64
extern const struct audio_kind audio_kind_aiff;
extern const struct audio_kind audio_kind_caf;
extern const struct audio_kind audio_kind_flac;
extern const struct audio_kind audio_kind_mpeg4;
extern const struct audio_kind audio_kind_stream; // MP3, its older layers, and ADTS

// Exactly `count` bytes, or false.
bool audio_get(const struct audio_file *file, uint64_t place, void *bytes, size_t count);
bool audio_put(const struct audio_file *file, uint64_t place, const void *bytes, size_t count);

// Writes the header of a chunk of `bytes` bytes behind the others, and says where its contents go.
// The file has the chunk once audio_chunk_end was told where they end.
enum audio_file_error audio_chunk_begin(struct audio_file *file, uint32_t id, uint64_t bytes,
                                        uint64_t *contents);
void audio_chunk_end(struct audio_file *file, uint64_t end);

// The next chunk that begins before `end`, which is the size of the file while it is opened. Later
// what is behind the last chunk is not looked at: it goes away when the file is finished.
bool audio_chunk_next(const struct audio_file *file, uint64_t end, struct audio_chunk *chunk);

// An atom of an MPEG-4 file that begins at `place`, which has to end before `end`.
bool audio_atom_at(const struct audio_file *file, uint64_t place, uint64_t end,
                   struct audio_chunk *atom);
// The first atom with this name inside another one, behind its first `skip` bytes.
bool audio_atom_find(const struct audio_file *file, const struct audio_chunk *parent, uint32_t skip,
                     uint32_t id, struct audio_chunk *atom);

// The layout that a mask of WAV files names: its lowest bits belong to the first channels, and
// channels without a bit have no label.
void audio_read_mask(struct audio_file *file, uint32_t mask);

// Whether this is the chunk with the samples. While a file is opened, the first one that could be.
static inline bool is_holder(const struct audio_file *file, const struct audio_chunk *chunk)
{
    return file->holder.place == 0 || file->holder.place == chunk->place;
}

static inline uint16_t little16(const uint8_t *p)
{
    return (uint16_t)(p[0] | p[1] << 8);
}
static inline uint32_t little32(const uint8_t *p)
{
    return little16(p) | (uint32_t)little16(p + 2) << 16;
}
static inline uint64_t little64(const uint8_t *p)
{
    return little32(p) | (uint64_t)little32(p + 4) << 32;
}
static inline uint16_t big16(const uint8_t *p)
{
    return (uint16_t)(p[0] << 8 | p[1]);
}
static inline uint32_t big32(const uint8_t *p)
{
    return AUDIO_CODE(p[0], p[1], p[2], p[3]);
}
static inline uint64_t big64(const uint8_t *p)
{
    return (uint64_t)big32(p) << 32 | big32(p + 4);
}
static inline void put_little(uint8_t *p, uint64_t value, size_t bytes)
{
    for (size_t i = 0; i < bytes; i++) {
        p[i] = (uint8_t)(value >> (8 * i));
    }
}
static inline void put_big(uint8_t *p, uint64_t value, size_t bytes)
{
    for (size_t i = 0; i < bytes; i++) {
        p[i] = (uint8_t)(value >> (8 * (bytes - 1 - i)));
    }
}

#endif
