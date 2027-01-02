// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// The channel layouts of libaudiocore against the orders that Apple's Core Audio Format
// Specification lists, the matrices against ITU-R BS.775, and the loop against the plain sums.

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "audio_format.h"
#include "audio_layout.h"

static unsigned long checks, failures;

#define CHECK(condition, ...)                                                                      \
    do {                                                                                           \
        checks++;                                                                                  \
        if (!(condition)) {                                                                        \
            failures++;                                                                            \
            if (failures <= 20) {                                                                  \
                printf("line %d: ", __LINE__);                                                     \
                printf(__VA_ARGS__);                                                               \
                printf("\n");                                                                      \
            }                                                                                      \
        }                                                                                          \
    } while (0)

// The specification's abbreviations and the numbers of their labels.
static const struct {
    const char *name;
    uint32_t label;
} names[] = {
    {"L", 1},       {"R", 2},     {"C", 3},     {"LFE", 4},  {"LFE1", 4}, {"Ls", 5},
    {"Rs", 6},      {"Lc", 7},    {"Rc", 8},    {"Cs", 9},   {"Lsd", 10}, {"Rsd", 11},
    {"Ts", 12},     {"Vhl", 13},  {"Vhc", 14},  {"Vhr", 15}, {"Tbl", 16}, {"Tbc", 17},
    {"Tbr", 18},    {"Rls", 33},  {"Rrs", 34},  {"Lw", 35},  {"Rw", 36},  {"LFE2", 37},
    {"Lt", 38},     {"Rt", 39},   {"HI", 40},   {"VI", 41},  {"M", 42},   {"Csd", 44},
    {"Haptic", 45}, {"W", 200},   {"X", 201},   {"Y", 202},  {"Z", 203},  {"Mid", 204},
    {"Side", 205},  {"XyX", 206}, {"XyY", 207}, {"Hl", 301}, {"Hr", 302}, {"Unused", 0},
    {"At", 100},
};

static uint32_t parse(const char *text, uint32_t *labels)
{
    char copy[128];
    snprintf(copy, sizeof copy, "%s", text);
    uint32_t count = 0;
    for (char *word = strtok(copy, " "); word != NULL; word = strtok(NULL, " ")) {
        size_t i = 0;
        while (strcmp(names[i].name, word) != 0) {
            if (++i == sizeof names / sizeof names[0]) {
                printf("no label %s\n", word);
                abort();
            }
        }
        labels[count++] = names[i].label;
    }
    return count;
}

static struct audio_layout made(const char *text)
{
    uint32_t labels[AUDIO_LAYOUT_CHANNELS];
    struct audio_layout layout = {0};
    const uint32_t count = parse(text, labels);
    CHECK(audio_layout_from_labels(&layout, labels, count), "%s", text);
    return layout;
}

static const char *const orders[] = {
    "M",
    "L R",
    "L R",
    "Lt Rt",
    "Mid Side",
    "XyX XyY",
    "L R",
    "W X Y Z",
    "L R Ls Rs",
    "L R Ls Rs C",
    "L R Ls Rs C Cs",
    "L R Ls Rs C Cs Lw Rw",
    "L R Ls Rs Vhl Vhr Tbl Tbr",
    "L R C",
    "C L R",
    "L R C Cs",
    "C L R Cs",
    "L R C Ls Rs",
    "L R Ls Rs C",
    "L C R Ls Rs",
    "C L R Ls Rs",
    "L R C LFE Ls Rs",
    "L R Ls Rs C LFE",
    "L C R Ls Rs LFE",
    "C L R Ls Rs LFE",
    "L R C LFE Ls Rs Cs",
    "L R C LFE Ls Rs Lc Rc",
    "C Lc Rc L R Ls Rs LFE",
    "L R C LFE Ls Rs Rls Rrs",
    "L R Ls Rs C LFE Lc Rc",
    "L R C LFE Ls Rs Lt Rt",
    "L R Cs",
    "L R Ls Rs",
    "L R LFE",
    "L R LFE Cs",
    "L R LFE Ls Rs",
    "L R C LFE",
    "L R C LFE Cs",
    "L R Ls Rs LFE",
    "L R Ls Rs C Cs",
    "L R Ls Rs C Rls Rrs",
    "C L R Ls Rs Cs",
    "C L R Ls Rs Cs LFE",
    "C L R Ls Rs Rls Rrs",
    "C L R Ls Rs Rls Rrs Cs",
    "L R C Vhc Lsd Rsd Ls Rs Vhl Vhr Lw Rw Csd Cs LFE1 LFE2",
    "L R C Vhc Lsd Rsd Ls Rs Vhl Vhr Lw Rw Csd Cs LFE1 LFE2 Lc Rc HI VI Haptic",
};

static void check_tags(void)
{
    enum { FIRST = 100, COUNT = sizeof orders / sizeof orders[0] };
    _Static_assert(FIRST + COUNT == 147, "tags 100 to 146");
    for (uint32_t i = 0; i < COUNT; i++) {
        uint32_t labels[AUDIO_LAYOUT_CHANNELS];
        const uint32_t count = parse(orders[i], labels);
        struct audio_layout layout;
        const uint32_t tag = AUDIO_TAG(FIRST + i, count);
        CHECK(audio_layout_from_tag(&layout, tag) && !layout.discrete && layout.channels == count &&
                  memcmp(layout.labels, labels, count * sizeof *labels) == 0,
              "tag %u", FIRST + i);
        CHECK(!audio_layout_from_tag(&layout, tag + 1) && !audio_layout_from_tag(&layout, tag - 1),
              "tag %u with another count", FIRST + i);
        const uint32_t found = audio_layout_tag(&layout);
        struct audio_layout again;
        CHECK(found <= tag && audio_layout_from_tag(&again, found) &&
                  memcmp(&again, &layout, sizeof layout) == 0,
              "tag %u comes back as %#x", FIRST + i, found);
    }
    struct audio_layout layout = made("L R");
    const struct audio_layout before = layout;
    static const uint32_t wrong[] = {0,          1u << 16,      99u << 16 | 1,     148u << 16 | 7,
                                     147u << 16, 0xffffu << 16, 147u << 16 | 1025, 0xffffffff};
    for (size_t i = 0; i < sizeof wrong / sizeof *wrong; i++) {
        CHECK(!audio_layout_from_tag(&layout, wrong[i]) &&
                  memcmp(&layout, &before, sizeof layout) == 0,
              "tag %#x", wrong[i]);
    }
    CHECK(audio_layout_from_tag(&layout, 147u << 16 | 1024) && layout.discrete &&
              layout.channels == 1024 && audio_layout_tag(&layout) == (147u << 16 | 1024),
          "channels in order");
}

static void check_makers(void)
{
    struct audio_layout layout;
    struct audio_layout want = made("L R C LFE Lsd Rsd");
    CHECK(audio_layout_from_bitmap(&layout, 0x60f) && memcmp(&layout, &want, sizeof want) == 0,
          "a bitmap");
    CHECK(audio_layout_from_bitmap(&layout, 0x3ffff) && layout.channels == 18 &&
              layout.labels[17] == AUDIO_LABEL_TOP_BACK_RIGHT,
          "all bits");
    CHECK(audio_layout_tag(&layout) == AUDIO_TAG_USE_DESCRIPTIONS, "no tag for these");
    CHECK(!audio_layout_from_bitmap(&layout, 0) && !audio_layout_from_bitmap(&layout, 0x40000),
          "no bits, and one that is not known");

    uint32_t labels[AUDIO_LAYOUT_CHANNELS + 1] = {1, 2, 1};
    CHECK(!audio_layout_from_labels(&layout, labels, 3), "left twice");
    CHECK(!audio_layout_from_labels(&layout, labels, 0), "nothing");
    memset(labels, 0xff, sizeof labels);
    CHECK(audio_layout_from_labels(&layout, labels, AUDIO_LAYOUT_CHANNELS), "64 unknown ones");
    CHECK(!audio_layout_from_labels(&layout, labels, AUDIO_LAYOUT_CHANNELS + 1), "65");

    CHECK(audio_layout_from_count(&layout, 1) && audio_layout_tag(&layout) == AUDIO_TAG_MONO, "1");
    CHECK(audio_layout_from_count(&layout, 2) && audio_layout_tag(&layout) == AUDIO_TAG_STEREO,
          "2");
    CHECK(audio_layout_from_count(&layout, 6) && layout.discrete && layout.channels == 6, "6");
    CHECK(!audio_layout_from_count(&layout, 0) && !audio_layout_from_count(&layout, 1025), "none");
}

#define P 0.70710678f

static void check_matrix(void)
{
    static const struct {
        const char *from;
        const char *to;
        float matrix[32]; // row after row
    } cases[] = {
        // BS.775, from 3/2 to fewer loudspeakers, and without low-frequency effects.
        {"L R C LFE Ls Rs", "L R", {1, 0, P, 0, P, 0, 0, 1, P, 0, 0, P}},
        {"L R C Ls Rs", "M", {P, P, 1, .5f, .5f}},
        {"L R C Ls Rs", "L R C", {1, 0, 0, P, 0, 0, 1, 0, 0, P, 0, 0, 1, 0, 0}},
        {"L R C Ls Rs", "L R Cs", {1, 0, P, 0, 0, 0, 1, P, 0, 0, 0, 0, 0, P, P}},
        {"L R C Cs", "L R", {1, 0, P, .5f, 0, 1, P, .5f}},
        {"L R", "M", {P, P}},
        // To more: a channel keeps to its own loudspeaker, and one behind becomes two.
        {"M", "L R", {1, 1}},
        {"M", "L R C LFE Ls Rs", {0, 0, 1, 0, 0, 0}},
        {"L R", "L R C LFE", {1, 0, 0, 1, 0, 0, 0, 0}},
        {"L R Cs", "L R Ls Rs", {1, 0, 0, 0, 1, 0, 0, 0, P, 0, 0, P}},
        // Names of the same place.
        {"L R Ls Rs", "L R Lsd Rsd", {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1}},
        {"L R Rls Rrs", "L R Ls Rs", {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1}},
        {"L R", "Hl Hr", {1, 0, 0, 1}},
        {"Hl Hr", "L R", {1, 0, 0, 1}},
        {"Lt Rt", "L R", {1, 0, 0, 1}},
        {"XyX XyY", "L R", {1, 0, 0, 1}},
        {"LFE2 L", "L LFE", {0, 1, 1, 0}},
        // Order alone.
        {"C L R", "L R C", {0, 1, 0, 0, 0, 1, 1, 0, 0}},
        // Middle and side, there and back.
        {"Mid Side", "L R", {1, 1, 1, -1}},
        {"L R", "Mid Side", {.5f, .5f, .5f, -.5f}},
        {"Mid Side", "M", {2 * P, 0}},
        // Between the front and what is beside it.
        {"Lc Rc", "L R C", {P, 0, 0, P, P, P}},
        {"Lc Rc", "L R", {1, 0, 0, 1}},
        {"Lw Rw", "L R Ls Rs", {P, 0, 0, P, P, 0, 0, P}},
        // From above and from the back, all the way to the front.
        {"Vhl Vhc Vhr", "L R", {P, .5f, 0, 0, .5f, P}},
        {"Tbl Tbc Tbr Ts", "L R", {.5f, P / 2, 0, P / 2, 0, P / 2, .5f, P / 2}},
        {"Rls Lsd Csd", "L R", {P, P, .5f, 0, 0, .5f}},
        {"Unused L", "L Unused", {0, 1, 0, 0}},
    };
    for (size_t i = 0; i < sizeof cases / sizeof *cases; i++) {
        const struct audio_layout from = made(cases[i].from), to = made(cases[i].to);
        float matrix[32];
        bool same = audio_layout_matrix(&from, &to, matrix);
        for (uint32_t k = 0; same && k < from.channels * to.channels; k++) {
            same = fabsf(matrix[k] - cases[i].matrix[k]) < 1e-6f;
        }
        CHECK(same, "%s to %s", cases[i].from, cases[i].to);
    }

    static const char *const refused[][2] = {
        {"W X Y Z", "L R"}, {"L R HI", "L R"}, {"At", "M"},    {"L R", "Lt Rt"},
        {"L R", "Ls Rs"},   {"M", "Ls Rs"},    {"L R", "W X"}, {"Haptic", "L R"},
    };
    for (size_t i = 0; i < sizeof refused / sizeof *refused; i++) {
        const struct audio_layout from = made(refused[i][0]), to = made(refused[i][1]);
        float matrix[32];
        CHECK(!audio_layout_matrix(&from, &to, matrix), "%s to %s has no rule", refused[i][0],
              refused[i][1]);
    }
    const uint32_t unknown = AUDIO_LABEL_UNKNOWN;
    struct audio_layout from;
    float one[1];
    CHECK(audio_layout_from_labels(&from, &unknown, 1) && !audio_layout_matrix(&from, &from, one),
          "an unknown channel is not another unknown one");

    // All tags to stereo and to mono: known or refused, and never more than what was there.
    const struct audio_layout stereo = made("L R"), mono = made("M");
    for (size_t i = 0; i < sizeof orders / sizeof orders[0]; i++) {
        const struct audio_layout any = made(orders[i]);
        const bool refuse = strstr(orders[i], "HI") != NULL || orders[i][0] == 'W';
        float matrix[2 * AUDIO_LAYOUT_CHANNELS];
        CHECK(audio_layout_matrix(&any, &mono, matrix) != refuse, "%s to mono", orders[i]);
        CHECK(audio_layout_matrix(&any, &stereo, matrix) != refuse, "%s to stereo", orders[i]);
        if (refuse) {
            continue;
        }
        audio_matrix_normalise(matrix, 2, any.channels);
        float most = 0;
        for (uint32_t row = 0; row < 2; row++) {
            float sum = 0;
            for (uint32_t c = 0; c < any.channels; c++) {
                sum += fabsf(matrix[row * any.channels + c]);
            }
            most = fmaxf(most, sum);
        }
        CHECK(most <= 1.000001f && (most > 0.99999f), "%s: %f", orders[i], (double)most);
    }

    struct audio_layout row3, row2;
    float matrix[6];
    CHECK(audio_layout_from_tag(&row3, 147u << 16 | 3) &&
              audio_layout_from_tag(&row2, 147u << 16 | 2) &&
              audio_layout_matrix(&row3, &row2, matrix) &&
              memcmp(matrix, (float[]){1, 0, 0, 0, 1, 0}, sizeof matrix) == 0,
          "channels in a row, the third left out");
}

static void check_apply(void)
{
    enum { FRAMES = 67, MOST = 9 };
    static float matrix[MOST * MOST], source[FRAMES * MOST];
    for (size_t i = 0; i < MOST * MOST; i++) {
        matrix[i] = (float)((int)(i * 7919 % 2000) - 1000) / 777.0f;
    }
    for (size_t i = 0; i < FRAMES * MOST; i++) {
        source[i] = (float)((int)(i * 104729 % 20011) - 10000) / 9999.0f;
    }
    for (uint32_t columns = 1; columns <= MOST; columns++) {
        for (uint32_t rows = 1; rows <= MOST; rows++) {
            float *to = malloc(FRAMES * rows * sizeof *to);
            float *in = malloc(FRAMES * columns * sizeof *in);
            if (to == NULL || in == NULL) {
                abort();
            }
            memcpy(in, source, FRAMES * columns * sizeof *in);
            audio_matrix_apply(matrix, in, columns, to, rows, FRAMES);
            bool same = true;
            for (uint32_t i = 0; i < FRAMES * rows; i++) {
                float sum = 0;
                for (uint32_t c = 0; c < columns; c++) {
                    sum += in[i / rows * columns + c] * matrix[i % rows * columns + c];
                }
                same &= sum == to[i];
            }
            CHECK(same, "%u channels to %u", columns, rows);
            free(to);
            free(in);
        }
    }
}

int main(void)
{
    check_tags();
    check_makers();
    check_matrix();
    check_apply();
    printf("audiocore_layout: %lu checks, %lu failed\n", checks, failures);
    return failures != 0;
}
