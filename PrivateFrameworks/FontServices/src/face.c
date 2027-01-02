/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/* Containers, the table directory, the life of sources and faces, the numbers of a whole face. */

#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "face.h"

enum {
    HEADER_BYTES = 12,
    RECORD_BYTES = 16,
    TAG_COLLECTION = 0x74746366 /* ttcf */
};

static _Atomic uint64_t last_identity;

/* ---- Sources ---- */

enum font_status font_source_create(const void *bytes, size_t length, void (*release)(void *),
                                    void *context, font_source_t *source)
{
    *source = NULL;
    if (bytes == NULL || length < HEADER_BYTES)
        return FONT_NOT_A_FONT;
    if (length > MAX_FILE_BYTES)
        return FONT_OVER_LIMIT;

    const struct bytes file = {bytes, length};
    uint32_t tag, count;
    if (!read_u32(file, 0, &tag))
        return FONT_NOT_A_FONT;
    if (tag == TAG_COLLECTION) {
        uint32_t version;
        if (!read_u32(file, 4, &version) || (version != 0x00010000 && version != 0x00020000) ||
            !read_u32(file, 8, &count) || count == 0)
            return FONT_NOT_A_FONT;
        if (count > MAX_FACES)
            return FONT_OVER_LIMIT;
        if (!has(file, HEADER_BYTES, (uint64_t)count * 4))
            return FONT_DAMAGED;
    }
    else if (tag != 0x00010000 && tag != FONT_TAG('O', 'T', 'T', 'O') &&
             tag != FONT_TAG('t', 'r', 'u', 'e')) {
        return FONT_NOT_A_FONT;
    }

    font_source_t made = calloc(1, sizeof(*made));
    if (made == NULL)
        return FONT_NO_MEMORY;
    atomic_init(&made->references, 1);
    made->file = file;
    made->release = release;
    made->context = context;
    *source = made;
    return FONT_OK;
}

font_source_t font_source_retain(font_source_t source)
{
    atomic_fetch_add_explicit(&source->references, 1, memory_order_relaxed);
    return source;
}

void font_source_release(font_source_t source)
{
    if (source == NULL ||
        atomic_fetch_sub_explicit(&source->references, 1, memory_order_acq_rel) != 1)
        return;
    if (source->release != NULL)
        source->release(source->context);
    free(source);
}

uint32_t font_source_face_count(font_source_t source)
{
    uint32_t tag = 0, count = 1;
    if (read_u32(source->file, 0, &tag) && tag == TAG_COLLECTION)
        (void)read_u32(source->file, 8, &count);
    return count;
}

/* ---- The directory ---- */

static enum font_status directory_open(font_face_t face, uint32_t index)
{
    const struct bytes file = face->source->file;
    uint32_t start = 0, tag, count;

    if (!read_u32(file, 0, &tag))
        return FONT_DAMAGED;
    if (index >= font_source_face_count(face->source))
        return FONT_NO_SUCH_FACE;
    if (tag == TAG_COLLECTION && !read_u32(file, HEADER_BYTES + (uint64_t)index * 4, &start))
        return FONT_DAMAGED;
    if (!read_u32(file, start, &tag) || !read_u16(file, (uint64_t)start + 4, &count))
        return FONT_DAMAGED;
    if (tag != 0x00010000 && tag != FONT_TAG('O', 'T', 'T', 'O') &&
        tag != FONT_TAG('t', 'r', 'u', 'e'))
        return FONT_DAMAGED;
    face->compact = tag == FONT_TAG('O', 'T', 'T', 'O');
    if (count > MAX_TABLES)
        return FONT_OVER_LIMIT;
    if (!part(file, (uint64_t)start + HEADER_BYTES, (uint64_t)count * RECORD_BYTES,
              &face->directory))
        return FONT_DAMAGED;
    return FONT_OK;
}

uint32_t font_face_table_count(font_face_t face)
{
    return (uint32_t)(face->directory.length / RECORD_BYTES);
}

uint32_t font_face_table_tag(font_face_t face, uint32_t index)
{
    uint32_t tag = 0;
    (void)read_u32(face->directory, (uint64_t)index * RECORD_BYTES, &tag);
    return tag;
}

/* The directory should be sorted, but files that are not exist, so every record is looked at. */
bool face_table(font_face_t face, uint32_t tag, struct bytes *table)
{
    for (uint64_t at = 0; at < face->directory.length; at += RECORD_BYTES) {
        uint32_t found, offset, length;
        if (!read_u32(face->directory, at, &found) || found != tag)
            continue;
        return read_u32(face->directory, at + 8, &offset) &&
               read_u32(face->directory, at + 12, &length) &&
               part(face->source->file, offset, length, table);
    }
    return false;
}

const void *font_face_table(font_face_t face, uint32_t tag, size_t *length)
{
    struct bytes table;
    if (!face_table(face, tag, &table)) {
        if (length != NULL)
            *length = 0;
        return NULL;
    }
    if (length != NULL)
        *length = (size_t)table.length;
    return table.at;
}

/* ---- The tables of the whole face ---- */

static bool head_open(font_face_t face)
{
    struct font_metrics *const m = &face->metrics;
    struct bytes head, maxp;
    uint32_t magic, style, count, format;
    int32_t box[4];

    if (!face_table(face, FONT_TAG('h', 'e', 'a', 'd'), &head) || !read_u32(head, 12, &magic) ||
        magic != 0x5F0F3CF5 || !read_u16(head, 18, &m->units_per_em) || m->units_per_em < 16 ||
        m->units_per_em > 16384)
        return false;
    for (uint64_t i = 0; i < 4; i++) {
        if (!read_s16(head, 36 + i * 2, &box[i]))
            return false;
    }
    if (!read_u16(head, 44, &style) || !read_u16(head, 50, &format))
        return false;
    m->x_min = box[0];
    m->y_min = box[1];
    m->x_max = box[2];
    m->y_max = box[3];
    m->mac_style = (uint16_t)style;
    face->long_offsets = format == 1;

    if (!face_table(face, FONT_TAG('m', 'a', 'x', 'p'), &maxp) || !read_u16(maxp, 4, &count) ||
        count == 0)
        return false;
    m->glyph_count = count;
    return true;
}

static void style_open(font_face_t face)
{
    struct font_metrics *const m = &face->metrics;
    struct bytes os2, post;
    uint32_t version, value;
    int32_t number, ascent, descent, gap;

    if (face_table(face, FONT_TAG('O', 'S', '/', '2'), &os2) && read_u16(os2, 0, &version)) {
        if (read_u16(os2, 4, &value))
            m->weight_class = (uint16_t)value;
        if (read_u16(os2, 6, &value))
            m->width_class = (uint16_t)value;
        if (read_u16(os2, 62, &value))
            m->selection = (uint16_t)value;
        if (m->ascent == 0 && m->descent == 0 && m->leading == 0 && read_s16(os2, 68, &ascent) &&
            read_s16(os2, 70, &descent) && read_s16(os2, 72, &gap)) {
            m->ascent = ascent;
            m->descent = descent;
            m->leading = gap;
        }
        if (version >= 2) {
            if (read_s16(os2, 86, &number))
                m->x_height = number;
            if (read_s16(os2, 88, &number))
                m->cap_height = number;
        }
    }

    if (face_table(face, FONT_TAG('p', 'o', 's', 't'), &post) && has(post, 0, 32)) {
        face->post = post;
        (void)read_fixed(post, 4, &m->italic_angle);
        if (read_s16(post, 8, &number))
            m->underline_position = number;
        if (read_s16(post, 10, &number))
            m->underline_thickness = number;
        m->fixed_pitch = read_u32(post, 12, &value) && value != 0;
    }
}

static bool glyf_open(font_face_t face)
{
    const uint64_t offsets = (uint64_t)face->metrics.glyph_count + 1;
    struct bytes table;

    if (!face_table(face, FONT_TAG('g', 'l', 'y', 'f'), &face->glyf) ||
        !face_table(face, FONT_TAG('l', 'o', 'c', 'a'), &table) ||
        !part(table, 0, offsets * (face->long_offsets ? 4 : 2), &face->loca))
        return false;
    face->metrics.outlines = FONT_OUTLINE_GLYF;
    return true;
}

static bool compact_open(font_face_t face)
{
    struct font_metrics *const m = &face->metrics;
    struct bytes table;

    if (face_table(face, FONT_TAG('C', 'F', 'F', '2'), &table) && cff_open(face, table, true)) {
        m->outlines = FONT_OUTLINE_CFF2;
        return true;
    }
    if (face_table(face, FONT_TAG('C', 'F', 'F', ' '), &table) && cff_open(face, table, false)) {
        m->outlines = FONT_OUTLINE_CFF;
        m->stem_v = face->cff.stem_v;
        return true;
    }
    return false;
}

/* A font may hold both kinds; its first tag says which one it means. */
static void outlines_open(font_face_t face)
{
    if (face->compact)
        (void)(compact_open(face) || glyf_open(face));
    else
        (void)(glyf_open(face) || compact_open(face));
}

const struct marks *marks_get(font_face_t face, _Atomic(struct marks *) *slot,
                              void (*fill)(font_face_t face, struct marks *marks))
{
    struct marks *marks = atomic_load_explicit(slot, memory_order_acquire);

    if (marks != NULL)
        return marks;
    struct marks *const made = calloc(1, sizeof(*made));
    if (made == NULL)
        return NULL;
    fill(face, made);
    if (atomic_compare_exchange_strong_explicit(slot, &marks, made, memory_order_acq_rel,
                                                memory_order_acquire))
        return made;
    free(made); /* another thread was first */
    return marks;
}

static void face_free(font_face_t face)
{
    free(atomic_load_explicit(&face->post_marks, memory_order_relaxed));
    free(atomic_load_explicit(&face->charset_marks, memory_order_relaxed));
    free(face->hvar.shares);
    free(face->vvar.shares);
    free(face->cff.store.shares);
    font_source_release(face->source);
    free(face);
}

enum font_status font_face_create(font_source_t source, uint32_t index, font_face_t *face)
{
    *face = NULL;
    font_face_t made = calloc(1, sizeof(*made));
    if (made == NULL)
        return FONT_NO_MEMORY;
    atomic_init(&made->references, 1);
    made->source = font_source_retain(source);

    enum font_status status = directory_open(made, index);
    if (status == FONT_OK && !head_open(made))
        status = FONT_DAMAGED;
    if (status == FONT_OK) {
        horizontal_open(made);
        characters_open(made);
        if (made->wide_count == 0 || made->characters.table.length == 0)
            status = FONT_DAMAGED;
    }
    if (status != FONT_OK) {
        face_free(made);
        return status;
    }
    style_open(made);
    names_open(made);
    /* Outlines and vertical metrics look at the axes. A variable font with a damaged
       `fvar` is a font without axes. */
    if (!axes_open(made))
        made->axis_count = made->instance_count = 0;
    outlines_open(made);
    vertical_open(made);
    made->file_metrics = made->metrics;
    made->identity = atomic_fetch_add_explicit(&last_identity, 1, memory_order_relaxed) + 1;
    *face = made;
    return FONT_OK;
}

enum font_status font_face_create_variation(font_face_t face, const double *values, size_t count,
                                            font_face_t *variation)
{
    *variation = NULL;
    font_face_t made = calloc(1, sizeof(*made));
    if (made == NULL)
        return FONT_NO_MEMORY;

    /* Everything but the place is what was read from the file. */
    const size_t shared = offsetof(struct font_face, source);
    memcpy((char *)made + shared, (const char *)face + shared, sizeof(*made) - shared);
    atomic_init(&made->references, 1);
    font_source_retain(made->source);
    made->hvar.shares = made->vvar.shares = made->cff.store.shares = NULL;
    made->metrics = made->file_metrics;
    axes_move(made, values, count);
    if (made->moved &&
        (!store_move(&made->hvar, made->place, made->axis_count) ||
         !store_move(&made->vvar, made->place, made->axis_count) ||
         !store_move(&made->cff.store, made->place, made->axis_count) || !metrics_vary(made))) {
        face_free(made);
        return FONT_NO_MEMORY;
    }
    made->identity = atomic_fetch_add_explicit(&last_identity, 1, memory_order_relaxed) + 1;
    *variation = made;
    return FONT_OK;
}

font_face_t font_face_retain(font_face_t face)
{
    atomic_fetch_add_explicit(&face->references, 1, memory_order_relaxed);
    return face;
}

void font_face_release(font_face_t face)
{
    if (face != NULL && atomic_fetch_sub_explicit(&face->references, 1, memory_order_acq_rel) == 1)
        face_free(face);
}

uint64_t font_face_identity(font_face_t face)
{
    return face->identity;
}

void font_face_metrics(font_face_t face, struct font_metrics *metrics)
{
    *metrics = face->metrics;
}

/* ---- Scratch ---- */

font_scratch_t font_scratch_create(void)
{
    return calloc(1, sizeof(struct font_scratch));
}

void font_scratch_destroy(font_scratch_t scratch)
{
    if (scratch == NULL)
        return;
    free(scratch->points);
    free(scratch->deltas);
    free(scratch->tuple);
    free(scratch->touched);
    free(scratch->numbers);
    free(scratch);
}

/* Room for `points` more points after those there are. */
bool scratch_reserve(font_scratch_t scratch, uint32_t points)
{
    if (points > MAX_POINTS || scratch->point_count > MAX_POINTS - points)
        return false;
    const uint32_t needed = scratch->point_count + points;
    if (needed <= scratch->point_room)
        return true;
    uint32_t room = scratch->point_room < 256 ? 256 : scratch->point_room;
    while (room < needed)
        room *= 2;
    struct point *const grown = realloc(scratch->points, room * sizeof(*grown));
    if (grown == NULL)
        return false;
    scratch->points = grown;
    scratch->point_room = room;
    return true;
}

/* ---- Outlines ---- */

/* No real glyph comes near this; the arithmetic of a charstring can pass it, and infinity. */
static const double farthest = 1e9;

static bool glyph_points(font_face_t face, uint32_t glyph, font_scratch_t scratch)
{
    struct point phantom[4];
    bool sound = false;

    scratch->point_count = 0;
    if (glyph >= face->metrics.glyph_count)
        return false;
    switch (face->metrics.outlines) {
    case FONT_OUTLINE_GLYF:
        sound = glyf_points(face, glyph, scratch, phantom);
        break;
    case FONT_OUTLINE_CFF:
    case FONT_OUTLINE_CFF2:
        sound = cff_points(face, glyph, scratch);
        break;
    case FONT_OUTLINE_NONE:
        break;
    }
    for (uint32_t i = 0; sound && i < scratch->point_count; i++)
        sound = fabs(scratch->points[i].x) <= farthest && fabs(scratch->points[i].y) <= farthest;
    return sound;
}

bool font_face_outline(font_face_t face, uint32_t glyph, font_scratch_t scratch,
                       const struct font_outline_sink *sink, void *context)
{
    if (!glyph_points(face, glyph, scratch))
        return false;
    if (face->metrics.outlines == FONT_OUTLINE_GLYF)
        glyf_send(scratch, sink, context);
    else
        cff_send(scratch, sink, context);
    return true;
}

bool font_face_glyph_box(font_face_t face, uint32_t glyph, font_scratch_t scratch, double *x_min,
                         double *y_min, double *x_max, double *y_max)
{
    if (!glyph_points(face, glyph, scratch) || scratch->point_count == 0)
        return false;
    const struct point *const points = scratch->points;
    *x_min = *x_max = points[0].x;
    *y_min = *y_max = points[0].y;
    for (uint32_t i = 1; i < scratch->point_count; i++) {
        *x_min = points[i].x < *x_min ? points[i].x : *x_min;
        *x_max = points[i].x > *x_max ? points[i].x : *x_max;
        *y_min = points[i].y < *y_min ? points[i].y : *y_min;
        *y_max = points[i].y > *y_max ? points[i].y : *y_max;
    }
    return true;
}
