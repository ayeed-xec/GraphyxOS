/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * Calls everything the parser offers for the faces of one file and folds every answer, bit
 * for bit, into one number. The suite compares the number between architectures; the
 * fuzzer wants only that the promises of FontParser.h hold, and aborts when one does not.
 */

#ifndef EXERCISE_H
#define EXERCISE_H

#include <FontServices/FontParser.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define PROMISE(condition)                                                                         \
    do {                                                                                           \
        if (!(condition)) {                                                                        \
            fprintf(stderr, "%s:%d: broken: %s\n", __FILE__, __LINE__, #condition);                \
            abort();                                                                               \
        }                                                                                          \
    } while (0)

struct folding {
    uint64_t hash;
    uint64_t calls;
    bool open;
};

static inline void fold(struct folding *f, const void *bytes, size_t count)
{
    const uint8_t *const at = bytes;
    for (size_t i = 0; i < count; i++)
        f->hash = (f->hash ^ at[i]) * 0x100000001B3U;
}

static inline void fold_number(struct folding *f, double value)
{
    uint64_t bits;
    PROMISE(isfinite(value));
    value += 0.0; /* one zero, not two */
    memcpy(&bits, &value, sizeof(bits));
    for (int shift = 0; shift < 64; shift += 8) {
        const uint8_t byte = (uint8_t)(bits >> shift);
        fold(f, &byte, 1);
    }
}

static inline void fold_move(void *context, double x, double y)
{
    struct folding *const f = context;
    PROMISE(!f->open);
    f->open = true;
    f->calls++;
    fold(f, "M", 1);
    fold_number(f, x);
    fold_number(f, y);
}

static inline void fold_points(struct folding *f, const char *kind, const double *values, int count)
{
    PROMISE(f->open);
    f->calls++;
    fold(f, kind, 1);
    for (int i = 0; i < count; i++)
        fold_number(f, values[i]);
}

static inline void fold_line(void *context, double x, double y)
{
    fold_points(context, "L", (const double[]){x, y}, 2);
}

static inline void fold_quad(void *context, double cx, double cy, double x, double y)
{
    fold_points(context, "Q", (const double[]){cx, cy, x, y}, 4);
}

static inline void fold_cubic(void *context, double cx1, double cy1, double cx2, double cy2,
                              double x, double y)
{
    fold_points(context, "C", (const double[]){cx1, cy1, cx2, cy2, x, y}, 6);
}

static inline void fold_close(void *context)
{
    fold_points(context, "Z", NULL, 0);
    ((struct folding *)context)->open = false;
}

static const struct font_outline_sink folding_sink = {fold_move, fold_line, fold_quad, fold_cubic,
                                                      fold_close};

static inline void fold_face(struct folding *f, font_face_t face, font_scratch_t scratch,
                             uint32_t most_glyphs)
{
    struct font_metrics m;
    char text[64];
    double box[4];

    font_face_metrics(face, &m);
    PROMISE(font_face_identity(face) != 0 && m.glyph_count != 0 && m.units_per_em != 0);
    fold_number(f, m.units_per_em);
    fold_number(f, m.ascent);
    fold_number(f, m.descent);
    fold_number(f, m.leading);
    fold_number(f, m.cap_height);
    fold_number(f, m.x_height);
    fold_number(f, m.italic_angle);
    fold_number(f, m.stem_v);

    for (uint32_t i = 0; i < font_face_table_count(face); i++) {
        size_t length = 0;
        const uint8_t *const bytes = font_face_table(face, font_face_table_tag(face, i), &length);
        if (bytes != NULL && length != 0)
            fold(f, bytes + length - 1, 1);
    }
    for (uint32_t i = 0; i < font_face_name_count(face) && i < 64; i++) {
        struct font_name name;
        if (font_face_name_at(face, i, &name))
            fold(f, name.bytes, name.length);
    }
    for (uint16_t id = 0; id < 26; id++) {
        const size_t length = font_face_copy_name(face, id, text, sizeof(text));
        PROMISE(strlen(text) < sizeof(text));
        PROMISE(strlen(text) == length || (strlen(text) < length && length >= sizeof(text)));
        fold(f, text, strlen(text));
    }
    for (uint32_t c = 0; c < 0x250; c++) {
        const uint32_t glyph = font_face_glyph(face, c);
        PROMISE(glyph < m.glyph_count);
        fold_number(f, glyph);
        fold_number(f, font_face_variant_glyph(face, c, 0xFE00 + c % 16));
    }
    for (uint32_t c = 0x4E00; c < 0x110000; c += 0x3FF)
        fold_number(f, font_face_glyph(face, c));
    for (uint32_t i = 0; i < font_face_instance_count(face) && i < 8; i++) {
        double values[64] = {0};
        uint16_t name, postscript;
        if (font_face_instance(face, i, &name, &postscript, values, 64))
            fold_number(f, values[0]);
    }

    for (uint32_t i = 0; i < m.glyph_count && i < most_glyphs; i++) {
        /* The last glyphs too: they are past the short ends of tables. */
        const uint32_t glyph = i % 2 == 0 ? i / 2 : m.glyph_count - 1 - i / 2;
        const uint64_t calls = f->calls;
        const bool drawn = font_face_outline(face, glyph, scratch, &folding_sink, f);
        PROMISE(!f->open && (drawn || f->calls == calls));
        if (font_face_glyph_box(face, glyph, scratch, &box[0], &box[1], &box[2], &box[3])) {
            PROMISE(drawn && box[0] <= box[2] && box[1] <= box[3]);
            for (int n = 0; n < 4; n++)
                fold_number(f, box[n]);
        }
        const double advance = font_face_advance(face, glyph, scratch);
        PROMISE(advance >= 0);
        fold_number(f, advance);
        fold_number(f, font_face_vertical_advance(face, glyph, scratch));
        fold_number(f, font_face_vertical_origin(face, glyph, scratch));
        const size_t length = font_face_copy_glyph_name(face, glyph, text, sizeof(text));
        fold(f, text, strlen(text));
        uint32_t found = glyph;
        char again[64];
        if (i < 8 && length != 0 && length < sizeof(text)) {
            /* The name leads back to the first glyph that has it. */
            PROMISE(strlen(text) == length && font_face_glyph_with_name(face, text, &found));
            font_face_copy_glyph_name(face, found, again, sizeof(again));
            PROMISE(found <= glyph && strcmp(text, again) == 0);
        }
    }
}

/* Returns 0 when nothing in the file is a font. `bytes` must be a heap block of exactly
   `size` bytes, so that a sanitizer sees a read past its end. */
static inline uint64_t exercise(const void *bytes, size_t size, uint32_t most_faces,
                                uint32_t most_glyphs)
{
    static const double places[3] = {1, 0, 0.37};
    struct folding f = {.hash = 0xCBF29CE484222325U};
    font_source_t source;
    bool any = false;

    if (font_source_create(bytes, size, NULL, NULL, &source) != FONT_OK)
        return 0;
    font_scratch_t scratch = font_scratch_create();
    for (uint32_t i = 0; scratch != NULL && i < font_source_face_count(source) && i < most_faces;
         i++) {
        font_face_t face, varied;
        if (font_face_create(source, i, &face) != FONT_OK)
            continue;
        any = true;
        fold_face(&f, face, scratch, most_glyphs);
        const uint32_t axes = font_face_axis_count(face);
        for (int place = 0; axes != 0 && place < 3; place++) {
            double values[64];
            struct font_axis axis;
            for (uint32_t a = 0; a < axes; a++) {
                PROMISE(font_face_axis(face, a, &axis));
                /* Not the same place on each axis. */
                const double at = places[((uint32_t)place + a) % 3];
                values[a] = axis.minimum + (axis.maximum - axis.minimum) * at;
            }
            if (font_face_create_variation(face, values, axes, &varied) == FONT_OK) {
                fold_face(&f, varied, scratch, most_glyphs);
                font_face_release(varied);
            }
        }
        font_face_release(face);
    }
    font_scratch_destroy(scratch);
    font_source_release(source);
    return any ? f.hash : 0;
}

#endif
