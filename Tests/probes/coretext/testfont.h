// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// Builds a small, valid TrueType font in memory, so that the same bytes can be given
// to macOS and to another implementation and the numbers compared exactly. Written
// from the OpenType specification (ISO/IEC 14496-22) alone. The part above
// "#if defined(__APPLE__)" is portable C99.
//
// The glyphs. "adv" is the advance width for 1000 units per em; every number in this
// table is a design value in those units, and the font holds round(value *
// units_per_em / 1000), halves away from zero. cap and xh are the options' cap_height
// and x_height, which are font units already and are not scaled again. "box" is one
// clockwise rectangle (50,0) (50,top) (adv-50,top) (adv-50,0). A glyph's left side
// bearing in hmtx is its xMin. With TESTFONT_MONOSPACE every advance, also that of
// U+0301, is 600 scaled; the outlines stay as listed.
//
//   id  name       code points     adv   outline
//    0  .notdef    -               500   box to cap, and a counter-clockwise inner box
//                                        (100,50) (400,50) (400,cap-50) (100,cap-50)
//    1  space      U+0020 U+00A0   250   none (zero-length glyf entry)
//    2  hyphen     U+002D          300   rectangle x 50..250, y 200..260
//    3  period     U+002E          250   rectangle x 75..175, y 0..100
//    4  comma      U+002C          250   rectangle x 75..175, y -100..100
//    5  A          U+0041          600   lines only, 2 contours: the triangle (50,0)
//                                        (300,cap) (550,0) and the counter (200,cap/5)
//                                        (400,cap/5) (300,cap*3/5)
//    6  V          U+0056          600   box to cap
//    7  W          U+0057          900   box to cap
//    8  T          U+0054          550   box to cap
//    9  a          U+0061          500   box to xh
//   10  b          U+0062          500   box to xh
//   11  c          U+0063          450   box to xh
//   12  d          U+0064          500   box to xh
//   13  e          U+0065          500   box to xh
//   14  f          U+0066          300   box to xh
//   15  i          U+0069          250   box to xh
//   16  l          U+006C          250   box to xh
//   17  m          U+006D          800   box to xh
//   18  n          U+006E          500   box to xh
//   19  o          U+006F          500   quadratic, 2 contours, "+" on-curve, "-" off:
//                                        outer +(250,0) -(50,0) -(50,xh) +(250,xh)
//                                        -(450,xh) -(450,0); inner +(250,80) -(370,80)
//                                        +(370,xh/2) -(370,xh-80) +(250,xh-80)
//                                        -(130,xh-80) -(130,80). The pairs of off-curve
//                                        points imply on-curve points at (50,xh/2),
//                                        (450,xh/2) and (130,xh/2).
//   20  zero       U+0030          500   box to cap
//   21  one        U+0031          500   box to cap
//   22  acutecomb  U+0301            0   (-200,560) (-120,720) (-60,720) (-140,560)
//   23  alef       U+05D0          550   box to cap
//   24  bet        U+05D1          550   box to cap
//   25  gimel      U+05D2          550   box to cap
//   26  uni4E00    U+4E00         1000   box to cap
//   27  uni4E8C    U+4E8C         1000   box to cap
//   28  f_i        -               520   box to xh
//
// post is format 3, so the font stores no glyph names; the names above are for the
// reader. Integer divisions (cap/5, cap*3/5, xh/2) truncate.
//
// Tables: OS/2 (version 4), cmap (one format 4 subtable, used by platform 0 encoding 3
// and platform 3 encoding 1), glyf, head, hhea, hmtx, loca (long), maxp (1.0), name
// (ids 1 to 6 for platform 1/0/0 and platform 3/1/0x409), post (3.0), and on request
// GPOS, GSUB, kern, vhea and vmtx. Name 4 is "<family> <style>", name 3 is
// "1.000;PRBE;<postscript name>", name 5 is "Version 1.000". The names must be ASCII.
//
// Decisions the options leave open:
// - A metric option left at 0 takes its default scaled by units_per_em (for 2048:
//   ascent 1638, descent 410, line gap 184, cap height 1434, x-height 1024, underline
//   -205 and 102). A non-zero option is taken as font units, unscaled. Ascent, descent
//   and line gap default together, only when all three are 0.
// - weight_class changes OS/2.usWeightClass only: head.macStyle and OS/2.fsSelection
//   never carry a bold bit, so a probe measures the class alone.
// - Kerning values are -80 and -60 design units, scaled like the advances.
// - vhea ascender and descender are plus and minus half the em; every advance height
//   is units_per_em and every top side bearing 100 scaled.

#ifndef CORETEXT_TESTFONT_H
#define CORETEXT_TESTFONT_H

#include <stddef.h>
#include <stdlib.h>
#include <string.h>

enum {
    TESTFONT_KERN_TABLE = 1,
    TESTFONT_GSUB_LIGA = 2,
    TESTFONT_GPOS_KERN = 4,
    TESTFONT_ITALIC = 8,
    TESTFONT_MONOSPACE = 16,
    TESTFONT_VMTX = 32
};

struct testfont_options {
    unsigned units_per_em;                       /* 0 means 1000 */
    int ascent, descent, line_gap;               /* descent positive; 0,0,0 means 800, 200, 90 */
    int cap_height, x_height;                    /* 0 means 700, 500 */
    int underline_position, underline_thickness; /* 0 means -100, 50 */
    unsigned weight_class;                       /* OS/2 usWeightClass, 0 means 400 */
    unsigned width_class;                        /* OS/2 usWidthClass, 0 means 5 */
    unsigned flags;                              /* TESTFONT_* */
    const char *family;                          /* NULL means "Probe Sans" */
    const char *style;                           /* NULL means "Regular" */
    const char *postscript_name;                 /* NULL means "ProbeSans-Regular" */
};

enum {
    TESTFONT_GLYPH_NOTDEF = 0,
    TESTFONT_GLYPH_SPACE = 1,
    TESTFONT_GLYPH_A = 5,
    TESTFONT_GLYPH_V = 6,
    TESTFONT_GLYPH_T = 8,
    TESTFONT_GLYPH_SMALL_F = 14,
    TESTFONT_GLYPH_SMALL_I = 15,
    TESTFONT_GLYPH_SMALL_O = 19,
    TESTFONT_GLYPH_ACUTE = 22,
    TESTFONT_GLYPH_F_I = 28,
    TESTFONT_GLYPH_COUNT = 29
};

enum testfont_shape {
    TESTFONT_SHAPE_NONE,
    TESTFONT_SHAPE_NOTDEF,
    TESTFONT_SHAPE_CAP_BOX,
    TESTFONT_SHAPE_SMALL_BOX,
    TESTFONT_SHAPE_HYPHEN,
    TESTFONT_SHAPE_PERIOD,
    TESTFONT_SHAPE_COMMA,
    TESTFONT_SHAPE_A,
    TESTFONT_SHAPE_O,
    TESTFONT_SHAPE_ACUTE
};

struct testfont_glyph {
    const char *name;
    unsigned code;      /* 0 when the glyph has no code point */
    unsigned alternate; /* a second code point, or 0 */
    int advance;        /* design units, for 1000 units per em */
    enum testfont_shape shape;
};

static const struct testfont_glyph testfont_glyphs[TESTFONT_GLYPH_COUNT] = {
    {".notdef", 0, 0, 500, TESTFONT_SHAPE_NOTDEF},
    {"space", 0x0020, 0x00A0, 250, TESTFONT_SHAPE_NONE},
    {"hyphen", 0x002D, 0, 300, TESTFONT_SHAPE_HYPHEN},
    {"period", 0x002E, 0, 250, TESTFONT_SHAPE_PERIOD},
    {"comma", 0x002C, 0, 250, TESTFONT_SHAPE_COMMA},
    {"A", 0x0041, 0, 600, TESTFONT_SHAPE_A},
    {"V", 0x0056, 0, 600, TESTFONT_SHAPE_CAP_BOX},
    {"W", 0x0057, 0, 900, TESTFONT_SHAPE_CAP_BOX},
    {"T", 0x0054, 0, 550, TESTFONT_SHAPE_CAP_BOX},
    {"a", 0x0061, 0, 500, TESTFONT_SHAPE_SMALL_BOX},
    {"b", 0x0062, 0, 500, TESTFONT_SHAPE_SMALL_BOX},
    {"c", 0x0063, 0, 450, TESTFONT_SHAPE_SMALL_BOX},
    {"d", 0x0064, 0, 500, TESTFONT_SHAPE_SMALL_BOX},
    {"e", 0x0065, 0, 500, TESTFONT_SHAPE_SMALL_BOX},
    {"f", 0x0066, 0, 300, TESTFONT_SHAPE_SMALL_BOX},
    {"i", 0x0069, 0, 250, TESTFONT_SHAPE_SMALL_BOX},
    {"l", 0x006C, 0, 250, TESTFONT_SHAPE_SMALL_BOX},
    {"m", 0x006D, 0, 800, TESTFONT_SHAPE_SMALL_BOX},
    {"n", 0x006E, 0, 500, TESTFONT_SHAPE_SMALL_BOX},
    {"o", 0x006F, 0, 500, TESTFONT_SHAPE_O},
    {"zero", 0x0030, 0, 500, TESTFONT_SHAPE_CAP_BOX},
    {"one", 0x0031, 0, 500, TESTFONT_SHAPE_CAP_BOX},
    {"acutecomb", 0x0301, 0, 0, TESTFONT_SHAPE_ACUTE},
    {"alef", 0x05D0, 0, 550, TESTFONT_SHAPE_CAP_BOX},
    {"bet", 0x05D1, 0, 550, TESTFONT_SHAPE_CAP_BOX},
    {"gimel", 0x05D2, 0, 550, TESTFONT_SHAPE_CAP_BOX},
    {"uni4E00", 0x4E00, 0, 1000, TESTFONT_SHAPE_CAP_BOX},
    {"uni4E8C", 0x4E8C, 0, 1000, TESTFONT_SHAPE_CAP_BOX},
    {"f_i", 0, 0, 520, TESTFONT_SHAPE_SMALL_BOX},
};

/* The kerning pairs of kern and GPOS, in design units, sorted by left then right glyph. */
struct testfont_pair {
    unsigned left, right;
    int value;
};

static const struct testfont_pair testfont_pairs[3] = {
    {TESTFONT_GLYPH_A, TESTFONT_GLYPH_V, -80},
    {TESTFONT_GLYPH_V, TESTFONT_GLYPH_A, -80},
    {TESTFONT_GLYPH_T, TESTFONT_GLYPH_SMALL_O, -60},
};

/* A growing big-endian byte buffer. A failed allocation sets `failed` and later
   writes do nothing, so the builder checks once at the end. */
struct testfont_buffer {
    unsigned char *data;
    size_t length, capacity;
    int failed;
};

static inline void testfont_put8(struct testfont_buffer *b, unsigned value)
{
    if (b->failed)
        return;
    if (b->length == b->capacity) {
        size_t capacity = b->capacity ? b->capacity * 2 : 256;
        unsigned char *data = (unsigned char *)realloc(b->data, capacity);
        if (!data) {
            b->failed = 1;
            return;
        }
        b->data = data;
        b->capacity = capacity;
    }
    b->data[b->length++] = (unsigned char)(value & 0xff);
}

static inline void testfont_put16(struct testfont_buffer *b, long value)
{
    testfont_put8(b, (unsigned)((unsigned long)value >> 8));
    testfont_put8(b, (unsigned)((unsigned long)value));
}

static inline void testfont_put32(struct testfont_buffer *b, unsigned long value)
{
    testfont_put16(b, (long)(value >> 16));
    testfont_put16(b, (long)value);
}

static inline void testfont_put_bytes(struct testfont_buffer *b, const void *bytes, size_t length)
{
    for (size_t i = 0; i < length; i++)
        testfont_put8(b, ((const unsigned char *)bytes)[i]);
}

static inline void testfont_pad(struct testfont_buffer *b)
{
    while (!b->failed && (b->length & 3) != 0)
        testfont_put8(b, 0);
}

static inline void testfont_set32(unsigned char *at, unsigned long value)
{
    at[0] = (unsigned char)(value >> 24);
    at[1] = (unsigned char)(value >> 16);
    at[2] = (unsigned char)(value >> 8);
    at[3] = (unsigned char)value;
}

/* The sum of the big-endian 32-bit words of a table; the bytes past the end count as 0. */
static inline unsigned long testfont_checksum(const unsigned char *data, size_t length)
{
    unsigned long sum = 0;
    for (size_t i = 0; i < length; i++)
        sum += (unsigned long)data[i] << (8 * (3 - (i & 3)));
    return sum & 0xffffffffUL;
}

static inline int testfont_scale(int value, unsigned units_per_em)
{
    long scaled = (long)value * (long)units_per_em;
    return (int)(scaled >= 0 ? (scaled + 500) / 1000 : -((-scaled + 500) / 1000));
}

/* The options with every default filled in. */
struct testfont_face {
    unsigned units_per_em;
    int ascent, descent, line_gap, cap_height, x_height;
    int underline_position, underline_thickness;
    unsigned weight_class, width_class, flags;
    const char *family, *style, *postscript_name;
};

static inline struct testfont_face testfont_resolve(const struct testfont_options *options)
{
    static const struct testfont_options defaults;
    const struct testfont_options *o = options ? options : &defaults;
    struct testfont_face f;
    int all = o->ascent == 0 && o->descent == 0 && o->line_gap == 0;

    f.units_per_em = o->units_per_em ? o->units_per_em : 1000;
    f.ascent = all ? testfont_scale(800, f.units_per_em) : o->ascent;
    f.descent = all ? testfont_scale(200, f.units_per_em) : o->descent;
    f.line_gap = all ? testfont_scale(90, f.units_per_em) : o->line_gap;
    f.cap_height = o->cap_height ? o->cap_height : testfont_scale(700, f.units_per_em);
    f.x_height = o->x_height ? o->x_height : testfont_scale(500, f.units_per_em);
    f.underline_position =
        o->underline_position ? o->underline_position : testfont_scale(-100, f.units_per_em);
    f.underline_thickness =
        o->underline_thickness ? o->underline_thickness : testfont_scale(50, f.units_per_em);
    f.weight_class = o->weight_class ? o->weight_class : 400;
    f.width_class = o->width_class ? o->width_class : 5;
    f.flags = o->flags;
    f.family = o->family ? o->family : "Probe Sans";
    f.style = o->style ? o->style : "Regular";
    f.postscript_name = o->postscript_name ? o->postscript_name : "ProbeSans-Regular";
    return f;
}

/* One glyph in font units. */
enum { TESTFONT_MAX_POINTS = 16, TESTFONT_MAX_CONTOURS = 2 };

struct testfont_outline {
    int advance;
    int points, contours;
    int end[TESTFONT_MAX_CONTOURS];
    int x[TESTFONT_MAX_POINTS], y[TESTFONT_MAX_POINTS];
    unsigned char on[TESTFONT_MAX_POINTS];
    int x_min, y_min, x_max, y_max; /* all 0 when the glyph has no points */
};

static inline void testfont_point(struct testfont_outline *g, int x, int y, int on)
{
    g->x[g->points] = x;
    g->y[g->points] = y;
    g->on[g->points] = (unsigned char)on;
    g->points++;
}

static inline void testfont_close(struct testfont_outline *g)
{
    g->end[g->contours++] = g->points - 1;
}

/* A rectangle, clockwise from the lower left corner, or counter-clockwise. */
static inline void testfont_rectangle(struct testfont_outline *g, int x0, int y0, int x1, int y1,
                                      int clockwise)
{
    testfont_point(g, x0, y0, 1);
    testfont_point(g, clockwise ? x0 : x1, clockwise ? y1 : y0, 1);
    testfont_point(g, x1, y1, 1);
    testfont_point(g, clockwise ? x1 : x0, clockwise ? y0 : y1, 1);
    testfont_close(g);
}

static inline struct testfont_outline testfont_outline_of(const struct testfont_face *f,
                                                          unsigned glyph)
{
    const struct testfont_glyph *const d = &testfont_glyphs[glyph];
    const unsigned u = f->units_per_em;
    const int cap = f->cap_height, xh = f->x_height;
    const int right = testfont_scale(d->advance - 50, u);
    struct testfont_outline g;

    memset(&g, 0, sizeof(g));
    g.advance = testfont_scale((f->flags & TESTFONT_MONOSPACE) ? 600 : d->advance, u);
    switch (d->shape) {
    case TESTFONT_SHAPE_NONE:
        break;
    case TESTFONT_SHAPE_NOTDEF:
        testfont_rectangle(&g, testfont_scale(50, u), 0, right, cap, 1);
        testfont_rectangle(&g, testfont_scale(100, u), testfont_scale(50, u),
                           testfont_scale(d->advance - 100, u), cap - testfont_scale(50, u), 0);
        break;
    case TESTFONT_SHAPE_CAP_BOX:
        testfont_rectangle(&g, testfont_scale(50, u), 0, right, cap, 1);
        break;
    case TESTFONT_SHAPE_SMALL_BOX:
        testfont_rectangle(&g, testfont_scale(50, u), 0, right, xh, 1);
        break;
    case TESTFONT_SHAPE_HYPHEN:
        testfont_rectangle(&g, testfont_scale(50, u), testfont_scale(200, u), right,
                           testfont_scale(260, u), 1);
        break;
    case TESTFONT_SHAPE_PERIOD:
        testfont_rectangle(&g, testfont_scale(75, u), 0, testfont_scale(175, u),
                           testfont_scale(100, u), 1);
        break;
    case TESTFONT_SHAPE_COMMA:
        testfont_rectangle(&g, testfont_scale(75, u), testfont_scale(-100, u),
                           testfont_scale(175, u), testfont_scale(100, u), 1);
        break;
    case TESTFONT_SHAPE_A:
        testfont_point(&g, testfont_scale(50, u), 0, 1);
        testfont_point(&g, testfont_scale(300, u), cap, 1);
        testfont_point(&g, testfont_scale(550, u), 0, 1);
        testfont_close(&g);
        testfont_point(&g, testfont_scale(200, u), cap / 5, 1);
        testfont_point(&g, testfont_scale(400, u), cap / 5, 1);
        testfont_point(&g, testfont_scale(300, u), cap * 3 / 5, 1);
        testfont_close(&g);
        break;
    case TESTFONT_SHAPE_O:
        testfont_point(&g, testfont_scale(250, u), 0, 1);
        testfont_point(&g, testfont_scale(50, u), 0, 0);
        testfont_point(&g, testfont_scale(50, u), xh, 0);
        testfont_point(&g, testfont_scale(250, u), xh, 1);
        testfont_point(&g, testfont_scale(450, u), xh, 0);
        testfont_point(&g, testfont_scale(450, u), 0, 0);
        testfont_close(&g);
        testfont_point(&g, testfont_scale(250, u), testfont_scale(80, u), 1);
        testfont_point(&g, testfont_scale(370, u), testfont_scale(80, u), 0);
        testfont_point(&g, testfont_scale(370, u), xh / 2, 1);
        testfont_point(&g, testfont_scale(370, u), xh - testfont_scale(80, u), 0);
        testfont_point(&g, testfont_scale(250, u), xh - testfont_scale(80, u), 1);
        testfont_point(&g, testfont_scale(130, u), xh - testfont_scale(80, u), 0);
        testfont_point(&g, testfont_scale(130, u), testfont_scale(80, u), 0);
        testfont_close(&g);
        break;
    case TESTFONT_SHAPE_ACUTE:
        testfont_point(&g, testfont_scale(-200, u), testfont_scale(560, u), 1);
        testfont_point(&g, testfont_scale(-120, u), testfont_scale(720, u), 1);
        testfont_point(&g, testfont_scale(-60, u), testfont_scale(720, u), 1);
        testfont_point(&g, testfont_scale(-140, u), testfont_scale(560, u), 1);
        testfont_close(&g);
        break;
    }
    for (int i = 0; i < g.points; i++) {
        if (i == 0 || g.x[i] < g.x_min)
            g.x_min = g.x[i];
        if (i == 0 || g.x[i] > g.x_max)
            g.x_max = g.x[i];
        if (i == 0 || g.y[i] < g.y_min)
            g.y_min = g.y[i];
        if (i == 0 || g.y[i] > g.y_max)
            g.y_max = g.y[i];
    }
    return g;
}

/* What head, hhea, maxp, OS/2 and vhea need to know about all the glyphs together. */
struct testfont_summary {
    int x_min, y_min, x_max, y_max;
    int advance_max, advance_average;
    int min_left, min_right, x_max_extent;
    int max_points, max_contours;
    int min_bottom, y_max_extent; /* for vhea, given the fixed advance height and bearing */
};

static inline struct testfont_summary testfont_summarize(const struct testfont_face *f,
                                                         const struct testfont_outline *glyphs)
{
    struct testfont_summary s;
    const int top = testfont_scale(100, f->units_per_em);
    long total = 0;
    int widths = 0, first = 1;

    memset(&s, 0, sizeof(s));
    for (unsigned i = 0; i < TESTFONT_GLYPH_COUNT; i++) {
        const struct testfont_outline *const g = &glyphs[i];
        if (g->advance > s.advance_max)
            s.advance_max = g->advance;
        if (g->advance > 0) {
            total += g->advance;
            widths++;
        }
        if (g->points > s.max_points)
            s.max_points = g->points;
        if (g->contours > s.max_contours)
            s.max_contours = g->contours;
        if (g->points == 0)
            continue;
        const int right = g->advance - g->x_max;
        const int bottom = (int)f->units_per_em - top - (g->y_max - g->y_min);
        if (first || g->x_min < s.x_min)
            s.x_min = g->x_min;
        if (first || g->y_min < s.y_min)
            s.y_min = g->y_min;
        if (first || g->x_max > s.x_max)
            s.x_max = g->x_max;
        if (first || g->y_max > s.y_max)
            s.y_max = g->y_max;
        if (first || g->x_min < s.min_left)
            s.min_left = g->x_min;
        if (first || right < s.min_right)
            s.min_right = right;
        if (first || g->x_max > s.x_max_extent)
            s.x_max_extent = g->x_max;
        if (first || bottom < s.min_bottom)
            s.min_bottom = bottom;
        if (first || top + (g->y_max - g->y_min) > s.y_max_extent)
            s.y_max_extent = top + (g->y_max - g->y_min);
        first = 0;
    }
    s.advance_average = widths ? (int)(total / widths) : 0;
    return s;
}

static inline void testfont_table_glyf(struct testfont_buffer *glyf, struct testfont_buffer *loca,
                                       const struct testfont_outline *glyphs)
{
    for (unsigned i = 0; i < TESTFONT_GLYPH_COUNT; i++) {
        const struct testfont_outline *const g = &glyphs[i];
        testfont_put32(loca, (unsigned long)glyf->length);
        if (g->points == 0)
            continue;
        testfont_put16(glyf, g->contours);
        testfont_put16(glyf, g->x_min);
        testfont_put16(glyf, g->y_min);
        testfont_put16(glyf, g->x_max);
        testfont_put16(glyf, g->y_max);
        for (int c = 0; c < g->contours; c++)
            testfont_put16(glyf, g->end[c]);
        testfont_put16(glyf, 0); /* no instructions */
        /* Flags: bit 0 is on-curve; with no other bit, every coordinate is a 16-bit delta. */
        for (int p = 0; p < g->points; p++)
            testfont_put8(glyf, g->on[p]);
        for (int p = 0; p < g->points; p++)
            testfont_put16(glyf, g->x[p] - (p ? g->x[p - 1] : 0));
        for (int p = 0; p < g->points; p++)
            testfont_put16(glyf, g->y[p] - (p ? g->y[p - 1] : 0));
        testfont_pad(glyf);
    }
    testfont_put32(loca, (unsigned long)glyf->length);
}

static inline void testfont_table_head(struct testfont_buffer *b, const struct testfont_face *f,
                                       const struct testfont_summary *s)
{
    testfont_put32(b, 0x00010000UL); /* version 1.0 */
    testfont_put32(b, 0x00010000UL); /* fontRevision 1.0 */
    testfont_put32(b, 0);            /* checkSumAdjustment, set when the file is complete */
    testfont_put32(b, 0x5F0F3CF5UL); /* magicNumber */
    testfont_put16(b, 0x0003);       /* baseline at y=0, left side bearing point at x=0 */
    testfont_put16(b, (long)f->units_per_em);
    for (int i = 0; i < 2; i++) { /* created and modified: 2026-01-01, seconds since 1904 */
        testfont_put32(b, 0);
        testfont_put32(b, 3850070400UL);
    }
    testfont_put16(b, s->x_min);
    testfont_put16(b, s->y_min);
    testfont_put16(b, s->x_max);
    testfont_put16(b, s->y_max);
    testfont_put16(b, (f->flags & TESTFONT_ITALIC) ? 0x0002 : 0); /* macStyle */
    testfont_put16(b, 8);                                         /* lowestRecPPEM */
    testfont_put16(b, 2);                                         /* fontDirectionHint */
    testfont_put16(b, 1);                                         /* indexToLocFormat: long */
    testfont_put16(b, 0);                                         /* glyphDataFormat */
}

static inline void testfont_table_hhea(struct testfont_buffer *b, const struct testfont_face *f,
                                       const struct testfont_summary *s)
{
    const int italic = (f->flags & TESTFONT_ITALIC) != 0;

    testfont_put32(b, 0x00010000UL);
    testfont_put16(b, f->ascent);
    testfont_put16(b, -f->descent);
    testfont_put16(b, f->line_gap);
    testfont_put16(b, s->advance_max);
    testfont_put16(b, s->min_left);
    testfont_put16(b, s->min_right);
    testfont_put16(b, s->x_max_extent);
    testfont_put16(b, italic ? 1000 : 1); /* caretSlopeRise */
    testfont_put16(b, italic ? 213 : 0);  /* caretSlopeRun: 1000 * tan(12 degrees) */
    testfont_put16(b, 0);                 /* caretOffset */
    for (int i = 0; i < 4; i++)
        testfont_put16(b, 0);
    testfont_put16(b, 0); /* metricDataFormat */
    testfont_put16(b, TESTFONT_GLYPH_COUNT);
}

static inline void testfont_table_maxp(struct testfont_buffer *b, const struct testfont_summary *s)
{
    testfont_put32(b, 0x00010000UL);
    testfont_put16(b, TESTFONT_GLYPH_COUNT);
    testfont_put16(b, s->max_points);
    testfont_put16(b, s->max_contours);
    testfont_put16(b, 0); /* maxCompositePoints */
    testfont_put16(b, 0); /* maxCompositeContours */
    testfont_put16(b, 2); /* maxZones */
    for (int i = 0; i < 8; i++)
        testfont_put16(b, 0); /* twilight points to component depth: no instructions */
}

static inline void testfont_table_os2(struct testfont_buffer *b, const struct testfont_face *f,
                                      const struct testfont_summary *s)
{
    const unsigned u = f->units_per_em;
    const int italic = (f->flags & TESTFONT_ITALIC) != 0;
    const int layout = (f->flags & (TESTFONT_GSUB_LIGA | TESTFONT_GPOS_KERN)) != 0;

    testfont_put16(b, 4); /* version */
    testfont_put16(b, s->advance_average);
    testfont_put16(b, (long)f->weight_class);
    testfont_put16(b, (long)f->width_class);
    testfont_put16(b, 0); /* fsType: installable */
    for (int i = 0; i < 2; i++) {
        testfont_put16(b, testfont_scale(650, u));          /* sub/superscript x size */
        testfont_put16(b, testfont_scale(600, u));          /* y size */
        testfont_put16(b, 0);                               /* x offset */
        testfont_put16(b, testfont_scale(i ? 350 : 75, u)); /* y offset */
    }
    testfont_put16(b, testfont_scale(50, u));  /* yStrikeoutSize */
    testfont_put16(b, testfont_scale(250, u)); /* yStrikeoutPosition */
    testfont_put16(b, 0);                      /* sFamilyClass */
    for (int i = 0; i < 10; i++)               /* panose; bProportion 9 is monospaced */
        testfont_put8(b, i == 3 && (f->flags & TESTFONT_MONOSPACE) ? 9 : 0);
    /* Basic Latin (0), Latin-1 Supplement (1), Combining Diacritical Marks (6), Hebrew (11) */
    testfont_put32(b, 0x00000843UL);
    testfont_put32(b, 0x08000000UL); /* CJK Unified Ideographs (59) */
    testfont_put32(b, 0);
    testfont_put32(b, 0);
    testfont_put_bytes(b, "PRBE", 4);            /* achVendID */
    testfont_put16(b, italic ? 0x0001 : 0x0040); /* fsSelection: ITALIC or REGULAR */
    testfont_put16(b, 0x0020);                   /* usFirstCharIndex */
    testfont_put16(b, 0x4E8C);                   /* usLastCharIndex */
    testfont_put16(b, f->ascent);
    testfont_put16(b, -f->descent);
    testfont_put16(b, f->line_gap);
    testfont_put16(b, f->ascent);    /* usWinAscent */
    testfont_put16(b, f->descent);   /* usWinDescent */
    testfont_put32(b, 0x00000021UL); /* code pages 1252 Latin 1 (0) and 1255 Hebrew (5) */
    testfont_put32(b, 0);
    testfont_put16(b, f->x_height);
    testfont_put16(b, f->cap_height);
    testfont_put16(b, 0);              /* usDefaultChar */
    testfont_put16(b, 0x0020);         /* usBreakChar */
    testfont_put16(b, layout ? 2 : 0); /* usMaxContext */
}

static inline void testfont_table_hmtx(struct testfont_buffer *b,
                                       const struct testfont_outline *glyphs)
{
    for (unsigned i = 0; i < TESTFONT_GLYPH_COUNT; i++) {
        testfont_put16(b, glyphs[i].advance);
        testfont_put16(b, glyphs[i].x_min);
    }
}

static inline void testfont_table_cmap(struct testfont_buffer *b)
{
    struct {
        unsigned code, glyph;
    } map[TESTFONT_GLYPH_COUNT * 2];
    unsigned count = 0;

    for (unsigned g = 0; g < TESTFONT_GLYPH_COUNT; g++) {
        const unsigned codes[2] = {testfont_glyphs[g].code, testfont_glyphs[g].alternate};
        for (unsigned k = 0; k < 2; k++) {
            unsigned at = count;
            if (codes[k] == 0)
                continue;
            for (; at > 0 && map[at - 1].code > codes[k]; at--)
                map[at] = map[at - 1];
            map[at].code = codes[k];
            map[at].glyph = g;
            count++;
        }
    }

    /* One segment per code point, then the closing 0xFFFF segment. */
    const unsigned segments = count + 1;
    unsigned search = 1, selector = 0;
    while (search * 2 <= segments) {
        search *= 2;
        selector++;
    }
    testfont_put16(b, 0);  /* version */
    testfont_put16(b, 2);  /* numTables */
    testfont_put16(b, 0);  /* platform 0 Unicode */
    testfont_put16(b, 3);  /* encoding 3: Unicode BMP */
    testfont_put32(b, 20); /* the subtable follows the two records */
    testfont_put16(b, 3);  /* platform 3 Windows */
    testfont_put16(b, 1);  /* encoding 1: Unicode BMP */
    testfont_put32(b, 20);
    testfont_put16(b, 4);                         /* format */
    testfont_put16(b, (long)(16 + 8 * segments)); /* length */
    testfont_put16(b, 0);                         /* language */
    testfont_put16(b, (long)(segments * 2));
    testfont_put16(b, (long)(search * 2));
    testfont_put16(b, (long)selector);
    testfont_put16(b, (long)(segments * 2 - search * 2));
    for (unsigned i = 0; i < count; i++)
        testfont_put16(b, (long)map[i].code); /* endCode */
    testfont_put16(b, 0xFFFF);
    testfont_put16(b, 0); /* reservedPad */
    for (unsigned i = 0; i < count; i++)
        testfont_put16(b, (long)map[i].code); /* startCode */
    testfont_put16(b, 0xFFFF);
    for (unsigned i = 0; i < count; i++)
        testfont_put16(b, (long)map[i].glyph - (long)map[i].code); /* idDelta */
    testfont_put16(b, 1);
    for (unsigned i = 0; i < segments; i++)
        testfont_put16(b, 0); /* idRangeOffset */
}

static inline void testfont_table_name(struct testfont_buffer *b, const struct testfont_face *f)
{
    char full[256], unique[256];
    const char *strings[6];
    size_t offset = 0;

    full[0] = unique[0] = '\0';
    if (strlen(f->family) + strlen(f->style) + 2 <= sizeof(full)) {
        strcpy(full, f->family);
        strcat(full, " ");
        strcat(full, f->style);
    }
    if (strlen(f->postscript_name) + 12 <= sizeof(unique)) {
        strcpy(unique, "1.000;PRBE;");
        strcat(unique, f->postscript_name);
    }
    strings[0] = f->family;
    strings[1] = f->style;
    strings[2] = unique;
    strings[3] = full;
    strings[4] = "Version 1.000";
    strings[5] = f->postscript_name;

    testfont_put16(b, 0);           /* format */
    testfont_put16(b, 12);          /* count */
    testfont_put16(b, 6 + 12 * 12); /* stringOffset */
    for (int wide = 0; wide < 2; wide++) {
        for (int id = 0; id < 6; id++) {
            const size_t length = strlen(strings[id]) * (wide ? 2 : 1);
            testfont_put16(b, wide ? 3 : 1);     /* platform: Windows or Macintosh */
            testfont_put16(b, wide ? 1 : 0);     /* encoding: Unicode BMP or Roman */
            testfont_put16(b, wide ? 0x409 : 0); /* language: US English */
            testfont_put16(b, id + 1);
            testfont_put16(b, (long)length);
            testfont_put16(b, (long)offset);
            offset += length;
        }
    }
    for (int wide = 0; wide < 2; wide++) {
        for (int id = 0; id < 6; id++) {
            for (const char *p = strings[id]; *p; p++) {
                if (wide)
                    testfont_put8(b, 0);
                testfont_put8(b, (unsigned char)*p);
            }
        }
    }
}

static inline void testfont_table_post(struct testfont_buffer *b, const struct testfont_face *f)
{
    testfont_put32(b, 0x00030000UL); /* format 3: no glyph names */
    testfont_put32(b, (f->flags & TESTFONT_ITALIC) ? 0xFFF40000UL : 0); /* italicAngle -12.0 */
    testfont_put16(b, f->underline_position);
    testfont_put16(b, f->underline_thickness);
    testfont_put32(b, (f->flags & TESTFONT_MONOSPACE) ? 1 : 0); /* isFixedPitch */
    for (int i = 0; i < 4; i++)
        testfont_put32(b, 0); /* memory hints */
}

static inline void testfont_table_kern(struct testfont_buffer *b, const struct testfont_face *f)
{
    testfont_put16(b, 0);          /* version */
    testfont_put16(b, 1);          /* nTables */
    testfont_put16(b, 0);          /* subtable version */
    testfont_put16(b, 14 + 3 * 6); /* subtable length */
    testfont_put16(b, 0x0001);     /* coverage: horizontal, format 0 */
    testfont_put16(b, 3);          /* nPairs */
    testfont_put16(b, 12);         /* searchRange: 2 pairs of 6 bytes */
    testfont_put16(b, 1);          /* entrySelector */
    testfont_put16(b, 6);          /* rangeShift */
    for (unsigned i = 0; i < 3; i++) {
        testfont_put16(b, (long)testfont_pairs[i].left);
        testfont_put16(b, (long)testfont_pairs[i].right);
        testfont_put16(b, testfont_scale(testfont_pairs[i].value, f->units_per_em));
    }
}

/* The start of a GSUB or GPOS table with one feature and one lookup: the header, a
   script list whose scripts (sorted tags) share one default language system, the
   feature list, and the lookup list up to the lookup's one subtable, which the caller
   appends next. */
static inline void testfont_layout_start(struct testfont_buffer *b, const char *const *scripts,
                                         unsigned script_count, const char *feature,
                                         unsigned lookup_type)
{
    const unsigned script_list = 10;
    const unsigned script_table = 2 + 6 * script_count;
    const unsigned feature_list = script_list + script_table + 12;
    const unsigned lookup_list = feature_list + 14;

    testfont_put32(b, 0x00010000UL);
    testfont_put16(b, (long)script_list);
    testfont_put16(b, (long)feature_list);
    testfont_put16(b, (long)lookup_list);

    testfont_put16(b, (long)script_count);
    for (unsigned i = 0; i < script_count; i++) {
        testfont_put_bytes(b, scripts[i], 4);
        testfont_put16(b, (long)script_table);
    }
    testfont_put16(b, 4);      /* Script: defaultLangSys offset */
    testfont_put16(b, 0);      /* langSysCount */
    testfont_put16(b, 0);      /* LangSys: lookupOrder */
    testfont_put16(b, 0xFFFF); /* no required feature */
    testfont_put16(b, 1);      /* featureIndexCount */
    testfont_put16(b, 0);      /* feature 0 */

    testfont_put16(b, 1); /* featureCount */
    testfont_put_bytes(b, feature, 4);
    testfont_put16(b, 8); /* Feature offset */
    testfont_put16(b, 0); /* featureParams */
    testfont_put16(b, 1); /* lookupIndexCount */
    testfont_put16(b, 0); /* lookup 0 */

    testfont_put16(b, 1); /* lookupCount */
    testfont_put16(b, 4); /* Lookup offset */
    testfont_put16(b, (long)lookup_type);
    testfont_put16(b, 0); /* lookupFlag */
    testfont_put16(b, 1); /* subTableCount */
    testfont_put16(b, 8); /* subtable offset */
}

static inline void testfont_table_gsub(struct testfont_buffer *b)
{
    static const char *const scripts[] = {"DFLT", "latn"};

    testfont_layout_start(b, scripts, 2, "liga", 4);
    testfont_put16(b, 1);  /* LigatureSubstFormat1 */
    testfont_put16(b, 18); /* coverage offset */
    testfont_put16(b, 1);  /* ligatureSetCount */
    testfont_put16(b, 8);  /* LigatureSet offset */
    testfont_put16(b, 1);  /* LigatureSet: ligatureCount */
    testfont_put16(b, 4);  /* Ligature offset */
    testfont_put16(b, TESTFONT_GLYPH_F_I);
    testfont_put16(b, 2); /* componentCount */
    testfont_put16(b, TESTFONT_GLYPH_SMALL_I);
    testfont_put16(b, 1); /* Coverage format 1 */
    testfont_put16(b, 1); /* glyphCount */
    testfont_put16(b, TESTFONT_GLYPH_SMALL_F);
}

static inline void testfont_table_gpos(struct testfont_buffer *b, const struct testfont_face *f)
{
    static const char *const scripts[] = {"DFLT", "hebr", "latn"};

    testfont_layout_start(b, scripts, 3, "kern", 2);
    testfont_put16(b, 1);      /* PairPosFormat1 */
    testfont_put16(b, 34);     /* coverage offset */
    testfont_put16(b, 0x0004); /* valueFormat1: XAdvance */
    testfont_put16(b, 0);      /* valueFormat2 */
    testfont_put16(b, 3);      /* pairSetCount */
    for (unsigned i = 0; i < 3; i++)
        testfont_put16(b, (long)(16 + 6 * i));
    for (unsigned i = 0; i < 3; i++) {
        testfont_put16(b, 1); /* pairValueCount */
        testfont_put16(b, (long)testfont_pairs[i].right);
        testfont_put16(b, testfont_scale(testfont_pairs[i].value, f->units_per_em));
    }
    testfont_put16(b, 1); /* Coverage format 1 */
    testfont_put16(b, 3); /* glyphCount */
    for (unsigned i = 0; i < 3; i++)
        testfont_put16(b, (long)testfont_pairs[i].left);
}

static inline void testfont_table_vhea(struct testfont_buffer *b, const struct testfont_face *f,
                                       const struct testfont_summary *s)
{
    testfont_put32(b, 0x00010000UL);
    testfont_put16(b, (long)(f->units_per_em / 2));  /* ascent */
    testfont_put16(b, -(long)(f->units_per_em / 2)); /* descent */
    testfont_put16(b, 0);                            /* lineGap */
    testfont_put16(b, (long)f->units_per_em);        /* advanceHeightMax */
    testfont_put16(b, testfont_scale(100, f->units_per_em));
    testfont_put16(b, s->min_bottom);
    testfont_put16(b, s->y_max_extent);
    testfont_put16(b, 0); /* caretSlopeRise */
    testfont_put16(b, 1); /* caretSlopeRun: a horizontal caret */
    testfont_put16(b, 0); /* caretOffset */
    for (int i = 0; i < 4; i++)
        testfont_put16(b, 0);
    testfont_put16(b, 0); /* metricDataFormat */
    testfont_put16(b, TESTFONT_GLYPH_COUNT);
}

static inline void testfont_table_vmtx(struct testfont_buffer *b, const struct testfont_face *f)
{
    for (unsigned i = 0; i < TESTFONT_GLYPH_COUNT; i++) {
        testfont_put16(b, (long)f->units_per_em);
        testfont_put16(b, testfont_scale(100, f->units_per_em));
    }
}

enum { TESTFONT_MAX_TABLES = 15 };

struct testfont_table {
    const char *tag;
    struct testfont_buffer data;
};

/* Portable: returns malloc'd bytes of a complete .ttf, or NULL. */
static inline unsigned char *testfont_build(const struct testfont_options *options, size_t *length)
{
    /* In the order of the table directory, which is sorted by tag. */
    enum {
        GPOS,
        GSUB,
        OS2,
        CMAP,
        GLYF,
        HEAD,
        HHEA,
        HMTX,
        KERN,
        LOCA,
        MAXP,
        NAME,
        POST,
        VHEA,
        VMTX
    };
    struct testfont_table tables[TESTFONT_MAX_TABLES] = {
        {"GPOS", {0}}, {"GSUB", {0}}, {"OS/2", {0}}, {"cmap", {0}}, {"glyf", {0}},
        {"head", {0}}, {"hhea", {0}}, {"hmtx", {0}}, {"kern", {0}}, {"loca", {0}},
        {"maxp", {0}}, {"name", {0}}, {"post", {0}}, {"vhea", {0}}, {"vmtx", {0}},
    };
    const struct testfont_face f = testfont_resolve(options);
    struct testfont_outline glyphs[TESTFONT_GLYPH_COUNT];
    struct testfont_buffer file = {0};
    unsigned count = 0, search = 1, selector = 0;
    size_t head_at = 0;
    int failed = 0;

    for (unsigned i = 0; i < TESTFONT_GLYPH_COUNT; i++)
        glyphs[i] = testfont_outline_of(&f, i);
    const struct testfont_summary s = testfont_summarize(&f, glyphs);

    if (f.flags & TESTFONT_GPOS_KERN)
        testfont_table_gpos(&tables[GPOS].data, &f);
    if (f.flags & TESTFONT_GSUB_LIGA)
        testfont_table_gsub(&tables[GSUB].data);
    testfont_table_os2(&tables[OS2].data, &f, &s);
    testfont_table_cmap(&tables[CMAP].data);
    testfont_table_glyf(&tables[GLYF].data, &tables[LOCA].data, glyphs);
    testfont_table_head(&tables[HEAD].data, &f, &s);
    testfont_table_hhea(&tables[HHEA].data, &f, &s);
    testfont_table_hmtx(&tables[HMTX].data, glyphs);
    if (f.flags & TESTFONT_KERN_TABLE)
        testfont_table_kern(&tables[KERN].data, &f);
    testfont_table_maxp(&tables[MAXP].data, &s);
    testfont_table_name(&tables[NAME].data, &f);
    testfont_table_post(&tables[POST].data, &f);
    if (f.flags & TESTFONT_VMTX) {
        testfont_table_vhea(&tables[VHEA].data, &f, &s);
        testfont_table_vmtx(&tables[VMTX].data, &f);
    }

    for (unsigned i = 0; i < TESTFONT_MAX_TABLES; i++) {
        failed |= tables[i].data.failed;
        count += tables[i].data.length != 0;
    }
    while (search * 2 <= count) {
        search *= 2;
        selector++;
    }
    testfont_put32(&file, 0x00010000UL); /* sfnt version: TrueType outlines */
    testfont_put16(&file, (long)count);
    testfont_put16(&file, (long)(search * 16));
    testfont_put16(&file, (long)selector);
    testfont_put16(&file, (long)(count * 16 - search * 16));
    size_t offset = 12 + 16 * (size_t)count;
    for (unsigned i = 0; i < TESTFONT_MAX_TABLES && !failed; i++) {
        const struct testfont_buffer *const t = &tables[i].data;
        if (t->length == 0)
            continue;
        testfont_put_bytes(&file, tables[i].tag, 4);
        testfont_put32(&file, testfont_checksum(t->data, t->length));
        testfont_put32(&file, (unsigned long)offset);
        testfont_put32(&file, (unsigned long)t->length);
        offset += (t->length + 3) & ~(size_t)3;
    }
    for (unsigned i = 0; i < TESTFONT_MAX_TABLES && !failed; i++) {
        const struct testfont_buffer *const t = &tables[i].data;
        if (t->length == 0)
            continue;
        if (i == HEAD)
            head_at = file.length;
        testfont_put_bytes(&file, t->data, t->length);
        testfont_pad(&file);
    }
    for (unsigned i = 0; i < TESTFONT_MAX_TABLES; i++)
        free(tables[i].data.data);
    if (failed || file.failed) {
        free(file.data);
        return NULL;
    }
    /* head.checkSumAdjustment makes the whole file sum to 0xB1B0AFBA. */
    testfont_set32(file.data + head_at + 8,
                   (0xB1B0AFBAUL - testfont_checksum(file.data, file.length)) & 0xffffffffUL);
    if (length)
        *length = file.length;
    return file.data;
}

/* TESTFONT_BYTES_ONLY: for a program that wants the bytes and links no framework. */
#if defined(__APPLE__) && !defined(TESTFONT_BYTES_ONLY)

#include <CoreFoundation/CoreFoundation.h>
#include <CoreGraphics/CoreGraphics.h>
#include <CoreText/CoreText.h>

// run.sh links no framework for a main.c probe (and Foundation only for main.m), so
// the object file itself names what it needs, as windowserver/ws.h does.
__asm__(".linker_option \"-framework\", \"CoreText\"");
__asm__(".linker_option \"-framework\", \"CoreGraphics\"");
__asm__(".linker_option \"-framework\", \"CoreFoundation\"");

// The three functions below follow the Create rule: the caller releases the result.

/* The same bytes as testfont_build. */
static inline CFDataRef testfont_data(const struct testfont_options *options)
{
    size_t length = 0;
    unsigned char *const bytes = testfont_build(options, &length);
    if (!bytes)
        return NULL;
    CFDataRef data = CFDataCreate(kCFAllocatorDefault, bytes, (CFIndex)length);
    free(bytes);
    return data;
}

/* CTFontManagerCreateFontDescriptorFromData of those bytes. */
static inline CTFontDescriptorRef testfont_descriptor(const struct testfont_options *options)
{
    CFDataRef data = testfont_data(options);
    if (!data)
        return NULL;
    CTFontDescriptorRef descriptor = CTFontManagerCreateFontDescriptorFromData(data);
    CFRelease(data);
    return descriptor;
}

/* CTFontCreateWithFontDescriptor(d, size, NULL); prints nothing; NULL if macOS refuses
   the font. */
static inline CTFontRef testfont_font(const struct testfont_options *options, CGFloat size)
{
    CTFontDescriptorRef descriptor = testfont_descriptor(options);
    if (!descriptor)
        return NULL;
    CTFontRef font = CTFontCreateWithFontDescriptor(descriptor, size, NULL);
    CFRelease(descriptor);
    return font;
}

#endif

#endif
