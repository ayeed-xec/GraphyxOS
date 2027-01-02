// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// What a sound file says in words: its title, its artist and the like, and marked places in the
// sound with their names.

#ifndef AUDIO_TEXT_H
#define AUDIO_TEXT_H

#include "audio_file.h"

// All text of a file that is read, and all that is written: bytes.
#define AUDIO_TEXT_MOST (16u << 20)
// What a key or a name can have at most, in bytes.
#define AUDIO_NAME_MOST 255u

// How letters are stored.
enum audio_coding {
    AUDIO_CODING_UNKNOWN, // the type of file does not say it
    AUDIO_UTF8,
    AUDIO_LATIN1,
    AUDIO_UTF16, // the first two bytes say which byte of each pair comes first
    AUDIO_UTF16_BIG,
};

// Where one of the functions below is in a file. They begin with one that is all zeros.
struct audio_walk {
    struct audio_chunk chunk;
    uint64_t at; // in the chunk; 0: a new chunk is looked for
    uint32_t left;
    uint32_t total; // bytes of text that were looked at
    uint32_t state;
};

// One text. Its bytes stay in the file, where audio_file_copy gets them.
struct audio_text {
    struct audio_walk walk;
    // What it is, in the words of the information chunk of CAF files ("title", "track number"), or
    // NULL for one that has no such word. Then its own name is in the file, or its code in `code`.
    const char *key;
    uint32_t code;
    uint64_t name_place;
    uint32_t name_bytes;
    uint64_t place;
    uint32_t bytes;
    enum audio_coding coding;
    bool stuffed; // a zero behind a byte of 255 is not part of the text
};

// A marked place. `label` is the `id` of the name that belongs to it.
struct audio_marker {
    struct audio_walk walk;
    double frame;
    uint32_t id;
    uint32_t type; // one of CAF files, or 0
    uint32_t channel;
    uint32_t label;
};

struct audio_label {
    struct audio_walk walk;
    uint32_t id;
    uint64_t place;
    uint32_t bytes;
    enum audio_coding coding;
};

// The next one of a file, or false behind the last. The names of markers have a walk of their own,
// so that nothing is looked for once for each marker.
bool audio_file_next_text(const struct audio_file *file, struct audio_text *text);
bool audio_file_next_marker(const struct audio_file *file, struct audio_marker *marker);
bool audio_file_next_label(const struct audio_file *file, struct audio_label *label);

// Bytes of the file as they are.
bool audio_file_copy(const struct audio_file *file, uint64_t place, void *bytes, size_t count);

// What is written, in UTF-8.
struct audio_text_item {
    const char *key;
    const char *text;
};
struct audio_marker_item {
    double frame;
    uint32_t id; // not 0, and a different one for each
    uint32_t type;
    const char *name; // may be NULL
};

// Whether this type of file has a place for this key.
bool audio_file_holds_text(uint32_t type, const char *key);

// Replaces all texts, or all markers, by these. They go behind the samples, which cannot be made
// longer after that. AUDIO_FILE_BAD_FORMAT when the type of file has no place for one of them, and
// then nothing was changed.
enum audio_file_error audio_file_set_texts(struct audio_file *file,
                                           const struct audio_text_item *items, size_t count);
enum audio_file_error audio_file_set_markers(struct audio_file *file,
                                             const struct audio_marker_item *items, size_t count);

#endif
