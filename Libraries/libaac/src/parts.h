// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2026 The GRAPHYX Authors

#ifndef AAC_PARTS_H
#define AAC_PARTS_H

#include "audio_aac.h"
#include "audio_bits.h"

enum {
    LINES = 1024, // of the spectrum
    SHORT_LINES = 128,
    WINDOWS = 8,
    BANDS = 51,       // at most, in a long window
    SHORT_BANDS = 15, // at most, in a short one
    CELLS = WINDOWS * 16,

    BOOKS = 12, // the first one is that of the scales
    BOOK_BITS = 9,
    BOOK_CELLS = 7898, // what all of them need
    LONG_TURN = 512,   // points of the two transforms
    SHORT_TURN = 64,
};

// Books that are not books but say what a band is.
enum { SILENT = 0, LAST_BOOK = 11, UNUSED = 12, NOISE = 13, OPPOSED = 14, IN_PHASE = 15 };

enum { ONLY_LONG, LONG_START, EIGHT_SHORT, LONG_STOP };

// How one channel of a packet is divided: windows in groups, and bands in each.
struct shape {
    uint32_t sequence;
    uint32_t curve; // of the window: a sine or Kaiser's
    uint32_t bands; // that are in the packet
    uint32_t groups;
    uint8_t windows[WINDOWS]; // of each group
    uint32_t window_count;
    const uint16_t *ends;
    uint32_t all_bands;
};

struct filter {
    uint32_t length, order;
    bool down;
    float turns[20];
};

struct part { // one channel
    struct shape shape;
    uint8_t books[CELLS]; // of band b in group g, at g * 16 + b, or b when there is one group
    float scales[CELLS];
    int32_t values[LINES];
    uint32_t filter_count[WINDOWS];
    struct filter filters[WINDOWS][3];
};

static inline uint32_t cell(uint32_t group, uint32_t band)
{
    return group * 16 + band;
}

struct turn { // a transform
    uint32_t points;
    const float *cosines, *sines; // of the whole circle in `points` steps
    const float *first_cosines, *first_sines;
};

struct channel {
    float before[LINES]; // what the last packet adds to the next one
    uint32_t curve;      // of the last packet
    uint32_t sequence, next_curve;
    float spectrum[LINES];
};

struct audio_aac {
    struct audio_aac_info info;
    const struct rate *rate;
    uint32_t random;
    uint16_t book_at[BOOKS];
    uint32_t cells[BOOK_CELLS];
    float powers[256];
    float long_windows[2][LINES], short_windows[2][SHORT_LINES]; // the rising halves
    float long_turns[4 * LONG_TURN], short_turns[4 * SHORT_TURN];
    struct turn long_turn, short_turn;
    struct part parts[2];
    float spare[2][LINES];
    _Alignas(16) float work[6][LINES];
    struct channel channels[];
};

// spectrum.c
void aac_make_books(struct audio_aac *aac);
// Everything of one channel but for its place in the packet. `shape` is known when two channels
// have the same one.
bool aac_read_part(struct audio_aac *aac, struct bits *b, struct part *part, bool shape_known);
bool aac_read_shape(const struct audio_aac *aac, struct bits *b, struct shape *shape);
// A difference of scales: -60 to 60, or 61 when there is no such code.
int32_t aac_read_step(const struct audio_aac *aac, struct bits *b);
// The lines without what joins two channels.
void aac_scale(struct audio_aac *aac, const struct part *part, float *lines);
void aac_shape_noise(const struct audio_aac *aac, const struct part *part, float *lines);

// window.c
void aac_make_windows(struct audio_aac *aac);
// From lines to `LINES` samples, a step of `stride` apart.
void aac_to_sound(struct audio_aac *aac, struct channel *channel, float *samples, uint32_t stride);

#endif
