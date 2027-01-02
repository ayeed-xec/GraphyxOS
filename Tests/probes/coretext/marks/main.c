// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// Where macOS sets a combining mark when the font has no anchor for it. In the test font
// (em 1000, x-height 500, ascent 800) the acute, whose box starts at 560, was moved up by
// 40 over the letter a: 100 units above the letter's box. Each font here differs from that
// one in a single number, so the gap shows which number it follows.
//
// font:  the numbers CoreText has for each variant.
// mark:  the line of a letter and its marks, as a whole and as mark-run with the places.
//
// Every font is the test font, made in memory. None is registered.

#include "../dump.h"

static const struct {
    const char *name;
    struct testfont_options options;
} variants[] = {
    {"plain", {0}},
    {"em-2048", {.units_per_em = 2048}},
    {"x-height-400", {.x_height = 400}},
    {"x-height-600", {.x_height = 600}},
    {"cap-height-650", {.cap_height = 650}},
    {"ascent-900", {.ascent = 900, .descent = 200, .line_gap = 90}},
    {"descent-300", {.ascent = 800, .descent = 300, .line_gap = 90}},
    {"line-gap-0", {.ascent = 800, .descent = 200, .line_gap = 0}},
    {"underline-80", {.underline_position = -150, .underline_thickness = 80}},
    {"gpos-without-marks", {.flags = TESTFONT_GPOS_KERN}},
};

static const struct {
    const char *name;
    const char *utf8;
} texts[] = {
    {"a", "a\u0301"},               // as wide as it was measured
    {"capital", "A\u0301"},         // a taller box
    {"narrow", "i\u0301"},          // a narrower one
    {"wide", "m\u0301"},            // a wider one
    {"low", "-\u0301"},             // a box that does not reach the baseline
    {"two-marks", "a\u0301\u0301"}, // whether the second stands on the first
    {"space", " \u0301"},           // no box
    {"no-break-space", "\u00a0\u0301"},
    {"alone", "\u0301"},
    {"hebrew", "\u05d0\u0301"}, // from right to left
    {"between", "a\u0301b"},    // what the next letter's place is
};

static void examine(const char *variant, const struct testfont_options *options, CGFloat size)
{
    CTFontRef const font = dump_font(options, size);
    char context[96];

    snprintf(context, sizeof(context), "variant=%s", variant);
    dump_font_metrics(context, font);
    for (size_t i = 0; i < sizeof(texts) / sizeof(texts[0]); i++) {
        snprintf(context, sizeof(context), "variant=%s size=%g case=%s", variant, size,
                 texts[i].name);
        dump_line("mark", context,
                  CTLineCreateWithAttributedString(dump_text(texts[i].utf8, font)));
    }
}

int main(int argc, char **argv)
{
    probe_enter(argc, argv);

    for (size_t v = 0; v < sizeof(variants) / sizeof(variants[0]); v++) {
        struct testfont_options options = variants[v].options;
        char family[64], postscript_name[64];

        // A name of its own, so that no two fonts are taken for one.
        snprintf(family, sizeof(family), "Probe Marks %zu", v);
        snprintf(postscript_name, sizeof(postscript_name), "ProbeMarks%zu-Regular", v);
        options.family = family;
        options.postscript_name = postscript_name;
        // At this size a unit of an em of 1000 is a point.
        examine(variants[v].name, &options, 1000);
    }
    examine("plain", &variants[0].options, DUMP_SIZE);
    return 0;
}
