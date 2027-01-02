/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/* What the files of the parser share. */

#ifndef FONTPARSER_FACE_H
#define FONTPARSER_FACE_H

#include <stdatomic.h>

#include <FontServices/FontParser.h>

#include "limits.h"
#include "reader.h"

struct font_source {
    atomic_size_t references;
    struct bytes file;
    void (*release)(void *);
    void *context;
};

/* An item variation store, checked when the face is made. */
struct variation_store {
    struct bytes bytes; /* empty when there is none */
    struct bytes regions;
    uint32_t region_count, data_count;
    double *shares; /* how much each region counts at the face's place; NULL where nothing moved */
};

/* Places in a list that can only be walked, one for every 256 items, so that a walk to any
   item is short. */
enum { MARK_STEP = 256 };

struct marks {
    uint32_t count;
    struct {
        uint32_t offset; /* in the bytes of the list */
        uint32_t first;  /* the number of the item there */
    } at[65536 / MARK_STEP];
};

/* A map from glyph to a row of a store; empty when the glyph is the row. */
struct delta_map {
    struct bytes entries;
    uint32_t count, entry_size, inner_bits;
};

/* An INDEX of CFF or CFF2. */
struct cff_index {
    struct bytes offsets, data;
    uint32_t count, offset_size;
};

struct cff_font {
    struct bytes table;
    struct cff_index strings, global_subroutines, charstrings, fonts;
    struct bytes charset, select;
    uint32_t charset_id; /* 0, 1 or 2 are the ones Technical Note 5176 lists */
    double matrix[6];
    double matrix_scale; /* of the first font's matrix, that of the whole table included */
    struct variation_store store;
    double stem_v;
    bool two, by_cid, has_matrix;
};

struct char_map {
    struct bytes table;
    uint32_t format;
    uint32_t count; /* segments, groups or codes */
    bool symbol;    /* Windows symbol encoding */
    bool roman;     /* Macintosh Roman encoding */
};

struct font_face {
    atomic_size_t references;
    uint64_t identity;
    /* Made when a glyph name is first asked for, by whichever thread is first. */
    _Atomic(struct marks *) post_marks, charset_marks;
    font_source_t source;   /* from here on a variation starts as a copy */
    struct bytes directory; /* of this face, records only */
    bool compact;           /* `OTTO`: outlines are in `CFF ` or `CFF2` */
    struct font_metrics metrics;
    struct font_metrics file_metrics; /* before variation */

    struct char_map characters;
    struct bytes selectors; /* the format 14 subtable */

    struct bytes hmtx, vmtx, vorg;
    uint32_t wide_count, tall_count; /* numberOfHMetrics and its vertical twin */

    struct bytes loca, glyf;
    bool long_offsets;
    struct cff_font cff;

    struct bytes name, name_strings;
    uint32_t name_count;
    struct bytes post;

    /* variations */
    uint32_t axis_count, instance_count, instance_size;
    struct bytes axes, instances;
    double values[MAX_AXES];
    double place[MAX_AXES]; /* normalised, -1 to 1 */
    bool moved;             /* some place is not 0 */
    struct bytes gvar;
    uint32_t shared_tuple_count;
    struct variation_store hvar, vvar;
    struct delta_map width_map, height_map, origin_map;
    bool has_origin_map;
};

struct point {
    double x, y;
    uint8_t flags;
};

enum { POINT_ON = 1, POINT_END = 2, POINT_TOUCHED = 4 };

/* A piece of an outline kept until all of it is known to be sound. */
enum element_kind { ELEMENT_MOVE, ELEMENT_LINE, ELEMENT_CONTROL, ELEMENT_CUBIC };

struct font_scratch {
    struct point *points;
    uint32_t point_count, point_room;
    double *deltas; /* x and y for each point of one simple glyph */
    double *tuple;  /* the same for one tuple */
    uint8_t *touched;
    uint32_t *numbers;
    uint32_t delta_room;
};

/* face.c */
bool face_table(font_face_t face, uint32_t tag, struct bytes *table);
bool scratch_reserve(font_scratch_t scratch, uint32_t points);
/* The marks in *slot, made with `fill` when there are none; NULL when there is no memory. */
const struct marks *marks_get(font_face_t face, _Atomic(struct marks *) *slot,
                              void (*fill)(font_face_t face, struct marks *marks));

/* cmap.c */
void characters_open(font_face_t face);

/* metrics.c */
void horizontal_open(font_face_t face);
void vertical_open(font_face_t face);

/* names.c */
void names_open(font_face_t face);
/* Whether the bytes of a glyph's name in the file are the text that is given out for it. */
bool name_spells(struct bytes name, struct bytes text);

/* glyf.c: the points of a glyph into scratch, and its four phantom points. */
bool glyf_points(font_face_t face, uint32_t glyph, font_scratch_t scratch, struct point phantom[4]);
void glyf_send(font_scratch_t scratch, const struct font_outline_sink *sink, void *context);

/* cff.c */
bool cff_open(font_face_t face, struct bytes table, bool two);
bool cff_points(font_face_t face, uint32_t glyph, font_scratch_t scratch);
void cff_send(font_scratch_t scratch, const struct font_outline_sink *sink, void *context);
/* The name of a glyph: bytes, or false. A CID-keyed font has none. */
bool cff_glyph_name(font_face_t face, uint32_t glyph, struct bytes *name);
/* The first glyph of that name, in one walk over the character set. */
bool cff_glyph_with_name(font_face_t face, struct bytes name, uint32_t *glyph);

/* variation.c */
bool axes_open(font_face_t face);
void axes_move(font_face_t face, const double *values, size_t count);
bool store_open(struct bytes table, uint32_t axis_count, struct variation_store *store);
/* Works out the share of every region; false when there is no memory. free() the shares. */
bool store_move(struct variation_store *store, const double *place, uint32_t axis_count);
double store_region(const struct variation_store *store, uint32_t region);
double store_delta(const struct variation_store *store, uint32_t outer, uint32_t inner);
bool store_data(const struct variation_store *store, uint32_t outer, struct bytes *data);
bool map_open(struct bytes table, struct delta_map *map);
double map_delta(const struct variation_store *store, const struct delta_map *map, uint32_t glyph);
bool metrics_vary(font_face_t face); /* false when there is no memory */
/* Adds what gvar says to the points of one glyph description; ends has the last
   point of each contour, or is NULL when the points stand for components. */
bool gvar_apply(font_face_t face, uint32_t glyph, font_scratch_t scratch, struct point *points,
                uint32_t count, bool contours, uint32_t *budget);

/* names_tables.c */
const char *macintosh_glyph_name(uint32_t index);              /* 0 to 257 */
const char *cff_standard_string(uint32_t sid);                 /* 0 to 390 */
uint32_t cff_standard_encoding(uint32_t code);                 /* code to string id */
uint32_t cff_charset_string(uint32_t charset, uint32_t glyph); /* 0 when past its end */
uint32_t macintosh_roman(uint32_t code);                       /* 128 to 255, to Unicode */

#endif
