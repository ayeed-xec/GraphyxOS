// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// The tags of MP3 files.

#ifndef AUDIO_FILE_ID3_H
#define AUDIO_FILE_ID3_H

#include "audio_text.h"

// How many bytes the ID3v2 tag has that begins at `place`, or 0 when there is none.
uint64_t audio_id3_size(const struct audio_file *file, uint64_t place);

bool audio_id3_next(const struct audio_file *file, struct audio_text *text);

#endif
