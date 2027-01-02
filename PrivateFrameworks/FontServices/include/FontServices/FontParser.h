/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * Reading font files (Docs/spec/CoreText.md, ADR-930 to ADR-934).
 *
 * The library knows no CF and no CG type: bytes go in, plain structures and
 * outlines come out. It is for CoreGraphics and CoreText, not for programs.
 *
 * Every number that comes out is a double or an integer in font units, and is
 * the same bit for bit on every architecture.
 *
 * Threads: a source and a face never change after they are made, so any number
 * of threads may use one at the same time. A scratch belongs to one thread at a
 * time.
 */

#ifndef FONTSERVICES_FONTPARSER_H
#define FONTSERVICES_FONTPARSER_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* The library is built with everything hidden but what is declared here. */
#pragma GCC visibility push(default)

typedef struct font_source *font_source_t;
typedef struct font_face *font_face_t;
typedef struct font_scratch *font_scratch_t;

enum font_status {
    FONT_OK = 0,
    FONT_NO_MEMORY,
    FONT_NOT_A_FONT,   /* the container is not one that is read */
    FONT_NO_SUCH_FACE, /* the index is past the last face */
    FONT_DAMAGED,      /* a table that every face needs is absent or unsound */
    FONT_OVER_LIMIT    /* sound perhaps, but past a limit of this library */
};

#define FONT_TAG(a, b, c, d)                                                                       \
    ((uint32_t)(a) << 24 | (uint32_t)(b) << 16 | (uint32_t)(c) << 8 | (uint32_t)(d))

/* ---- Sources ----------------------------------------------------------- */

/*
 * The bytes of a font file. They are not copied and must not change or go away
 * before `release` is called, which happens when the last face made from the
 * source and the last reference to the source itself are gone. When the call
 * fails `release` is not called. `release` may be NULL.
 */
enum font_status font_source_create(const void *bytes, size_t length,
                                    void (*release)(void *context), void *context,
                                    font_source_t *source);
font_source_t font_source_retain(font_source_t source);
void font_source_release(font_source_t source);

/* One for a plain font, the number of members for a collection. */
uint32_t font_source_face_count(font_source_t source);

/* ---- Faces ------------------------------------------------------------- */

enum font_status font_face_create(font_source_t source, uint32_t index, font_face_t *face);

/*
 * The same face at another place of its design space. `values` has one number
 * for each axis, in the order of font_face_axis(), in the axis' own units; a
 * number outside the axis is moved to its nearer end.
 * An axis past `count`, or whose value is not a number, is at its initial value. The
 * place of `face` itself, when that is a variation too, does not count.
 */
enum font_status font_face_create_variation(font_face_t face, const double *values, size_t count,
                                            font_face_t *variation);

font_face_t font_face_retain(font_face_t face);
void font_face_release(font_face_t face);

/* Never 0 and never used twice in one process, also after the face is gone. */
uint64_t font_face_identity(font_face_t face);

/* ---- Tables ------------------------------------------------------------ */

/* The tags in the order of the file's directory. */
uint32_t font_face_table_count(font_face_t face);
uint32_t font_face_table_tag(font_face_t face, uint32_t index);

/* The bytes of a table, which live as long as the face; NULL when it has none. */
const void *font_face_table(font_face_t face, uint32_t tag, size_t *length);

/* ---- The whole face ---------------------------------------------------- */

enum font_outline_format {
    FONT_OUTLINE_NONE = 0,
    FONT_OUTLINE_GLYF,
    FONT_OUTLINE_CFF,
    FONT_OUTLINE_CFF2
};

struct font_metrics {
    uint32_t units_per_em;
    uint32_t glyph_count;
    enum font_outline_format outlines;
    /* `hhea`, or the typographic ones of `OS/2` when all three are 0 there.
       descent is negative below the baseline, as in the file. */
    double ascent, descent, leading;
    double cap_height, x_height; /* 0 when `OS/2` does not say */
    double underline_position;   /* the top of the line, as in `post` */
    double underline_thickness;
    double italic_angle;                /* degrees, counter-clockwise */
    double x_min, y_min, x_max, y_max;  /* the font box of `head` */
    double stem_v;                      /* StdVW of a CFF font, else 0 */
    uint16_t weight_class, width_class; /* `OS/2`, 0 when absent */
    uint16_t selection, mac_style;      /* fsSelection and macStyle */
    bool fixed_pitch;                   /* `post` isFixedPitch */
    bool has_vertical_metrics;          /* sound `vhea` and `vmtx` */
};

void font_face_metrics(font_face_t face, struct font_metrics *metrics);

/* ---- Names ------------------------------------------------------------- */

struct font_name {
    uint16_t platform, encoding, language, name;
    const uint8_t *bytes; /* in the encoding of the platform; lives as long as the face */
    uint32_t length;
};

uint32_t font_face_name_count(font_face_t face);
bool font_face_name_at(font_face_t face, uint32_t index, struct font_name *name);

/*
 * Name `id` as UTF-8: the English one of Windows or Unicode, else the Roman one
 * of the Macintosh, else the first that can be read. Returns the length of the whole name
 * without the 0 at the end, also when it does not fit, so that NULL and 0 ask for the size.
 * At most `size` bytes are written with the 0; a name that does not fit is cut between
 * characters. Returns 0 when there is none. A U+0000 in the name ends it.
 */
size_t font_face_copy_name(font_face_t face, uint16_t id, char *buffer, size_t size);

/* A glyph's name from `post` or `CFF `, with the rules of font_face_copy_name. */
size_t font_face_copy_glyph_name(font_face_t face, uint32_t glyph, char *buffer, size_t size);
/* The first glyph of that name; false when there is none. */
bool font_face_glyph_with_name(font_face_t face, const char *name, uint32_t *glyph);

/* ---- Characters -------------------------------------------------------- */

/* The glyph of a code point, 0 when the face has none. */
uint32_t font_face_glyph(font_face_t face, uint32_t character);

/* The glyph of a character with a variation selector, 0 when `cmap` has none. */
uint32_t font_face_variant_glyph(font_face_t face, uint32_t character, uint32_t selector);

/* ---- Design space ------------------------------------------------------ */

struct font_axis {
    uint32_t tag;
    double minimum, initial, maximum;
    double value; /* of this face */
    uint16_t name;
    bool hidden;
};

uint32_t font_face_axis_count(font_face_t face);
bool font_face_axis(font_face_t face, uint32_t index, struct font_axis *axis);

/* Named instances: the name ids, and one value for each axis. postscript_name
   is 0xFFFF when the file gives none. */
uint32_t font_face_instance_count(font_face_t face);
bool font_face_instance(font_face_t face, uint32_t index, uint16_t *name, uint16_t *postscript_name,
                        double *values, size_t count);

/* ---- Glyphs ------------------------------------------------------------ */

/*
 * Working memory for outlines. It grows to what the largest glyph needed and is
 * kept, so that drawing many glyphs allocates nothing for each.
 */
font_scratch_t font_scratch_create(void);
void font_scratch_destroy(font_scratch_t scratch);

struct font_outline_sink {
    void (*move)(void *context, double x, double y);
    void (*line)(void *context, double x, double y);
    void (*quad)(void *context, double cx, double cy, double x, double y);
    void (*cubic)(void *context, double cx1, double cy1, double cx2, double cy2, double x,
                  double y);
    void (*close)(void *context);
};

/*
 * The outline in font units, y upwards, never hinted. Every contour is one
 * move, its segments and one close; the line back to the start is not sent when
 * the contour ends elsewhere. True with no call when the glyph is empty. False
 * when there is no such glyph or its description is damaged: then nothing of it
 * was sent.
 */
bool font_face_outline(font_face_t face, uint32_t glyph, font_scratch_t scratch,
                       const struct font_outline_sink *sink, void *context);

/* The smallest box around all points of the outline, control points too. False
   when the outline is damaged or empty. */
bool font_face_glyph_box(font_face_t face, uint32_t glyph, font_scratch_t scratch, double *x_min,
                         double *y_min, double *x_max, double *y_max);

/* 0 for a glyph that does not exist. */
double font_face_advance(font_face_t face, uint32_t glyph, font_scratch_t scratch);

/* Of a face without vertical metrics: one em. */
double font_face_vertical_advance(font_face_t face, uint32_t glyph, font_scratch_t scratch);

/*
 * The y of the vertical origin, which is above the middle of the horizontal
 * advance: `VORG`, else the top of the box and the top side bearing, else the ascent.
 */
double font_face_vertical_origin(font_face_t face, uint32_t glyph, font_scratch_t scratch);

#pragma GCC visibility pop

#ifdef __cplusplus
}
#endif

#endif /* FONTSERVICES_FONTPARSER_H */
