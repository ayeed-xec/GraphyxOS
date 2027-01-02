/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/* Variable fonts: `fvar`, `avar` version 1, item variation stores, `MVAR` and `gvar`. */

#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "face.h"

enum { AXIS_BYTES = 20 };

/* ---- Axes ---- */

bool axes_open(font_face_t face)
{
    struct bytes fvar;
    uint32_t major, offset, axes, axis_size, instances, instance_size;

    if (!face_table(face, FONT_TAG('f', 'v', 'a', 'r'), &fvar))
        return true;
    if (!read_u16(fvar, 0, &major) || major != 1 || !read_u16(fvar, 4, &offset) ||
        !read_u16(fvar, 8, &axes) || !read_u16(fvar, 10, &axis_size) ||
        !read_u16(fvar, 12, &instances) || !read_u16(fvar, 14, &instance_size) || axes == 0 ||
        axes > MAX_AXES || axis_size != AXIS_BYTES || instance_size < 4 + axes * 4 ||
        !part(fvar, offset, (uint64_t)axes * AXIS_BYTES, &face->axes) ||
        !part(fvar, (uint64_t)offset + (uint64_t)axes * AXIS_BYTES,
              (uint64_t)instances * instance_size, &face->instances))
        return false;
    face->axis_count = axes;
    face->instance_count = instances;
    face->instance_size = instance_size;
    for (uint32_t i = 0; i < axes; i++) {
        struct font_axis axis;
        if (!font_face_axis(face, i, &axis) || axis.minimum > axis.initial ||
            axis.initial > axis.maximum)
            return false;
        face->values[i] = axis.initial;
    }

    struct bytes gvar;
    uint32_t count, shared, shared_offset, glyphs, long_offsets, data;
    if (face_table(face, FONT_TAG('g', 'v', 'a', 'r'), &gvar) && read_u16(gvar, 4, &count) &&
        count == axes && read_u16(gvar, 6, &shared) && read_u32(gvar, 8, &shared_offset) &&
        read_u16(gvar, 12, &glyphs) && read_u16(gvar, 14, &long_offsets) &&
        read_u32(gvar, 16, &data) &&
        has(gvar, 20, ((uint64_t)glyphs + 1) * ((long_offsets & 1) != 0 ? 4 : 2)) &&
        has(gvar, shared_offset, (uint64_t)shared * axes * 2) && has(gvar, data, 0)) {
        face->gvar = gvar;
        face->shared_tuple_count = shared;
    }
    return true;
}

uint32_t font_face_axis_count(font_face_t face)
{
    return face->axis_count;
}

bool font_face_axis(font_face_t face, uint32_t index, struct font_axis *axis)
{
    const uint64_t at = (uint64_t)index * AXIS_BYTES;
    uint32_t flags, name;

    if (index >= face->axis_count || !read_u32(face->axes, at, &axis->tag) ||
        !read_fixed(face->axes, at + 4, &axis->minimum) ||
        !read_fixed(face->axes, at + 8, &axis->initial) ||
        !read_fixed(face->axes, at + 12, &axis->maximum) ||
        !read_u16(face->axes, at + 16, &flags) || !read_u16(face->axes, at + 18, &name))
        return false;
    axis->value = face->values[index];
    axis->name = (uint16_t)name;
    axis->hidden = (flags & 1) != 0;
    return true;
}

uint32_t font_face_instance_count(font_face_t face)
{
    return face->instance_count;
}

bool font_face_instance(font_face_t face, uint32_t index, uint16_t *name, uint16_t *postscript_name,
                        double *values, size_t count)
{
    struct bytes record;
    uint32_t id, postscript = 0xFFFF;

    if (index >= face->instance_count ||
        !part(face->instances, (uint64_t)index * face->instance_size, face->instance_size,
              &record) ||
        !read_u16(record, 0, &id))
        return false;
    for (size_t i = 0; i < count && i < face->axis_count; i++) {
        if (!read_fixed(record, 4 + i * 4, &values[i]))
            return false;
    }
    (void)read_u16(record, 4 + (uint64_t)face->axis_count * 4, &postscript);
    *name = (uint16_t)id;
    *postscript_name = (uint16_t)postscript;
    return true;
}

/* The avar map of one axis, which starts at *at; moves *at past it. */
static bool segment_map(struct bytes avar, uint64_t *at, double *place)
{
    uint32_t pairs;
    int32_t from, to, last_from = 0, last_to = 0;
    const uint64_t first = *at + 2;
    bool done = false;

    if (!read_u16(avar, *at, &pairs) || !has(avar, first, (uint64_t)pairs * 4))
        return false;
    *at = first + (uint64_t)pairs * 4;
    for (uint32_t i = 0; i < pairs && !done; i++) {
        if (!read_s16(avar, first + (uint64_t)i * 4, &from) ||
            !read_s16(avar, first + (uint64_t)i * 4 + 2, &to))
            return false;
        const double x = *place * 16384.0;
        if (x <= from) {
            if (i == 0 || from == last_from)
                *place = (x + to - from) / 16384.0;
            else
                *place =
                    (last_to + (x - last_from) * (to - last_to) / (from - last_from)) / 16384.0;
            done = true;
        }
        last_from = from;
        last_to = to;
    }
    if (!done && pairs != 0)
        *place += (double)(last_to - last_from) / 16384.0;
    return true;
}

void axes_move(font_face_t face, const double *values, size_t count)
{
    struct bytes avar;
    uint32_t major = 0, axes = 0;
    uint64_t at = 8;
    const bool mapped = face_table(face, FONT_TAG('a', 'v', 'a', 'r'), &avar) &&
                        read_u16(avar, 0, &major) && major == 1 && read_u16(avar, 6, &axes) &&
                        axes == face->axis_count;
    bool sound = mapped;

    face->moved = false;
    for (uint32_t i = 0; i < face->axis_count; i++) {
        struct font_axis axis;
        if (!font_face_axis(face, i, &axis))
            return;
        /* The comparisons also send a value that is not a number to the default. */
        double value = i < count ? values[i] : axis.initial;
        if (!(value == value))
            value = axis.initial;
        value = value < axis.minimum ? axis.minimum : value > axis.maximum ? axis.maximum : value;
        double place = 0;
        if (value < axis.initial)
            place = -(axis.initial - value) / (axis.initial - axis.minimum);
        else if (value > axis.initial)
            place = (value - axis.initial) / (axis.maximum - axis.initial);
        sound = sound && segment_map(avar, &at, &place);
        place = place < -1 ? -1 : place > 1 ? 1 : place;
        face->values[i] = value;
        face->place[i] = floor(place * 16384.0 + 0.5) / 16384.0;
        face->moved = face->moved || face->place[i] != 0;
    }
}

/* ---- Item variation stores ---- */

bool store_open(struct bytes table, uint32_t axis_count, struct variation_store *store)
{
    uint32_t format, offset, axes, regions, count;
    struct bytes from, list;

    if (!read_u16(table, 0, &format) || format != 1 || !read_u32(table, 2, &offset) ||
        !read_u16(table, 6, &count) || !has(table, 8, (uint64_t)count * 4) ||
        !rest(table, offset, &from) || !read_u16(from, 0, &axes) || axes != axis_count ||
        !read_u16(from, 2, &regions) || regions > MAX_REGIONS ||
        !part(from, 4, (uint64_t)regions * axes * 6, &list))
        return false;
    *store = (struct variation_store){
        .bytes = table, .regions = list, .region_count = regions, .data_count = count};
    return true;
}

/* How much one axis lets through of a region from start over peak to end. */
static double axis_share(double at, double start, double peak, double end)
{
    if (peak == 0 || at == peak || start > peak || peak > end || (start < 0 && end > 0))
        return 1;
    if (at <= start || at >= end)
        return 0;
    return at < peak ? (at - start) / (peak - start) : (end - at) / (end - peak);
}

static double region_share(const struct variation_store *store, uint32_t region,
                           const double *place, uint32_t axis_count)
{
    double share = 1;

    for (uint32_t i = 0; i < axis_count && share != 0; i++) {
        const uint64_t at = ((uint64_t)region * axis_count + i) * 6;
        int32_t start, peak, end;
        if (!read_s16(store->regions, at, &start) || !read_s16(store->regions, at + 2, &peak) ||
            !read_s16(store->regions, at + 4, &end))
            return 0;
        share *= axis_share(place[i], start / 16384.0, peak / 16384.0, end / 16384.0);
    }
    return share;
}

bool store_move(struct variation_store *store, const double *place, uint32_t axis_count)
{
    if (store->region_count == 0)
        return true;
    store->shares = malloc(store->region_count * sizeof(double));
    if (store->shares == NULL)
        return false;
    for (uint32_t i = 0; i < store->region_count; i++)
        store->shares[i] = region_share(store, i, place, axis_count);
    return true;
}

double store_region(const struct variation_store *store, uint32_t region)
{
    return store->shares != NULL && region < store->region_count ? store->shares[region] : 0;
}

bool store_data(const struct variation_store *store, uint32_t outer, struct bytes *data)
{
    uint32_t offset;
    return outer < store->data_count && read_u32(store->bytes, 8 + (uint64_t)outer * 4, &offset) &&
           offset != 0 && rest(store->bytes, offset, data);
}

double store_delta(const struct variation_store *store, uint32_t outer, uint32_t inner)
{
    struct bytes data, row;
    uint32_t items, words, regions, region;
    double sum = 0;

    if (!store_data(store, outer, &data) || !read_u16(data, 0, &items) ||
        !read_u16(data, 2, &words) || !read_u16(data, 4, &regions) || inner >= items ||
        regions > MAX_REGIONS)
        return 0;
    /* The first `words` numbers of a row are of the larger size. */
    const uint32_t large = (words & 0x8000) != 0 ? 4 : 2, small = large / 2;
    words &= 0x7FFF;
    if (words > regions)
        return 0;
    const uint64_t size = (uint64_t)words * large + (uint64_t)(regions - words) * small;
    if (!part(data, 6 + (uint64_t)regions * 2 + inner * size, size, &row))
        return 0;

    uint64_t at = 0;
    for (uint32_t i = 0; i < regions; i++) {
        const uint32_t width = i < words ? large : small;
        uint32_t raw;
        int32_t number;
        double delta;
        if (width == 4) {
            if (!read_u32(row, at, &raw))
                return 0;
            delta = (double)signed32(raw);
        }
        else {
            if (!(width == 2 ? read_s16(row, at, &number) : read_s8(row, at, &number)))
                return 0;
            delta = number;
        }
        at += width;
        if (delta != 0 && read_u16(data, 6 + (uint64_t)i * 2, &region))
            sum += delta * store_region(store, region);
    }
    return sum;
}

bool map_open(struct bytes table, struct delta_map *map)
{
    uint32_t format, entry, count, short_count;
    struct bytes entries;

    if (!read_u8(table, 0, &format) || format > 1 || !read_u8(table, 1, &entry))
        return false;
    if (format == 0) {
        if (!read_u16(table, 2, &short_count))
            return false;
        count = short_count;
    }
    else if (!read_u32(table, 2, &count)) {
        return false;
    }
    const uint32_t size = ((entry >> 4) & 3) + 1;
    if (count == 0 || !part(table, format == 0 ? 4 : 6, (uint64_t)count * size, &entries))
        return false;
    *map = (struct delta_map){
        .entries = entries, .count = count, .entry_size = size, .inner_bits = (entry & 15) + 1};
    return true;
}

double map_delta(const struct variation_store *store, const struct delta_map *map, uint32_t glyph)
{
    if (map->count == 0)
        return store_delta(store, 0, glyph);
    /* Glyphs past the end use the last entry. */
    const uint32_t index = glyph < map->count ? glyph : map->count - 1;
    uint32_t entry = 0, byte;
    for (uint32_t i = 0; i < map->entry_size; i++) {
        if (!read_u8(map->entries, (uint64_t)index * map->entry_size + i, &byte))
            return 0;
        entry = entry << 8 | byte;
    }
    return store_delta(store, entry >> map->inner_bits, entry & ((1U << map->inner_bits) - 1));
}

/* ---- MVAR: the numbers of the whole face ---- */

bool metrics_vary(font_face_t face)
{
    struct font_metrics *const m = &face->metrics;
    const struct {
        uint32_t tag;
        double *number;
    } numbers[] = {
        {FONT_TAG('h', 'a', 's', 'c'), &m->ascent},
        {FONT_TAG('h', 'd', 's', 'c'), &m->descent},
        {FONT_TAG('h', 'l', 'g', 'p'), &m->leading},
        {FONT_TAG('c', 'p', 'h', 't'), &m->cap_height},
        {FONT_TAG('x', 'h', 'g', 't'), &m->x_height},
        {FONT_TAG('u', 'n', 'd', 'o'), &m->underline_position},
        {FONT_TAG('u', 'n', 'd', 's'), &m->underline_thickness},
    };
    struct variation_store store;
    struct bytes mvar, from;
    uint32_t size, count, offset, tag, outer, inner;

    if (!face_table(face, FONT_TAG('M', 'V', 'A', 'R'), &mvar) || !read_u16(mvar, 6, &size) ||
        size < 8 || !read_u16(mvar, 8, &count) || !read_u16(mvar, 10, &offset) || offset == 0 ||
        !rest(mvar, offset, &from) || !store_open(from, face->axis_count, &store))
        return true;
    if (!store_move(&store, face->place, face->axis_count))
        return false;
    for (size_t n = 0; n < sizeof(numbers) / sizeof(numbers[0]); n++) {
        for (uint32_t i = 0; i < count; i++) {
            const uint64_t at = 12 + (uint64_t)i * size;
            if (!read_u32(mvar, at, &tag) || !read_u16(mvar, at + 4, &outer) ||
                !read_u16(mvar, at + 6, &inner))
                break;
            if (tag == numbers[n].tag) {
                *numbers[n].number += store_delta(&store, outer, inner);
                break;
            }
        }
    }
    free(store.shares);
    return true;
}

/* ---- gvar: the points of a glyph ---- */

static bool deltas_reserve(font_scratch_t scratch, uint32_t count)
{
    if (count <= scratch->delta_room)
        return true;
    free(scratch->deltas);
    free(scratch->tuple);
    free(scratch->touched);
    free(scratch->numbers);
    scratch->delta_room = 0;
    const size_t room = count < 256 ? 256 : count;
    scratch->deltas = malloc(room * 2 * sizeof(double));
    scratch->tuple = malloc(room * 2 * sizeof(double));
    scratch->touched = malloc(room);
    scratch->numbers = malloc(room * sizeof(uint32_t));
    if (scratch->deltas == NULL || scratch->tuple == NULL || scratch->touched == NULL ||
        scratch->numbers == NULL)
        return false;
    scratch->delta_room = (uint32_t)room;
    return true;
}

/* Packed point numbers. *used is 0 when the tuple is about every point. */
static bool numbers_read(struct bytes data, uint64_t *at, uint32_t *numbers, uint32_t room,
                         uint32_t *used)
{
    uint32_t count, low, control, step, number = 0, filled = 0;

    if (!read_u8(data, (*at)++, &count))
        return false;
    if ((count & 0x80) != 0) {
        if (!read_u8(data, (*at)++, &low))
            return false;
        count = (count & 0x7F) << 8 | low;
    }
    *used = count;
    if (count > room)
        return false;
    while (filled < count) {
        if (!read_u8(data, (*at)++, &control))
            return false;
        for (uint32_t run = (control & 0x7F) + 1; run != 0; run--) {
            if (filled == count)
                return false;
            if ((control & 0x80) != 0) {
                if (!read_u16(data, *at, &step))
                    return false;
                *at += 2;
            }
            else if (!read_u8(data, (*at)++, &step)) {
                return false;
            }
            number += step;
            numbers[filled++] = number;
        }
    }
    return true;
}

/* Packed deltas: number i goes to values[2 * place of i]. */
static bool deltas_read(struct bytes data, uint64_t *at, const uint32_t *numbers, uint32_t count,
                        double *values, uint32_t points)
{
    uint32_t control, filled = 0;

    while (filled < count) {
        if (!read_u8(data, (*at)++, &control))
            return false;
        for (uint32_t run = (control & 0x3F) + 1; run != 0; run--) {
            int32_t delta = 0;
            if (filled == count)
                return false;
            if ((control & 0x80) == 0) {
                const bool wide = (control & 0x40) != 0;
                if (!(wide ? read_s16(data, *at, &delta) : read_s8(data, *at, &delta)))
                    return false;
                *at += wide ? 2 : 1;
            }
            const uint32_t point = numbers != NULL ? numbers[filled] : filled;
            if (point < points)
                values[(size_t)point * 2] = delta;
            filled++;
        }
    }
    return true;
}

/* The delta of a point that a tuple leaves out, between two that it names. */
static double between(double at, double a, double b, double delta_a, double delta_b)
{
    if (a > b) {
        const double swap = a, swap_delta = delta_a;
        a = b;
        b = swap;
        delta_a = delta_b;
        delta_b = swap_delta;
    }
    if (a == b)
        return delta_a == delta_b ? delta_a : 0;
    if (at <= a)
        return delta_a;
    if (at >= b)
        return delta_b;
    return delta_a + (at - a) * (delta_b - delta_a) / (b - a);
}

static void fill_points(const struct point *points, double *tuple, uint32_t a, uint32_t b,
                        uint32_t from, uint32_t to)
{
    for (uint32_t i = from; i < to; i++) {
        tuple[(size_t)i * 2] = between(points[i].x, points[a].x, points[b].x, tuple[(size_t)a * 2],
                                       tuple[(size_t)b * 2]);
        tuple[(size_t)i * 2 + 1] = between(points[i].y, points[a].y, points[b].y,
                                           tuple[(size_t)a * 2 + 1], tuple[(size_t)b * 2 + 1]);
    }
}

static void fill_contours(const struct point *points, uint32_t count, double *tuple,
                          const uint8_t *touched)
{
    uint32_t start = 0;

    for (uint32_t end = 0; end < count; end++) {
        if ((points[end].flags & POINT_END) == 0)
            continue;
        uint32_t first = start;
        while (first <= end && touched[first] == 0)
            first++;
        if (first <= end) {
            uint32_t last = first;
            for (uint32_t i = first + 1; i <= end; i++) {
                if (touched[i] == 0)
                    continue;
                fill_points(points, tuple, last, i, last + 1, i);
                last = i;
            }
            /* Around the end of the contour, back to its first named point. */
            fill_points(points, tuple, last, first, last + 1, end + 1);
            fill_points(points, tuple, last, first, start, first);
        }
        start = end + 1;
    }
}

static bool tuple_share(font_face_t face, struct bytes data, uint64_t *at, uint32_t index,
                        double *share)
{
    const uint32_t axes = face->axis_count;
    const uint64_t size = (uint64_t)axes * 2;
    struct bytes peaks, starts = {0}, ends = {0};
    uint32_t shared;

    if ((index & 0x8000) != 0) {
        if (!part(data, *at, size, &peaks))
            return false;
        *at += size;
    }
    else if ((index & 0xFFF) >= face->shared_tuple_count || !read_u32(face->gvar, 8, &shared) ||
             !part(face->gvar, shared + (index & 0xFFF) * size, size, &peaks)) {
        return false;
    }
    if ((index & 0x4000) != 0) {
        if (!part(data, *at, size, &starts) || !part(data, *at + size, size, &ends))
            return false;
        *at += size * 2;
    }
    *share = 1;
    for (uint32_t i = 0; i < axes && *share != 0; i++) {
        int32_t peak, start, end;
        if (!read_s16(peaks, (uint64_t)i * 2, &peak))
            return false;
        start = peak < 0 ? peak : 0;
        end = peak > 0 ? peak : 0;
        if ((index & 0x4000) != 0 &&
            (!read_s16(starts, (uint64_t)i * 2, &start) || !read_s16(ends, (uint64_t)i * 2, &end)))
            return false;
        *share *= axis_share(face->place[i], start / 16384.0, peak / 16384.0, end / 16384.0);
    }
    return true;
}

static bool glyph_deltas(font_face_t face, uint32_t glyph, struct bytes *data)
{
    uint32_t count, flags, array, start, end;

    data->length = 0;
    if (!read_u16(face->gvar, 12, &count) || !read_u16(face->gvar, 14, &flags) ||
        !read_u32(face->gvar, 16, &array))
        return false;
    if (glyph >= count)
        return true;
    if ((flags & 1) != 0) {
        if (!read_u32(face->gvar, 20 + (uint64_t)glyph * 4, &start) ||
            !read_u32(face->gvar, 24 + (uint64_t)glyph * 4, &end))
            return false;
    }
    else {
        if (!read_u16(face->gvar, 20 + (uint64_t)glyph * 2, &start) ||
            !read_u16(face->gvar, 22 + (uint64_t)glyph * 2, &end))
            return false;
        start *= 2;
        end *= 2;
    }
    return start <= end && part(face->gvar, (uint64_t)array + start, end - start, data);
}

bool gvar_apply(font_face_t face, uint32_t glyph, font_scratch_t scratch, struct point *points,
                uint32_t count, bool contours, uint32_t *budget)
{
    struct bytes data;
    uint32_t tuples, offset, shared_count = 0;

    if (!face->moved || face->gvar.length == 0)
        return true;
    if (!glyph_deltas(face, glyph, &data))
        return false;
    if (data.length == 0)
        return true;
    if (!read_u16(data, 0, &tuples) || !read_u16(data, 2, &offset) ||
        !deltas_reserve(scratch, count))
        return false;
    memset(scratch->deltas, 0, (size_t)count * 2 * sizeof(double));

    uint64_t body = offset, header = 4;
    const bool shared = (tuples & 0x8000) != 0;
    const uint64_t shared_at = body;
    if (shared && !numbers_read(data, &body, scratch->numbers, count, &shared_count))
        return false;

    for (uint32_t i = 0; i < (tuples & 0xFFF); i++) {
        uint32_t size, index, named = shared_count;
        double share;
        if (!read_u16(data, header, &size) || !read_u16(data, header + 2, &index))
            return false;
        header += 4;
        /* A tuple that has no share here still costs a look at every axis. */
        if (*budget < face->axis_count)
            return false;
        *budget -= face->axis_count;
        if (!tuple_share(face, data, &header, index, &share))
            return false;
        struct bytes tuple;
        if (!part(data, body, size, &tuple))
            return false;
        body += size;
        if (share == 0)
            continue;

        uint64_t at = 0, again = shared_at;
        if ((index & 0x2000) != 0) {
            if (!numbers_read(tuple, &at, scratch->numbers, count, &named))
                return false;
        }
        else if (!shared) {
            named = 0;
        }
        else if (!numbers_read(data, &again, scratch->numbers, count, &named)) {
            return false; /* read again, because a tuple's own numbers may have replaced them */
        }
        const uint32_t used = named != 0 ? named : count;
        const uint32_t *const numbers = named != 0 ? scratch->numbers : NULL;
        if (*budget < count)
            return false;
        *budget -= count;
        memset(scratch->tuple, 0, (size_t)count * 2 * sizeof(double));
        if (!deltas_read(tuple, &at, numbers, used, scratch->tuple, count) ||
            !deltas_read(tuple, &at, numbers, used, scratch->tuple + 1, count))
            return false;
        if (numbers != NULL && contours) {
            memset(scratch->touched, 0, count);
            for (uint32_t n = 0; n < used; n++) {
                if (numbers[n] < count)
                    scratch->touched[numbers[n]] = 1;
            }
            fill_contours(points, count, scratch->tuple, scratch->touched);
        }
        for (size_t n = 0; n < (size_t)count * 2; n++)
            scratch->deltas[n] += scratch->tuple[n] * share;
    }
    for (uint32_t i = 0; i < count; i++) {
        points[i].x += scratch->deltas[(size_t)i * 2];
        points[i].y += scratch->deltas[(size_t)i * 2 + 1];
    }
    return true;
}
