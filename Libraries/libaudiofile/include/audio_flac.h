// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// FLAC, decoded as RFC 9639 describes it.

#ifndef AUDIO_FLAC_H
#define AUDIO_FLAC_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "audio_file.h"

#define AUDIO_FLAC_CHANNELS 8u
#define AUDIO_ID_FLAC AUDIO_FILE_FLAC

// The STREAMINFO block.
struct audio_flac_info {
    uint32_t least_block; // frames in a block
    uint32_t most_block;
    uint32_t most_bytes; // of a block, 0 when it is not known
    uint32_t rate;
    uint32_t channels;
    uint32_t bits;
    uint64_t frames; // in the file, 0 when it is not known
    uint8_t md5[16]; // of all samples, zeros when it is not known
};
#define AUDIO_FLAC_INFO 34u
// False when the numbers are not possible.
bool audio_flac_read_info(const uint8_t bytes[AUDIO_FLAC_INFO], struct audio_flac_info *info);

enum audio_flac_result {
    AUDIO_FLAC_OK,
    AUDIO_FLAC_DAMAGED,
    AUDIO_FLAC_SHORT, // the bytes end before the block does
};

// What one block, as it is in a file, says about itself.
struct audio_flac_block {
    bool counts_frames; // whether `number` is that of its first frame, or of the block
    uint64_t number;
    uint32_t frames;
    size_t bytes;
};

// Decodes one block of a stream with this info. `samples` has room for info->most_block frames of
// info->channels, and gets them side by side, each as an integer of info->bits. `work` has room
// for audio_flac_work(info) numbers.
size_t audio_flac_work(const struct audio_flac_info *info);
enum audio_flac_result audio_flac_decode(const struct audio_flac_info *info, const uint8_t *bytes,
                                         size_t count, int32_t *work, int32_t *samples,
                                         struct audio_flac_block *block);

// Reads a file from the beginning to the end, or from any frame on.
struct audio_flac;

// Memory comes from the caller, aligned to 64 bytes. The file has to stay where it is.
size_t audio_flac_size(const struct audio_file *file);
struct audio_flac *audio_flac_init(void *memory, const struct audio_file *file);

// The next frames, with the channels side by side. None at the end of the file. What was damaged
// is silence of the length that is missing, if the file shows how much that is.
struct audio_flac_part {
    const int32_t *samples;
    uint32_t frames;
    uint64_t first;
    bool damaged;
};
enum audio_file_error audio_flac_next(struct audio_flac *flac, struct audio_flac_part *part);

// The next part begins with this frame, or is the end of the file.
enum audio_file_error audio_flac_seek(struct audio_flac *flac, uint64_t frame);

#endif
