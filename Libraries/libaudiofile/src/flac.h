// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

#ifndef AUDIO_FILE_FLAC_H
#define AUDIO_FILE_FLAC_H

#include "audio_flac.h"

// The header of a block.
struct flac_head {
    bool counts_frames;
    uint64_t number;
    uint32_t frames;
    uint32_t channels; // as the block codes them: 8 to 10 are two that share
    size_t bytes;      // of the header
};
enum audio_flac_result flac_read_head(const struct audio_flac_info *info, const uint8_t *bytes,
                                      size_t count, struct flac_head *head);

#endif
