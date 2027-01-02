// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// Sound files, read and written in plain C (ADR-1242). Nothing here takes memory or waits for
// anything but the two functions that the caller gives, and every length in a file is checked
// against the file before it is believed.

#ifndef AUDIO_FILE_H
#define AUDIO_FILE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "audio_format.h"
#include "audio_layout.h"

#define AUDIO_CODE(a, b, c, d)                                                                     \
    ((uint32_t)(a) << 24 | (uint32_t)(b) << 16 | (uint32_t)(c) << 8 | (uint32_t)(d))

// The kinds of files, with the numbers of AudioFileTypeID.
enum {
    AUDIO_FILE_WAVE = AUDIO_CODE('W', 'A', 'V', 'E'),
    AUDIO_FILE_RF64 = AUDIO_CODE('R', 'F', '6', '4'),
    AUDIO_FILE_BW64 = AUDIO_CODE('B', 'W', '6', '4'),
    AUDIO_FILE_AIFF = AUDIO_CODE('A', 'I', 'F', 'F'),
    AUDIO_FILE_AIFC = AUDIO_CODE('A', 'I', 'F', 'C'),
    AUDIO_FILE_CAF = AUDIO_CODE('c', 'a', 'f', 'f'),
    // These are read and not written.
    AUDIO_FILE_FLAC = AUDIO_CODE('f', 'l', 'a', 'c'),
    AUDIO_FILE_MPEG4 = AUDIO_CODE('m', 'p', '4', 'f'),
    AUDIO_FILE_M4A = AUDIO_CODE('m', '4', 'a', 'f'),
    AUDIO_FILE_M4B = AUDIO_CODE('m', '4', 'b', 'f'),
    AUDIO_FILE_MP1 = AUDIO_CODE('M', 'P', 'G', '1'),
    AUDIO_FILE_MP2 = AUDIO_CODE('M', 'P', 'G', '2'),
    AUDIO_FILE_MP3 = AUDIO_CODE('M', 'P', 'G', '3'),
    AUDIO_FILE_ADTS = AUDIO_CODE('a', 'd', 't', 's'), // AAC with a header before each packet
};

enum audio_file_error {
    AUDIO_FILE_OK,
    AUDIO_FILE_READ_FAILED,
    AUDIO_FILE_WRITE_FAILED,
    AUDIO_FILE_UNKNOWN_TYPE,
    AUDIO_FILE_INVALID,    // of a known type, and broken
    AUDIO_FILE_BAD_FORMAT, // the type cannot hold the format or the layout, or we cannot read it
    AUDIO_FILE_FULL,       // more than the type can hold
    AUDIO_FILE_NOT_LAST,   // something lies behind the samples, so they cannot grow
};

// No file with more chunks is read.
#define AUDIO_FILE_CHUNKS 65536u

// The bytes that a file is in. A file that is only read has no `write`.
struct audio_store {
    void *context;
    // How many bytes it read: fewer than `count` only at the end, and less than 0 when it failed.
    ptrdiff_t (*read)(void *context, uint64_t place, void *bytes, size_t count);
    bool (*write)(void *context, uint64_t place, const void *bytes, size_t count);
    // Cuts the file off.
    bool (*cut)(void *context, uint64_t size);
};

// A piece of a file with a name. `place` is that of its contents.
struct audio_chunk {
    uint32_t id;
    uint64_t place;
    uint64_t bytes;
};

// The packets of a file with compressed sound (audio_packets.h). Of the frames that they give, the
// first `priming` and the last `remainder` are not part of the sound, which has `valid` frames.
struct audio_packet_table {
    uint64_t count; // of packets
    // Nothing in MP3 and ADTS files says for certain how many packets there are: `count` is then
    // what the file claims or what its size suggests, and the packets end where the file does.
    bool guessed;
    bool has_valid;
    uint64_t valid;
    uint64_t priming, remainder;
    struct audio_chunk cookie; // what a decoder has to know; its place is 0 when there is none

    uint8_t head[8]; // of the first packet, when each has one

    // Where the tables are: one of numbers in CAF files, four in MPEG-4 files.
    struct audio_chunk sizes, chunks, runs, times;
    uint32_t size;      // of every packet, or 0; in MP3 files without their padding
    uint32_t size_bits; // of an entry of `sizes`
    bool wide_chunks;   // entries with 64 bits
    uint32_t time_rate; // units of `times` in a second
};

struct audio_file {
    struct audio_store store;
    uint64_t size; // of the whole file
    uint32_t type;
    struct audio_description description;
    bool has_layout;
    struct audio_layout layout;
    struct audio_chunk holder; // the chunk that has the samples in it
    struct audio_chunk data;   // the samples, which may begin later and end earlier
    uint64_t first_chunk;      // where the first one begins
    uint64_t end;              // behind the last chunk
    uint64_t frame_count_at;   // where the count of frames is written, or 0
    bool changed;              // the sizes in the file are not yet those here
    bool fresh;                // made by audio_file_create
    bool touched;              // samples were written
    struct audio_packet_table packets;
    struct audio_chunk tags; // where an MPEG-4 or MP3 file has its texts
};

// Finds out what a file of `size` bytes is, and where its samples are.
enum audio_file_error audio_file_open(struct audio_file *file, struct audio_store store,
                                      uint64_t size);

// Begins a file without samples in an empty store. `layout` may be NULL.
enum audio_file_error audio_file_create(struct audio_file *file, struct audio_store store,
                                        uint32_t type, const struct audio_description *description,
                                        const struct audio_layout *layout);

// Reads or writes samples; `place` counts bytes from the first one. Reading returns in `done` how
// many there were before the end. Writing makes the file longer where it has to, and may not leave
// a hole.
enum audio_file_error audio_file_read(const struct audio_file *file, uint64_t place, void *bytes,
                                      size_t count, size_t *done);
enum audio_file_error audio_file_write(struct audio_file *file, uint64_t place, const void *bytes,
                                       size_t count);

// Adds a chunk behind everything else. Samples cannot be added after that.
enum audio_file_error audio_file_add_chunk(struct audio_file *file, uint32_t id, const void *bytes,
                                           size_t count);

// Writes the sizes into the file, which is then whole, and cuts off what was behind the last
// chunk and could not be read, so that it is not taken for one now. Until then a reader finds the
// samples up to the end of the file.
enum audio_file_error audio_file_finish(struct audio_file *file);

// Goes through the chunks: `chunk` is the one before, or {0} for the first. False behind the last.
bool audio_file_next_chunk(const struct audio_file *file, struct audio_chunk *chunk);

#endif
