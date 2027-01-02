// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// Which loudspeaker each channel is for, and how sound made for one set of loudspeakers is played
// on another.

#ifndef AUDIO_LAYOUT_H
#define AUDIO_LAYOUT_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

// The labels of CoreAudioTypes that a tag, a bitmap or a rule here needs, with the numbers of
// Apple's Core Audio Format Specification. Others are kept as they are.
enum {
    AUDIO_LABEL_UNUSED = 0,
    AUDIO_LABEL_LEFT = 1,
    AUDIO_LABEL_RIGHT = 2,
    AUDIO_LABEL_CENTER = 3,
    AUDIO_LABEL_LFE = 4,
    AUDIO_LABEL_LEFT_SURROUND = 5,
    AUDIO_LABEL_RIGHT_SURROUND = 6,
    AUDIO_LABEL_LEFT_CENTER = 7,
    AUDIO_LABEL_RIGHT_CENTER = 8,
    AUDIO_LABEL_CENTER_SURROUND = 9,
    AUDIO_LABEL_LEFT_DIRECT = 10, // surround direct: at the side
    AUDIO_LABEL_RIGHT_DIRECT = 11,
    AUDIO_LABEL_TOP_CENTER = 12,
    AUDIO_LABEL_TOP_FRONT_LEFT = 13,
    AUDIO_LABEL_TOP_FRONT_CENTER = 14,
    AUDIO_LABEL_TOP_FRONT_RIGHT = 15,
    AUDIO_LABEL_TOP_BACK_LEFT = 16,
    AUDIO_LABEL_TOP_BACK_CENTER = 17,
    AUDIO_LABEL_TOP_BACK_RIGHT = 18,
    AUDIO_LABEL_REAR_LEFT = 33,
    AUDIO_LABEL_REAR_RIGHT = 34,
    AUDIO_LABEL_LEFT_WIDE = 35,
    AUDIO_LABEL_RIGHT_WIDE = 36,
    AUDIO_LABEL_LFE2 = 37,
    AUDIO_LABEL_LEFT_TOTAL = 38,
    AUDIO_LABEL_RIGHT_TOTAL = 39,
    AUDIO_LABEL_HEARING_IMPAIRED = 40,
    AUDIO_LABEL_NARRATION = 41,
    AUDIO_LABEL_MONO = 42,
    AUDIO_LABEL_CENTER_DIRECT = 44,
    AUDIO_LABEL_HAPTIC = 45,
    AUDIO_LABEL_USE_COORDINATES = 100,
    AUDIO_LABEL_AMBISONIC_W = 200,
    AUDIO_LABEL_AMBISONIC_X = 201,
    AUDIO_LABEL_AMBISONIC_Y = 202,
    AUDIO_LABEL_AMBISONIC_Z = 203,
    AUDIO_LABEL_MID = 204,
    AUDIO_LABEL_SIDE = 205,
    AUDIO_LABEL_X = 206,
    AUDIO_LABEL_Y = 207,
    AUDIO_LABEL_HEADPHONES_LEFT = 301,
    AUDIO_LABEL_HEADPHONES_RIGHT = 302,
};
#define AUDIO_LABEL_UNKNOWN 0xffffffffu

// A tag is a number in the high half and the count of its channels in the low one.
#define AUDIO_TAG(number, channels) ((uint32_t)(number) << 16 | (uint32_t)(channels))
#define AUDIO_TAG_USE_DESCRIPTIONS AUDIO_TAG(0, 0)
#define AUDIO_TAG_USE_BITMAP AUDIO_TAG(1, 0)
#define AUDIO_TAG_MONO AUDIO_TAG(100, 1)
#define AUDIO_TAG_STEREO AUDIO_TAG(101, 2)
// These two take any count of channels: "in order", and "nothing is known".
#define AUDIO_TAG_DISCRETE 147u
#define AUDIO_TAG_UNKNOWN 0xffffu

#define AUDIO_LAYOUT_CHANNELS 64u

struct audio_layout {
    uint32_t channels;
    // The channels have a place in a row and no other meaning; `labels` is not used. Only such a
    // layout has more than AUDIO_LAYOUT_CHANNELS, up to AUDIO_MAX_CHANNELS.
    bool discrete;
    uint32_t labels[AUDIO_LAYOUT_CHANNELS];
};

// Each false when it is not a layout, or one that is not known here. `layout` is then unchanged.
// A bitmap has the bit label - 1 for each of the labels 1 to 18, and its channels are in the order
// of the bits. In a list no label comes twice, except UNUSED and UNKNOWN.
bool audio_layout_from_tag(struct audio_layout *layout, uint32_t tag);
bool audio_layout_from_bitmap(struct audio_layout *layout, uint32_t bitmap);
bool audio_layout_from_labels(struct audio_layout *layout, const uint32_t *labels, uint32_t count);

// What a stream has that says nothing: mono, stereo, or channels in a row. False without channels
// or with too many.
bool audio_layout_from_count(struct audio_layout *layout, uint32_t channels);

// The lowest tag with the same channels in the same order, or AUDIO_TAG_USE_DESCRIPTIONS.
uint32_t audio_layout_tag(const struct audio_layout *layout);

// How much of each channel of `from` (the columns) goes to each channel of `to` (the rows). A
// channel that `to` has too goes there alone. Others are folded as ITU-R BS.775 does: power stays
// the same where one channel becomes two, surround comes 3 dB down to the front, and low-frequency
// effects are left out. False, with `matrix` undefined, when a channel has no rule.
bool audio_layout_matrix(const struct audio_layout *from, const struct audio_layout *to,
                         float *matrix);

// Turns the whole matrix down, if need be, until no sum of full-scale channels is above full scale.
void audio_matrix_normalise(float *matrix, uint32_t rows, uint32_t columns);

// Frames of `columns` channels to frames of `rows`. The two do not overlap.
void audio_matrix_apply(const float *matrix, const float *source, uint32_t columns, float *to,
                        uint32_t rows, size_t frames);

#endif
