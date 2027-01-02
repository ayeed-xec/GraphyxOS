// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

#include "audio_layout.h"

#include <math.h>
#include <string.h>

#include "audio_format.h"

// Apple's abbreviations, as its format specification orders the channels of each tag with them.
enum {
    L = AUDIO_LABEL_LEFT,
    R = AUDIO_LABEL_RIGHT,
    C = AUDIO_LABEL_CENTER,
    LFE = AUDIO_LABEL_LFE,
    LFE2 = AUDIO_LABEL_LFE2,
    Ls = AUDIO_LABEL_LEFT_SURROUND,
    Rs = AUDIO_LABEL_RIGHT_SURROUND,
    Lc = AUDIO_LABEL_LEFT_CENTER,
    Rc = AUDIO_LABEL_RIGHT_CENTER,
    Cs = AUDIO_LABEL_CENTER_SURROUND,
    Lsd = AUDIO_LABEL_LEFT_DIRECT,
    Rsd = AUDIO_LABEL_RIGHT_DIRECT,
    Csd = AUDIO_LABEL_CENTER_DIRECT,
    Ts = AUDIO_LABEL_TOP_CENTER,
    Vhl = AUDIO_LABEL_TOP_FRONT_LEFT,
    Vhc = AUDIO_LABEL_TOP_FRONT_CENTER,
    Vhr = AUDIO_LABEL_TOP_FRONT_RIGHT,
    Tbl = AUDIO_LABEL_TOP_BACK_LEFT,
    Tbc = AUDIO_LABEL_TOP_BACK_CENTER,
    Tbr = AUDIO_LABEL_TOP_BACK_RIGHT,
    Rls = AUDIO_LABEL_REAR_LEFT,
    Rrs = AUDIO_LABEL_REAR_RIGHT,
    Lw = AUDIO_LABEL_LEFT_WIDE,
    Rw = AUDIO_LABEL_RIGHT_WIDE,
    Lt = AUDIO_LABEL_LEFT_TOTAL,
    Rt = AUDIO_LABEL_RIGHT_TOTAL,
    HI = AUDIO_LABEL_HEARING_IMPAIRED,
    VI = AUDIO_LABEL_NARRATION,
    M = AUDIO_LABEL_MONO,
    Hl = AUDIO_LABEL_HEADPHONES_LEFT,
    Hr = AUDIO_LABEL_HEADPHONES_RIGHT,
    Mid = AUDIO_LABEL_MID,
    Side = AUDIO_LABEL_SIDE,
};

struct tag_entry {
    uint16_t number;
    uint16_t channels;
    uint16_t labels[21];
};

// Tags 100 to 146, whose numbers Apple's Core Audio Format Specification gives. Later tags have
// published names but no published numbers; they are added when probe R540 has printed them.
static const struct tag_entry tags[] = {
    {100, 1, {M}},
    {101, 2, {L, R}},
    {102, 2, {L, R}}, // for headphones
    {103, 2, {Lt, Rt}},
    {104, 2, {Mid, Side}},
    {105, 2, {AUDIO_LABEL_X, AUDIO_LABEL_Y}},
    {106, 2, {L, R}}, // binaural
    {107,
     4,
     {AUDIO_LABEL_AMBISONIC_W, AUDIO_LABEL_AMBISONIC_X, AUDIO_LABEL_AMBISONIC_Y,
      AUDIO_LABEL_AMBISONIC_Z}},
    {108, 4, {L, R, Ls, Rs}},
    {109, 5, {L, R, Ls, Rs, C}},
    {110, 6, {L, R, Ls, Rs, C, Cs}},
    {111, 8, {L, R, Ls, Rs, C, Cs, Lw, Rw}},
    {112, 8, {L, R, Ls, Rs, Vhl, Vhr, Tbl, Tbr}},
    {113, 3, {L, R, C}},
    {114, 3, {C, L, R}},
    {115, 4, {L, R, C, Cs}},
    {116, 4, {C, L, R, Cs}},
    {117, 5, {L, R, C, Ls, Rs}},
    {118, 5, {L, R, Ls, Rs, C}},
    {119, 5, {L, C, R, Ls, Rs}},
    {120, 5, {C, L, R, Ls, Rs}},
    {121, 6, {L, R, C, LFE, Ls, Rs}},
    {122, 6, {L, R, Ls, Rs, C, LFE}},
    {123, 6, {L, C, R, Ls, Rs, LFE}},
    {124, 6, {C, L, R, Ls, Rs, LFE}},
    {125, 7, {L, R, C, LFE, Ls, Rs, Cs}},
    {126, 8, {L, R, C, LFE, Ls, Rs, Lc, Rc}},
    {127, 8, {C, Lc, Rc, L, R, Ls, Rs, LFE}},
    {128, 8, {L, R, C, LFE, Ls, Rs, Rls, Rrs}},
    {129, 8, {L, R, Ls, Rs, C, LFE, Lc, Rc}},
    {130, 8, {L, R, C, LFE, Ls, Rs, Lt, Rt}},
    {131, 3, {L, R, Cs}},
    {132, 4, {L, R, Ls, Rs}},
    {133, 3, {L, R, LFE}},
    {134, 4, {L, R, LFE, Cs}},
    {135, 5, {L, R, LFE, Ls, Rs}},
    {136, 4, {L, R, C, LFE}},
    {137, 5, {L, R, C, LFE, Cs}},
    {138, 5, {L, R, Ls, Rs, LFE}},
    {139, 6, {L, R, Ls, Rs, C, Cs}},
    {140, 7, {L, R, Ls, Rs, C, Rls, Rrs}},
    {141, 6, {C, L, R, Ls, Rs, Cs}},
    {142, 7, {C, L, R, Ls, Rs, Cs, LFE}},
    {143, 7, {C, L, R, Ls, Rs, Rls, Rrs}},
    {144, 8, {C, L, R, Ls, Rs, Rls, Rrs, Cs}},
    {145, 16, {L, R, C, Vhc, Lsd, Rsd, Ls, Rs, Vhl, Vhr, Lw, Rw, Csd, Cs, LFE, LFE2}},
    {146, 21, {L,   R,    C,   Vhc, Lsd, Rsd, Ls,
               Rs,  Vhl,  Vhr, Lw,  Rw,  Csd, Cs,
               LFE, LFE2, Lc,  Rc,  HI,  VI,  AUDIO_LABEL_HAPTIC}},
};

static bool discrete(struct audio_layout *layout, uint32_t channels)
{
    if (channels == 0 || channels > AUDIO_MAX_CHANNELS) {
        return false;
    }
    *layout = (struct audio_layout){.channels = channels, .discrete = true};
    return true;
}

bool audio_layout_from_tag(struct audio_layout *layout, uint32_t tag)
{
    const uint32_t number = tag >> 16;
    const uint32_t channels = tag & 0xffff;
    if (number == AUDIO_TAG_DISCRETE || number == AUDIO_TAG_UNKNOWN) {
        return discrete(layout, channels);
    }
    if (number < tags[0].number || number - tags[0].number >= sizeof tags / sizeof tags[0]) {
        return false;
    }
    const struct tag_entry *entry = &tags[number - tags[0].number];
    if (entry->channels != channels) {
        return false;
    }
    *layout = (struct audio_layout){.channels = channels};
    for (uint32_t i = 0; i < channels; i++) {
        layout->labels[i] = entry->labels[i];
    }
    return true;
}

bool audio_layout_from_bitmap(struct audio_layout *layout, uint32_t bitmap)
{
    if (bitmap == 0 || bitmap >> AUDIO_LABEL_TOP_BACK_RIGHT != 0) {
        return false;
    }
    *layout = (struct audio_layout){0};
    for (uint32_t bit = 0; bit < AUDIO_LABEL_TOP_BACK_RIGHT; bit++) {
        if (bitmap >> bit & 1) {
            layout->labels[layout->channels++] = bit + 1;
        }
    }
    return true;
}

// The row of a label, or the count of channels.
static uint32_t find(const struct audio_layout *layout, uint32_t label)
{
    uint32_t i = 0;
    while (i < layout->channels && layout->labels[i] != label) {
        i++;
    }
    return i;
}

static bool has(const struct audio_layout *layout, uint32_t label)
{
    return find(layout, label) < layout->channels;
}

bool audio_layout_from_labels(struct audio_layout *layout, const uint32_t *labels, uint32_t count)
{
    if (count == 0 || count > AUDIO_LAYOUT_CHANNELS) {
        return false;
    }
    struct audio_layout made = {0};
    for (uint32_t i = 0; i < count; i++) {
        const bool meaning = labels[i] != AUDIO_LABEL_UNUSED && labels[i] != AUDIO_LABEL_UNKNOWN;
        if (meaning && has(&made, labels[i])) {
            return false;
        }
        made.labels[made.channels++] = labels[i];
    }
    *layout = made;
    return true;
}

bool audio_layout_from_count(struct audio_layout *layout, uint32_t channels)
{
    return channels == 1   ? audio_layout_from_tag(layout, AUDIO_TAG_MONO)
           : channels == 2 ? audio_layout_from_tag(layout, AUDIO_TAG_STEREO)
                           : discrete(layout, channels);
}

uint32_t audio_layout_tag(const struct audio_layout *layout)
{
    if (layout->discrete) {
        return AUDIO_TAG(AUDIO_TAG_DISCRETE, layout->channels);
    }
    for (size_t i = 0; i < sizeof tags / sizeof tags[0]; i++) {
        uint32_t same = 0;
        while (same < tags[i].channels && same < layout->channels &&
               tags[i].labels[same] == layout->labels[same]) {
            same++;
        }
        if (same == tags[i].channels && same == layout->channels) {
            return AUDIO_TAG(tags[i].number, same);
        }
    }
    return AUDIO_TAG_USE_DESCRIPTIONS;
}

#define HALF_POWER 0.70710678f

struct part {
    uint16_t label;
    float gain;
};

// A rule holds when the layout has all of its parts. The rules of a label are tried in this order.
// One that is `through` always holds, and its parts are folded in their turn: those lead from the
// top, the back and the sides to the front and end there, so they never come round.
struct rule {
    uint16_t label;
    bool through;
    struct part parts[2];
};

static const struct rule rules[] = {
    {M, false, {{C, 1}}},
    {M, false, {{L, 1}, {R, 1}}}, // as loud on each side as it was: R548 asks macOS
    {M, false, {{Hl, 1}, {Hr, 1}}},
    {C, false, {{M, 1}}},
    {C, true, {{L, HALF_POWER}, {R, HALF_POWER}}},
    {L, false, {{Hl, 1}}},
    {L, false, {{M, HALF_POWER}}},
    {L, false, {{C, HALF_POWER}}},
    {L, false, {{Mid, 0.5f}, {Side, 0.5f}}},
    {R, false, {{Hr, 1}}},
    {R, false, {{M, HALF_POWER}}},
    {R, false, {{C, HALF_POWER}}},
    {R, false, {{Mid, 0.5f}, {Side, -0.5f}}},
    {Hl, true, {{L, 1}}},
    {Hr, true, {{R, 1}}},
    {Lt, true, {{L, 1}}},
    {Rt, true, {{R, 1}}},
    {AUDIO_LABEL_X, true, {{L, 1}}},
    {AUDIO_LABEL_Y, true, {{R, 1}}},
    {Mid, true, {{L, 1}, {R, 1}}},
    {Side, true, {{L, 1}, {R, -1}}},
    {Lc, false, {{L, HALF_POWER}, {C, HALF_POWER}}},
    {Lc, true, {{L, 1}}},
    {Rc, false, {{R, HALF_POWER}, {C, HALF_POWER}}},
    {Rc, true, {{R, 1}}},
    {Lw, false, {{L, HALF_POWER}, {Ls, HALF_POWER}}},
    {Lw, true, {{L, 1}}},
    {Rw, false, {{R, HALF_POWER}, {Rs, HALF_POWER}}},
    {Rw, true, {{R, 1}}},
    {Ls, false, {{Lsd, 1}}},
    {Ls, false, {{Rls, 1}}},
    {Ls, false, {{Cs, HALF_POWER}}},
    {Ls, true, {{L, HALF_POWER}}},
    {Rs, false, {{Rsd, 1}}},
    {Rs, false, {{Rrs, 1}}},
    {Rs, false, {{Cs, HALF_POWER}}},
    {Rs, true, {{R, HALF_POWER}}},
    {Lsd, true, {{Ls, 1}}},
    {Rsd, true, {{Rs, 1}}},
    {Rls, true, {{Ls, 1}}},
    {Rrs, true, {{Rs, 1}}},
    {Cs, false, {{Csd, 1}}},
    {Cs, false, {{Rls, HALF_POWER}, {Rrs, HALF_POWER}}},
    {Cs, true, {{Ls, HALF_POWER}, {Rs, HALF_POWER}}},
    {Csd, true, {{Cs, 1}}},
    {Vhl, true, {{L, HALF_POWER}}},
    {Vhc, true, {{C, HALF_POWER}}},
    {Vhr, true, {{R, HALF_POWER}}},
    {Tbl, true, {{Ls, HALF_POWER}}},
    {Tbc, true, {{Cs, HALF_POWER}}},
    {Tbr, true, {{Rs, HALF_POWER}}},
    {Ts, true, {{Ls, 0.5f}, {Rs, 0.5f}}},
    {LFE, false, {{LFE2, 1}}},
    {LFE, true, {{0}}}, // left out
    {LFE2, true, {{LFE, 1}}},
    {AUDIO_LABEL_UNUSED, true, {{0}}},
};

static bool holds(const struct rule *rule, const struct audio_layout *to)
{
    return rule->through || (has(to, rule->parts[0].label) &&
                             (rule->parts[1].label == 0 || has(to, rule->parts[1].label)));
}

// Adds `gain` of a channel for `label` to its column.
static bool fold(const struct audio_layout *to, uint32_t label, float gain, float *column,
                 size_t stride)
{
    const uint32_t row = find(to, label);
    if (row < to->channels && label != AUDIO_LABEL_UNUSED && label != AUDIO_LABEL_UNKNOWN) {
        column[row * stride] += gain;
        return true;
    }
    for (size_t i = 0; i < sizeof rules / sizeof rules[0]; i++) {
        if (rules[i].label != label || !holds(&rules[i], to)) {
            continue;
        }
        for (size_t p = 0; p < 2 && rules[i].parts[p].label != 0; p++) {
            const struct part *part = &rules[i].parts[p];
            if (!fold(to, part->label, gain * part->gain, column, stride)) {
                return false;
            }
        }
        return true;
    }
    return false;
}

bool audio_layout_matrix(const struct audio_layout *from, const struct audio_layout *to,
                         float *matrix)
{
    memset(matrix, 0, (size_t)from->channels * to->channels * sizeof *matrix);
    if (from->discrete || to->discrete) {
        for (uint32_t i = 0; i < from->channels && i < to->channels; i++) {
            matrix[(size_t)i * from->channels + i] = 1.0f;
        }
        return true;
    }
    for (uint32_t i = 0; i < from->channels; i++) {
        if (!fold(to, from->labels[i], 1.0f, matrix + i, from->channels)) {
            return false;
        }
    }
    return true;
}

void audio_matrix_normalise(float *matrix, uint32_t rows, uint32_t columns)
{
    float most = 1.0f;
    for (uint32_t r = 0; r < rows; r++) {
        float sum = 0.0f;
        for (uint32_t c = 0; c < columns; c++) {
            sum += fabsf(matrix[(size_t)r * columns + c]);
        }
        most = fmaxf(most, sum);
    }
    for (size_t i = 0; i < (size_t)rows * columns; i++) {
        matrix[i] /= most;
    }
}

// The sums go in the order of the columns, whatever the compiler makes of the loops.
static inline __attribute__((always_inline)) void apply(const float *matrix,
                                                        const float *restrict source,
                                                        uint32_t columns, float *restrict to,
                                                        uint32_t rows, size_t frames)
{
    for (size_t i = 0; i < frames; i++) {
        for (uint32_t r = 0; r < rows; r++) {
            float sum = 0.0f;
            for (uint32_t c = 0; c < columns; c++) {
                sum += source[i * columns + c] * matrix[(size_t)r * columns + c];
            }
            to[i * rows + r] = sum;
        }
    }
}

void audio_matrix_apply(const float *matrix, const float *source, uint32_t columns, float *to,
                        uint32_t rows, size_t frames)
{
    // The pairs that are played most are compiled with their sizes known.
    if (columns == 1 && rows == 2) {
        apply(matrix, source, 1, to, 2, frames);
    }
    else if (columns == 2 && rows == 1) {
        apply(matrix, source, 2, to, 1, frames);
    }
    else if (columns == 2 && rows == 2) {
        apply(matrix, source, 2, to, 2, frames);
    }
    else if (columns == 6 && rows == 2) {
        apply(matrix, source, 6, to, 2, frames);
    }
    else if (columns == 8 && rows == 2) {
        apply(matrix, source, 8, to, 2, frames);
    }
    else {
        apply(matrix, source, columns, to, rows, frames);
    }
}
