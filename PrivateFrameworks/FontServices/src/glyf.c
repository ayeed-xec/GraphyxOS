/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/* TrueType outlines: `loca` and `glyf`, simple and composite. Instructions are never read. */

#include <math.h>
#include <string.h>

#include "face.h"

/* What is left of the limits while one glyph is put together. */
struct work {
    uint32_t components;
    uint32_t deltas;
};

enum {
    ARGUMENTS_ARE_WORDS = 0x0001,
    ARGUMENTS_ARE_OFFSETS = 0x0002,
    HAS_SCALE = 0x0008,
    MORE_COMPONENTS = 0x0020,
    HAS_TWO_SCALES = 0x0040,
    HAS_MATRIX = 0x0080,
    USE_MY_METRICS = 0x0200,
    SCALED_OFFSET = 0x0800,
    UNSCALED_OFFSET = 0x1000
};

struct component {
    uint32_t flags, glyph;
    int32_t first, second;
    double xx, xy, yx, yy; /* x' = xx x + yx y, y' = xy x + yy y */
};

static bool glyph_bytes(font_face_t face, uint32_t glyph, struct bytes *data)
{
    uint32_t start, end;

    if (face->long_offsets) {
        if (!read_u32(face->loca, (uint64_t)glyph * 4, &start) ||
            !read_u32(face->loca, (uint64_t)glyph * 4 + 4, &end))
            return false;
    }
    else {
        if (!read_u16(face->loca, (uint64_t)glyph * 2, &start) ||
            !read_u16(face->loca, (uint64_t)glyph * 2 + 2, &end))
            return false;
        start *= 2;
        end *= 2;
    }
    return start <= end && part(face->glyf, start, end - start, data);
}

/* The four points that stand for the advances and the origins. */
static void phantom_points(font_face_t face, uint32_t glyph, int32_t x_min, int32_t y_max,
                           struct point phantom[4])
{
    const struct bytes h = face->hmtx, v = face->vmtx;
    const uint32_t wide = face->wide_count, tall = face->tall_count;
    uint32_t advance = 0;
    int32_t bearing = x_min;

    memset(phantom, 0, 4 * sizeof(phantom[0]));
    (void)read_u16(h, (uint64_t)(glyph < wide ? glyph : wide - 1) * 4, &advance);
    (void)read_s16(h,
                   glyph < wide ? (uint64_t)glyph * 4 + 2
                                : (uint64_t)wide * 4 + (uint64_t)(glyph - wide) * 2,
                   &bearing);
    phantom[0].x = x_min - bearing;
    phantom[1].x = phantom[0].x + advance;

    phantom[2].y = face->file_metrics.ascent;
    advance = face->metrics.units_per_em;
    if (tall != 0) {
        bearing = 0;
        (void)read_u16(v, (uint64_t)(glyph < tall ? glyph : tall - 1) * 4, &advance);
        (void)read_s16(v,
                       glyph < tall ? (uint64_t)glyph * 4 + 2
                                    : (uint64_t)tall * 4 + (uint64_t)(glyph - tall) * 2,
                       &bearing);
        phantom[2].y = y_max + bearing;
    }
    phantom[3].y = phantom[2].y - advance;
}

static bool simple_points(font_face_t face, uint32_t glyph, struct bytes data, uint32_t contours,
                          font_scratch_t scratch, struct point phantom[4], struct work *work)
{
    uint32_t count = 0, end, instructions, flags, repeat;
    int64_t last = -1;

    for (uint32_t i = 0; i < contours; i++) {
        if (!read_u16(data, 10 + (uint64_t)i * 2, &end) || (int64_t)end <= last)
            return false;
        last = end;
    }
    count = (uint32_t)(last + 1);
    uint64_t at = 10 + (uint64_t)contours * 2;
    if (!read_u16(data, at, &instructions) || !scratch_reserve(scratch, count + 4))
        return false;
    at += 2 + (uint64_t)instructions;

    struct point *const points = scratch->points + scratch->point_count;
    for (uint32_t i = 0; i < count;) {
        if (!read_u8(data, at++, &flags))
            return false;
        repeat = 0;
        if ((flags & 8) != 0 && !read_u8(data, at++, &repeat))
            return false;
        if (repeat >= count - i)
            return false;
        for (uint32_t n = 0; n <= repeat; n++)
            points[i++].flags = (uint8_t)flags;
    }
    for (int axis = 0; axis < 2; axis++) {
        const uint32_t is_short = axis == 0 ? 2 : 4, same = axis == 0 ? 16 : 32;
        int32_t value = 0;
        for (uint32_t i = 0; i < count; i++) {
            uint32_t byte;
            int32_t step = 0;
            if ((points[i].flags & is_short) != 0) {
                if (!read_u8(data, at++, &byte))
                    return false;
                step = (points[i].flags & same) != 0 ? (int32_t)byte : -(int32_t)byte;
            }
            else if ((points[i].flags & same) == 0) {
                if (!read_s16(data, at, &step))
                    return false;
                at += 2;
            }
            value += step;
            if (axis == 0)
                points[i].x = value;
            else
                points[i].y = value;
        }
    }
    for (uint32_t i = 0; i < count; i++)
        points[i].flags &= POINT_ON;
    for (uint32_t i = 0; i < contours; i++) {
        if (!read_u16(data, 10 + (uint64_t)i * 2, &end) || end >= count)
            return false;
        points[end].flags |= POINT_END;
    }

    memcpy(points + count, phantom, 4 * sizeof(phantom[0]));
    if (!gvar_apply(face, glyph, scratch, points, count + 4, true, &work->deltas))
        return false;
    memcpy(phantom, points + count, 4 * sizeof(phantom[0]));
    scratch->point_count += count;
    return true;
}

static bool component_read(struct bytes data, uint64_t *at, struct component *c)
{
    int32_t scale[4] = {0x4000, 0, 0, 0x4000};
    uint32_t first, second;

    if (!read_u16(data, *at, &c->flags) || !read_u16(data, *at + 2, &c->glyph))
        return false;
    *at += 4;
    const bool offsets = (c->flags & ARGUMENTS_ARE_OFFSETS) != 0;
    if ((c->flags & ARGUMENTS_ARE_WORDS) != 0) {
        if (!read_u16(data, *at, &first) || !read_u16(data, *at + 2, &second))
            return false;
        *at += 4;
        c->first = offsets ? signed16(first) : (int32_t)first;
        c->second = offsets ? signed16(second) : (int32_t)second;
    }
    else {
        if (!read_u8(data, *at, &first) || !read_u8(data, *at + 1, &second))
            return false;
        *at += 2;
        c->first = offsets ? signed8(first) : (int32_t)first;
        c->second = offsets ? signed8(second) : (int32_t)second;
    }
    if ((c->flags & HAS_SCALE) != 0) {
        if (!read_s16(data, *at, &scale[0]))
            return false;
        scale[3] = scale[0];
        *at += 2;
    }
    else if ((c->flags & HAS_TWO_SCALES) != 0) {
        if (!read_s16(data, *at, &scale[0]) || !read_s16(data, *at + 2, &scale[3]))
            return false;
        *at += 4;
    }
    else if ((c->flags & HAS_MATRIX) != 0) {
        for (uint32_t i = 0; i < 4; i++) {
            if (!read_s16(data, *at + (uint64_t)i * 2, &scale[i]))
                return false;
        }
        *at += 8;
    }
    c->xx = scale[0] / 16384.0;
    c->xy = scale[1] / 16384.0;
    c->yx = scale[2] / 16384.0;
    c->yy = scale[3] / 16384.0;
    return true;
}

static bool load(font_face_t face, uint32_t glyph, font_scratch_t scratch, uint32_t depth,
                 struct work *work, struct point phantom[4]);

/* Puts the points from `start` on where the component wants them. */
static bool component_place(font_scratch_t scratch, uint32_t parent, uint32_t start,
                            const struct component *c, double x, double y)
{
    struct point *const points = scratch->points;
    const uint32_t count = scratch->point_count;

    if ((c->flags & (HAS_SCALE | HAS_TWO_SCALES | HAS_MATRIX)) != 0) {
        for (uint32_t i = start; i < count; i++) {
            const double px = points[i].x, py = points[i].y;
            points[i].x = px * c->xx + py * c->yx;
            points[i].y = px * c->xy + py * c->yy;
        }
        if ((c->flags & (SCALED_OFFSET | UNSCALED_OFFSET)) == SCALED_OFFSET) {
            x *= sqrt(c->xx * c->xx + c->xy * c->xy);
            y *= sqrt(c->yx * c->yx + c->yy * c->yy);
        }
    }
    if ((c->flags & ARGUMENTS_ARE_OFFSETS) == 0) {
        /* Point `second` of the component goes onto point `first` of what is there. */
        if ((uint32_t)c->first >= start - parent || (uint32_t)c->second >= count - start)
            return false;
        const struct point *const to = &points[parent + (uint32_t)c->first];
        const struct point *const from = &points[start + (uint32_t)c->second];
        x = to->x - from->x;
        y = to->y - from->y;
    }
    for (uint32_t i = start; i < count; i++) {
        points[i].x += x;
        points[i].y += y;
    }
    return true;
}

/*
 * The offsets of the components lie on the point array below the points of the
 * components while those are made, because gvar moves them as if they were points.
 */
static bool composite_points(font_face_t face, uint32_t glyph, struct bytes data,
                             font_scratch_t scratch, uint32_t depth, struct work *work,
                             struct point phantom[4])
{
    const uint32_t base = scratch->point_count;
    struct component c;
    uint32_t count = 0;
    uint64_t at = 10;

    do {
        if (work->components == 0 || !component_read(data, &at, &c) || !scratch_reserve(scratch, 1))
            return false;
        work->components--;
        const bool offsets = (c.flags & ARGUMENTS_ARE_OFFSETS) != 0;
        scratch->points[scratch->point_count++] =
            (struct point){offsets ? c.first : 0, offsets ? c.second : 0, 0};
        count++;
    } while ((c.flags & MORE_COMPONENTS) != 0);
    if (!scratch_reserve(scratch, 4))
        return false;
    memcpy(scratch->points + scratch->point_count, phantom, 4 * sizeof(phantom[0]));
    if (!gvar_apply(face, glyph, scratch, scratch->points + base, count + 4, false, &work->deltas))
        return false;
    memcpy(phantom, scratch->points + scratch->point_count, 4 * sizeof(phantom[0]));

    const uint32_t parent = scratch->point_count;
    at = 10;
    for (uint32_t i = 0; i < count; i++) {
        struct point own[4];
        const uint32_t start = scratch->point_count;
        if (!component_read(data, &at, &c) || !load(face, c.glyph, scratch, depth + 1, work, own))
            return false;
        const struct point offset = scratch->points[base + i];
        if (!component_place(scratch, parent, start, &c, offset.x, offset.y))
            return false;
        if ((c.flags & USE_MY_METRICS) != 0)
            memcpy(phantom, own, sizeof(own));
    }
    memmove(scratch->points + base, scratch->points + parent,
            (size_t)(scratch->point_count - parent) * sizeof(struct point));
    scratch->point_count -= count;
    return true;
}

static bool load(font_face_t face, uint32_t glyph, font_scratch_t scratch, uint32_t depth,
                 struct work *work, struct point phantom[4])
{
    struct bytes data;
    int32_t contours, x_min, y_max;

    if (depth > MAX_COMPONENT_DEPTH || glyph >= face->metrics.glyph_count ||
        !glyph_bytes(face, glyph, &data))
        return false;
    if (data.length == 0) {
        phantom_points(face, glyph, 0, 0, phantom);
        /* An empty glyph has a bearing but nothing that it is the bearing of. */
        phantom[1].x -= phantom[0].x;
        phantom[0].x = 0;
        return gvar_apply(face, glyph, scratch, phantom, 4, false, &work->deltas);
    }
    if (!read_s16(data, 0, &contours) || !read_s16(data, 2, &x_min) || !read_s16(data, 8, &y_max))
        return false;
    phantom_points(face, glyph, x_min, y_max, phantom);
    if (contours < 0)
        return composite_points(face, glyph, data, scratch, depth, work, phantom);
    if (contours == 0)
        return gvar_apply(face, glyph, scratch, phantom, 4, false, &work->deltas);
    return simple_points(face, glyph, data, (uint32_t)contours, scratch, phantom, work);
}

bool glyf_points(font_face_t face, uint32_t glyph, font_scratch_t scratch, struct point phantom[4])
{
    struct work work = {MAX_COMPONENTS, MAX_TUPLE_POINTS};

    if (!load(face, glyph, scratch, 0, &work, phantom))
        return false;
    /* The left side bearing of `hmtx` decides where a glyph stands, not its xMin. */
    const double shift = phantom[0].x;
    for (uint32_t i = 0; shift != 0 && i < scratch->point_count; i++)
        scratch->points[i].x -= shift;
    return true;
}

static void send_contour(const struct point *points, uint32_t count,
                         const struct font_outline_sink *sink, void *context)
{
    /* One point has no area; fonts use such contours as anchors. */
    if (count < 2)
        return;

    uint32_t first = 0, left = count;
    double start_x, start_y;
    if ((points[0].flags & POINT_ON) != 0) {
        first = 1;
        left--;
        start_x = points[0].x;
        start_y = points[0].y;
    }
    else if ((points[count - 1].flags & POINT_ON) != 0) {
        left--;
        start_x = points[count - 1].x;
        start_y = points[count - 1].y;
    }
    else {
        start_x = (points[0].x + points[count - 1].x) / 2;
        start_y = (points[0].y + points[count - 1].y) / 2;
    }
    sink->move(context, start_x, start_y);

    const struct point *control = NULL;
    for (uint32_t i = first; i < first + left; i++) {
        const struct point *const p = &points[i];
        if ((p->flags & POINT_ON) != 0) {
            if (control != NULL)
                sink->quad(context, control->x, control->y, p->x, p->y);
            else
                sink->line(context, p->x, p->y);
            control = NULL;
            continue;
        }
        if (control != NULL)
            sink->quad(context, control->x, control->y, (control->x + p->x) / 2,
                       (control->y + p->y) / 2);
        control = p;
    }
    if (control != NULL)
        sink->quad(context, control->x, control->y, start_x, start_y);
    sink->close(context);
}

void glyf_send(font_scratch_t scratch, const struct font_outline_sink *sink, void *context)
{
    uint32_t start = 0;

    for (uint32_t i = 0; i < scratch->point_count; i++) {
        if ((scratch->points[i].flags & POINT_END) == 0)
            continue;
        send_contour(scratch->points + start, i + 1 - start, sink, context);
        start = i + 1;
    }
}
