/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/* `hhea`, `hmtx`, `vhea`, `vmtx`, `VORG`, and what variations do to them. */

#include "face.h"

/* The table of advances and bearings a header table describes, and how many pairs it has. */
static uint32_t pairs_open(font_face_t face, uint32_t tag, uint32_t pairs, struct bytes *table)
{
    const uint64_t glyphs = face->metrics.glyph_count;

    if (pairs == 0 || !face_table(face, tag, table))
        return 0;
    if (pairs > glyphs)
        pairs = (uint32_t)glyphs;
    /* Bearings may be cut short; a missing one reads as absent. */
    return has(*table, 0, (uint64_t)pairs * 4) ? pairs : 0;
}

void horizontal_open(font_face_t face)
{
    struct font_metrics *const m = &face->metrics;
    struct bytes hhea;
    uint32_t pairs;
    int32_t ascent, descent, gap;

    if (!face_table(face, FONT_TAG('h', 'h', 'e', 'a'), &hhea) || !read_s16(hhea, 4, &ascent) ||
        !read_s16(hhea, 6, &descent) || !read_s16(hhea, 8, &gap) || !read_u16(hhea, 34, &pairs))
        return;
    m->ascent = ascent;
    m->descent = descent;
    m->leading = gap;
    face->wide_count = pairs_open(face, FONT_TAG('h', 'm', 't', 'x'), pairs, &face->hmtx);
}

/* HVAR and VVAR start alike: a store and a map for advances. */
static bool deltas_open(font_face_t face, uint32_t tag, struct bytes *table,
                        struct variation_store *store, struct delta_map *map)
{
    struct bytes from;
    uint32_t major, offset, map_offset;

    if (face->axis_count == 0 || !face_table(face, tag, table) || !read_u16(*table, 0, &major) ||
        major != 1 || !read_u32(*table, 4, &offset) || !read_u32(*table, 8, &map_offset) ||
        !rest(*table, offset, &from) || !store_open(from, face->axis_count, store))
        return false;
    if (map_offset != 0 && (!rest(*table, map_offset, &from) || !map_open(from, map))) {
        *store = (struct variation_store){0};
        return false;
    }
    return true;
}

void vertical_open(font_face_t face)
{
    const bool charstrings =
        face->metrics.outlines == FONT_OUTLINE_CFF || face->metrics.outlines == FONT_OUTLINE_CFF2;
    struct bytes vhea, vorg, table, from;
    uint32_t pairs, count, offset;

    (void)deltas_open(face, FONT_TAG('H', 'V', 'A', 'R'), &table, &face->hvar, &face->width_map);

    /* OpenType: VORG must be ignored with TrueType outlines, and VVAR's origins are not for them.
     */
    if (charstrings && face_table(face, FONT_TAG('V', 'O', 'R', 'G'), &vorg) &&
        read_u16(vorg, 6, &count) && has(vorg, 8, (uint64_t)count * 4))
        face->vorg = vorg;
    if (!face_table(face, FONT_TAG('v', 'h', 'e', 'a'), &vhea) || !read_u16(vhea, 34, &pairs))
        return;
    face->tall_count = pairs_open(face, FONT_TAG('v', 'm', 't', 'x'), pairs, &face->vmtx);
    face->metrics.has_vertical_metrics = face->tall_count != 0;
    if (deltas_open(face, FONT_TAG('V', 'V', 'A', 'R'), &table, &face->vvar, &face->height_map) &&
        charstrings && read_u32(table, 20, &offset) && offset != 0 && rest(table, offset, &from))
        face->has_origin_map = map_open(from, &face->origin_map);
}

static double pair_advance(struct bytes table, uint32_t pairs, uint32_t glyph)
{
    uint32_t value = 0;
    (void)read_u16(table, (uint64_t)(glyph < pairs ? glyph : pairs - 1) * 4, &value);
    return value;
}

static bool pair_bearing(struct bytes table, uint32_t pairs, uint32_t glyph, int32_t *bearing)
{
    if (glyph < pairs)
        return read_s16(table, (uint64_t)glyph * 4 + 2, bearing);
    return read_s16(table, (uint64_t)pairs * 4 + (uint64_t)(glyph - pairs) * 2, bearing);
}

/* Without HVAR or VVAR the phantom points of `glyf` say how an advance moves. */
static bool phantom_advance(font_face_t face, uint32_t glyph, font_scratch_t scratch, bool tall,
                            double *advance)
{
    struct point phantom[4];

    if (face->gvar.length == 0 || face->metrics.outlines != FONT_OUTLINE_GLYF)
        return false;
    scratch->point_count = 0;
    if (!glyf_points(face, glyph, scratch, phantom))
        return false;
    *advance = tall ? phantom[2].y - phantom[3].y : phantom[1].x - phantom[0].x;
    return true;
}

/* A variation may not turn a line around. */
static double not_negative(double advance)
{
    return advance > 0 ? advance : 0;
}

double font_face_advance(font_face_t face, uint32_t glyph, font_scratch_t scratch)
{
    if (glyph >= face->metrics.glyph_count)
        return 0;
    double advance = pair_advance(face->hmtx, face->wide_count, glyph);
    if (!face->moved)
        return advance;
    if (face->hvar.bytes.length != 0)
        return not_negative(advance + map_delta(&face->hvar, &face->width_map, glyph));
    (void)phantom_advance(face, glyph, scratch, false, &advance);
    return not_negative(advance);
}

double font_face_vertical_advance(font_face_t face, uint32_t glyph, font_scratch_t scratch)
{
    if (glyph >= face->metrics.glyph_count)
        return 0;
    if (face->tall_count == 0)
        return face->metrics.units_per_em;
    double advance = pair_advance(face->vmtx, face->tall_count, glyph);
    if (!face->moved)
        return advance;
    if (face->vvar.bytes.length != 0)
        return not_negative(advance + map_delta(&face->vvar, &face->height_map, glyph));
    (void)phantom_advance(face, glyph, scratch, true, &advance);
    return not_negative(advance);
}

double font_face_vertical_origin(font_face_t face, uint32_t glyph, font_scratch_t scratch)
{
    double x_min, y_min, x_max, y_max;
    int32_t origin, bearing;

    if (glyph >= face->metrics.glyph_count)
        return 0;
    if (face->vorg.length != 0 && read_s16(face->vorg, 4, &origin)) {
        uint32_t low = 0, high = 0, value;
        (void)read_u16(face->vorg, 6, &high);
        while (low < high) {
            const uint32_t middle = low + (high - low) / 2;
            if (!read_u16(face->vorg, 8 + (uint64_t)middle * 4, &value))
                break;
            if (value < glyph) {
                low = middle + 1;
            }
            else if (value > glyph) {
                high = middle;
            }
            else {
                (void)read_s16(face->vorg, 10 + (uint64_t)middle * 4, &origin);
                break;
            }
        }
        double y = origin;
        if (face->moved && face->has_origin_map)
            y += map_delta(&face->vvar, &face->origin_map, glyph);
        return y;
    }
    if (face->tall_count != 0 && pair_bearing(face->vmtx, face->tall_count, glyph, &bearing)) {
        if (face->metrics.outlines == FONT_OUTLINE_GLYF) {
            struct point phantom[4];
            scratch->point_count = 0;
            if (glyf_points(face, glyph, scratch, phantom) && scratch->point_count != 0)
                return phantom[2].y;
        }
        else if (font_face_glyph_box(face, glyph, scratch, &x_min, &y_min, &x_max, &y_max)) {
            return y_max + bearing;
        }
    }
    return face->metrics.ascent;
}
