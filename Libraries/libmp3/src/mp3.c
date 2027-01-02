// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

#include "audio_mp3.h"

#include <string.h>

#define MINIMP3_IMPLEMENTATION
#define MINIMP3_FLOAT_OUTPUT
#define mp3dec_init audio_mp3_minimp3_init
#define mp3dec_decode_frame audio_mp3_minimp3_decode
#define mp3dec_f32_to_s16 audio_mp3_minimp3_to_s16
#include <minimp3.h>

_Static_assert(sizeof(mp3dec_t) <= sizeof(struct audio_mp3), "room for the state");
_Static_assert(_Alignof(mp3dec_t) <= _Alignof(struct audio_mp3), "the state is aligned");
_Static_assert(AUDIO_MP3_FRAMES * 2 == MINIMP3_MAX_SAMPLES_PER_FRAME, "room for the samples");

#define LEAST 8u    // bytes: a header, and something behind it
#define MOST 65536u // bytes

// In place, from the last frame to the first where the samples become more.
static void change_channels(float *samples, uint32_t frames, uint32_t from, uint32_t to)
{
    if (from == 1 && to == 2) {
        for (uint32_t i = frames; i-- > 0;) {
            samples[2 * i] = samples[2 * i + 1] = samples[i];
        }
    }
    else if (from == 2 && to == 1) {
        for (uint32_t i = 0; i < frames; i++) {
            samples[i] = (samples[2 * i] + samples[2 * i + 1]) * 0.5f;
        }
    }
}

uint32_t audio_mp3_decode(struct audio_mp3 *decoder, const uint8_t *bytes, size_t count,
                          uint32_t channels, float *samples, bool *whole)
{
    mp3dec_t *state = (mp3dec_t *)(void *)decoder->state;
    *whole = false;
    if (count < LEAST || count > MOST || channels < 1 || channels > 2 || !hdr_valid(bytes)) {
        return 0;
    }
    // minimp3 looks for packets itself, and for how long those are that do not say it. Here that is
    // known, so it gets the length, and has nothing to look for. It has room for the packets of
    // layer 3 up to a limit of its own, and trusts this length.
    const int size = (int)count;
    const int padding = hdr_padding(bytes);
    if (HDR_IS_FREE_FORMAT(bytes)) {
        if (size - padding > MAX_FREE_FORMAT_FRAME_SIZE) {
            return 0;
        }
    }
    else if (hdr_frame_bytes(bytes, 0) + padding != size) {
        return 0;
    }
    const uint32_t frames = hdr_frame_samples(bytes);
    if (state->header[0] != 0 && !hdr_compare(state->header, bytes)) {
        memset(state, 0, sizeof *state); // another stream
    }
    memcpy(state->header, bytes, sizeof state->header);
    state->free_format_bytes = HDR_IS_FREE_FORMAT(bytes) ? size - padding : 0;

    mp3dec_frame_info_t info;
    const int done = mp3dec_decode_frame(state, bytes, size, samples, &info);
    if (done != (int)frames) {
        memset(samples, 0, (size_t)frames * channels * sizeof *samples);
        return frames;
    }
    change_channels(samples, frames, (uint32_t)info.channels, channels);
    *whole = true;
    return frames;
}
