/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * CFF and CFF2 outlines: Adobe Technical Notes 5176 and 5177, and the CFF2
 * chapter of OpenType. Hints are counted, because the length of a mask depends
 * on them, and dropped.
 */

#include <math.h>
#include <string.h>

#include "face.h"

enum {
    MAX_DICT_NUMBERS = MAX_CFF2_STACK,
    MAX_TRANSIENT = 32 /* the storage of put and get */
};

/* ---- INDEX ---- */

/* *after is where the next structure starts. */
static bool index_open(struct bytes table, uint64_t at, bool two, struct cff_index *index,
                       uint64_t *after)
{
    const uint64_t head = two ? 4 : 2;
    uint32_t end = 0;

    *index = (struct cff_index){0};
    if (!(two ? read_u32(table, at, &index->count) : read_u16(table, at, &index->count)))
        return false;
    if (index->count == 0) {
        *after = at + head;
        return true;
    }
    if (!read_u8(table, at + head, &index->offset_size) || index->offset_size < 1 ||
        index->offset_size > 4 ||
        !part(table, at + head + 1, ((uint64_t)index->count + 1) * index->offset_size,
              &index->offsets))
        return false;
    for (uint32_t i = 0; i < index->offset_size; i++)
        end = end << 8 | index->offsets.at[(uint64_t)index->count * index->offset_size + i];
    const uint64_t data = at + head + 1 + index->offsets.length;
    *after = data + end - 1;
    return end != 0 && part(table, data, (uint64_t)end - 1, &index->data);
}

static bool index_get(const struct cff_index *index, uint32_t i, struct bytes *item)
{
    struct bytes pair;
    uint32_t start = 0, end = 0;

    if (i >= index->count || !part(index->offsets, (uint64_t)i * index->offset_size,
                                   (uint64_t)index->offset_size * 2, &pair))
        return false;
    for (uint32_t n = 0; n < index->offset_size; n++) {
        start = start << 8 | pair.at[n];
        end = end << 8 | pair.at[index->offset_size + n];
    }
    return start != 0 && start <= end && part(index->data, (uint64_t)start - 1, end - start, item);
}

/* ---- DICT ---- */

struct dict {
    uint32_t charset, encoding, charstrings, private_size, private_offset, fonts, select, store;
    double matrix[6];
    bool has_matrix, by_cid;
    /* of a Private DICT */
    uint32_t subroutines, store_index;
    double stem_v;
};

static const double powers[] = {1e0,  1e1,  1e2,  1e3,  1e4,  1e5,  1e6,  1e7,
                                1e8,  1e9,  1e10, 1e11, 1e12, 1e13, 1e14, 1e15,
                                1e16, 1e17, 1e18, 1e19, 1e20, 1e21, 1e22};

/* A real number of a DICT: decimal digits, a point and an exponent in half bytes. */
static bool real_read(struct bytes dict, uint64_t *at, double *value)
{
    double digits = 0;
    int32_t scale = 0, exponent = 0, exponent_sign = 1;
    uint32_t byte, kept = 0;
    bool negative = false, fraction = false, in_exponent = false;

    for (;;) {
        if (!read_u8(dict, (*at)++, &byte))
            return false;
        for (int shift = 4; shift >= 0; shift -= 4) {
            const uint32_t half = (byte >> shift) & 15;
            if (half <= 9 && in_exponent) {
                if (exponent < 1000)
                    exponent = exponent * 10 + (int32_t)half;
            }
            else if (half <= 9) {
                /* 15 digits are exact in a double; later ones change nothing that shows. */
                if (kept < 15) {
                    digits = digits * 10 + half;
                    kept += digits != 0;
                    scale -= fraction;
                }
                else {
                    scale += !fraction;
                }
            }
            else if (half == 10) {
                fraction = true;
            }
            else if (half == 11 || half == 12) {
                in_exponent = true;
                exponent_sign = half == 12 ? -1 : 1;
            }
            else if (half == 14) {
                negative = true;
            }
            else if (half == 15) {
                scale += exponent * exponent_sign;
                if (scale > 22 || scale < -40)
                    digits = digits == 0 || scale < 0 ? 0 : 1e22;
                else if (scale >= 0)
                    digits *= powers[scale];
                else if (scale >= -22)
                    digits /= powers[-scale];
                else
                    digits = digits / powers[22] / powers[-scale - 22];
                *value = negative ? -digits : digits;
                return true;
            }
            else {
                return false;
            }
        }
    }
}

static uint32_t as_offset(double value)
{
    return value >= 0 && value <= 4294967295.0 ? (uint32_t)value : 0;
}

static void dict_operator(struct dict *d, uint32_t op, const double *n, uint32_t count)
{
    const double last = count != 0 ? n[count - 1] : 0;

    switch (op) {
    case 11: /* StdVW */
        d->stem_v = last;
        break;
    case 15:
        d->charset = as_offset(last);
        break;
    case 17:
        d->charstrings = as_offset(last);
        break;
    case 18:
        if (count >= 2) {
            d->private_size = as_offset(n[count - 2]);
            d->private_offset = as_offset(last);
        }
        break;
    case 19:
        d->subroutines = as_offset(last);
        break;
    case 22:
        d->store_index = as_offset(last);
        break;
    case 24:
        d->store = as_offset(last);
        break;
    case 0x0C00 | 7:
        if (count >= 6) {
            memcpy(d->matrix, n + count - 6, sizeof(d->matrix));
            d->has_matrix = true;
        }
        break;
    case 0x0C00 | 30:
        d->by_cid = true;
        break;
    case 0x0C00 | 36:
        d->fonts = as_offset(last);
        break;
    case 0x0C00 | 37:
        d->select = as_offset(last);
        break;
    default:
        break;
    }
}

/* Reads a DICT. In CFF2 a `blend` in a Private DICT leaves the default values, which is
   right for all that is used here: no hint is. */
static bool dict_read(struct bytes bytes, bool two, struct dict *d)
{
    double numbers[MAX_DICT_NUMBERS];
    uint32_t count = 0, b, low;
    uint64_t at = 0;

    *d = (struct dict){0};
    if (bytes.length > MAX_DICT_BYTES)
        return false;
    while (at < bytes.length) {
        double value;
        if (!read_u8(bytes, at++, &b))
            return false;
        if (b <= 27 && !(two && b == 23)) {
            if (b == 12) {
                if (!read_u8(bytes, at++, &low))
                    return false;
                b = 0x0C00 | low;
            }
            dict_operator(d, b, numbers, count);
            count = 0;
            continue;
        }
        if (b == 23) {
            /* n defaults, n * k deltas and n itself; the deltas are not told apart
               here, and nothing that is kept is ever blended. */
            count = 0;
            continue;
        }
        if (b == 28) {
            int32_t number;
            if (!read_s16(bytes, at, &number))
                return false;
            at += 2;
            value = number;
        }
        else if (b == 29) {
            if (!read_u32(bytes, at, &low))
                return false;
            at += 4;
            value = (double)signed32(low);
        }
        else if (b == 30) {
            if (!real_read(bytes, &at, &value))
                return false;
        }
        else if (b >= 32 && b <= 246) {
            value = (double)b - 139;
        }
        else if (b >= 247 && b <= 254) {
            if (!read_u8(bytes, at++, &low))
                return false;
            value = b <= 250 ? (b - 247) * 256.0 + low + 108 : -((b - 251) * 256.0) - low - 108;
        }
        else {
            return false;
        }
        if (count == MAX_DICT_NUMBERS)
            return false;
        numbers[count++] = value;
    }
    return true;
}

/* ---- The font ---- */

static void matrix_join(const double *first, const double *then, double *both)
{
    const double joined[6] = {first[0] * then[0] + first[1] * then[2],
                              first[0] * then[1] + first[1] * then[3],
                              first[2] * then[0] + first[3] * then[2],
                              first[2] * then[1] + first[3] * then[3],
                              first[4] * then[0] + first[5] * then[2] + then[4],
                              first[4] * then[1] + first[5] * then[3] + then[5]};
    memcpy(both, joined, sizeof(joined));
}

/* The matrix of a glyph's font, with the one of the whole table. */
static void matrix_of(const struct cff_font *cff, const struct dict *font, double *matrix)
{
    static const double plain[6] = {0.001, 0, 0, 0.001, 0, 0}, unit[6] = {1, 0, 0, 1, 0, 0};

    if (cff->fonts.count == 0)
        memcpy(matrix, font->has_matrix ? font->matrix : plain, sizeof(plain));
    else
        matrix_join(font->has_matrix  ? font->matrix
                    : cff->has_matrix ? unit
                                      : plain,
                    cff->has_matrix ? cff->matrix : unit, matrix);
}

static bool private_read(const struct cff_font *cff, const struct dict *font, struct dict *private,
                         struct cff_index *subroutines)
{
    struct bytes bytes;
    uint64_t after;

    *subroutines = (struct cff_index){0};
    *private = (struct dict){0};
    if (font->private_size == 0)
        return true;
    if (!part(cff->table, font->private_offset, font->private_size, &bytes) ||
        !dict_read(bytes, cff->two, private))
        return false;
    return private->subroutines == 0 ||
           index_open(cff->table, (uint64_t)font->private_offset + private->subroutines, cff->two,
                      subroutines, &after);
}

bool cff_open(font_face_t face, struct bytes table, bool two)
{
    struct cff_font cff = {.table = table, .two = two};
    struct dict top, private;
    struct cff_index index, subroutines;
    struct bytes bytes;
    uint32_t major, head, size;
    uint64_t at;

    if (!read_u8(table, 0, &major) || major != (two ? 2U : 1U) || !read_u8(table, 2, &head))
        return false;
    if (two) {
        if (!read_u16(table, 3, &size) || !part(table, head, size, &bytes) ||
            !dict_read(bytes, true, &top))
            return false;
        at = (uint64_t)head + size;
    }
    else {
        if (!index_open(table, head, false, &index, &at) ||
            !index_open(table, at, false, &index, &at) || !index_get(&index, 0, &bytes) ||
            !dict_read(bytes, false, &top) || !index_open(table, at, false, &cff.strings, &at))
            return false;
    }
    if (!index_open(table, at, two, &cff.global_subroutines, &at) || top.charstrings == 0 ||
        !index_open(table, top.charstrings, two, &cff.charstrings, &at))
        return false;
    cff.by_cid = top.by_cid;
    cff.has_matrix = top.has_matrix;
    memcpy(cff.matrix, top.matrix, sizeof(cff.matrix));
    if (two || top.by_cid) {
        if (!index_open(table, top.fonts, two, &cff.fonts, &at) || cff.fonts.count == 0 ||
            (top.select != 0 && !rest(table, top.select, &cff.select)) ||
            !index_get(&cff.fonts, 0, &bytes) || !dict_read(bytes, two, &top))
            return false;
    }
    else {
        /* One font without an array of them: its DICT is the top one. */
        cff.charset_id = top.charset;
        if (top.charset > 2 && !rest(table, top.charset, &cff.charset))
            return false;
    }
    if (!private_read(&cff, &top, &private, &subroutines))
        return false;
    cff.stem_v = private.stem_v;
    double matrix[6];
    matrix_of(&cff, &top, matrix);
    cff.matrix_scale = matrix[3];
    if (!(fabs(cff.matrix_scale) > 1e-9))
        return false;
    if (two && face->axis_count != 0) {
        struct dict again;
        if (!part(table, head, size, &bytes) || !dict_read(bytes, true, &again))
            return false;
        /* The store follows a 16-bit length that the offsets inside do not count. */
        if (again.store != 0 && (!rest(table, (uint64_t)again.store + 2, &bytes) ||
                                 !store_open(bytes, face->axis_count, &cff.store)))
            return false;
    }
    face->cff = cff;
    return true;
}

/* Which DICT of the font array a glyph uses. */
static bool font_of_glyph(const struct cff_font *cff, uint32_t glyph, uint32_t *font)
{
    uint32_t format, count, first;

    *font = 0;
    if (cff->select.length == 0)
        return true;
    if (!read_u8(cff->select, 0, &format))
        return false;
    if (format == 0)
        return read_u8(cff->select, 1 + (uint64_t)glyph, font);
    if (format != 3 && format != 4)
        return false;
    const bool wide = format == 4;
    const uint64_t start = wide ? 5 : 3, size = wide ? 6 : 3;
    if (!(wide ? read_u32(cff->select, 1, &count) : read_u16(cff->select, 1, &count)))
        return false;
    uint32_t low = 0, high = count;
    while (low < high) {
        const uint32_t middle = low + (high - low) / 2;
        const uint64_t at = start + middle * size;
        if (!(wide ? read_u32(cff->select, at, &first) : read_u16(cff->select, at, &first)))
            return false;
        if (first <= glyph)
            low = middle + 1;
        else
            high = middle;
    }
    if (low == 0)
        return false;
    const uint64_t at = start + (low - 1) * size;
    return wide ? read_u16(cff->select, at + 4, font) : read_u8(cff->select, at + 2, font);
}

/* ---- Charstrings ---- */

struct machine {
    font_face_t face;
    font_scratch_t scratch;
    const struct cff_font *cff;
    struct cff_index subroutines;
    double stack[MAX_CFF2_STACK];
    double transient[MAX_TRANSIENT];
    double matrix[6];
    double shares[MAX_CFF2_STACK]; /* of the regions of the current data of the store */
    uint32_t count, room, hints, operators, regions, store_index;
    double x, y;
    bool has_width, open, ended, in_accent, regions_known;
};

static bool add_point(struct machine *m, double x, double y, enum element_kind kind)
{
    if (!scratch_reserve(m->scratch, 1))
        return false;
    m->scratch->points[m->scratch->point_count++] = (struct point){x, y, (uint8_t)kind};
    m->x = x;
    m->y = y;
    return true;
}

static bool move_by(struct machine *m, double dx, double dy)
{
    m->open = true;
    return add_point(m, m->x + dx, m->y + dy, ELEMENT_MOVE);
}

/* A charstring that draws before it moves starts at the origin. */
static bool start(struct machine *m)
{
    return m->open || move_by(m, 0, 0);
}

static bool line_by(struct machine *m, double dx, double dy)
{
    return start(m) && add_point(m, m->x + dx, m->y + dy, ELEMENT_LINE);
}

static bool curve_by(struct machine *m, double dx1, double dy1, double dx2, double dy2, double dx3,
                     double dy3)
{
    return start(m) && add_point(m, m->x + dx1, m->y + dy1, ELEMENT_CONTROL) &&
           add_point(m, m->x + dx2, m->y + dy2, ELEMENT_CONTROL) &&
           add_point(m, m->x + dx3, m->y + dy3, ELEMENT_CUBIC);
}

/* The first operator that clears the stack may have the width below its own numbers. */
static uint32_t skip_width(struct machine *m, bool extra)
{
    const bool width = !m->cff->two && !m->has_width && extra;
    m->has_width = true;
    return width ? 1 : 0;
}

static bool curves_alternating(struct machine *m, bool horizontal)
{
    const double *const s = m->stack;
    uint32_t i = 0;

    while (m->count - i >= 4) {
        const double end = m->count - i == 5 ? s[i + 4] : 0;
        if (!(horizontal ? curve_by(m, s[i], 0, s[i + 1], s[i + 2], end, s[i + 3])
                         : curve_by(m, 0, s[i], s[i + 1], s[i + 2], s[i + 3], end)))
            return false;
        horizontal = !horizontal;
        i += 4;
    }
    return true;
}

static bool curves_in_line(struct machine *m, bool horizontal)
{
    const double *const s = m->stack;
    uint32_t i = m->count % 4 != 0 ? 1 : 0;
    double across = i != 0 ? s[0] : 0;

    for (; m->count - i >= 4; i += 4) {
        if (!(horizontal ? curve_by(m, s[i], across, s[i + 1], s[i + 2], s[i + 3], 0)
                         : curve_by(m, across, s[i], s[i + 1], s[i + 2], 0, s[i + 3])))
            return false;
        across = 0;
    }
    return true;
}

static bool flex(struct machine *m, uint32_t op)
{
    const double *const s = m->stack;
    const uint32_t needed = op == 35 ? 12 : op == 34 ? 7 : op == 36 ? 9 : 11;

    if (m->count < needed)
        return false;
    switch (op) {
    case 34: /* hflex */
        return curve_by(m, s[0], 0, s[1], s[2], s[3], 0) &&
               curve_by(m, s[4], 0, s[5], -s[2], s[6], 0);
    case 35: /* flex; the 13th number is a limit for hinting */
        return curve_by(m, s[0], s[1], s[2], s[3], s[4], s[5]) &&
               curve_by(m, s[6], s[7], s[8], s[9], s[10], s[11]);
    case 36: /* hflex1 */
        return curve_by(m, s[0], s[1], s[2], s[3], s[4], 0) &&
               curve_by(m, s[5], 0, s[6], s[7], s[8], -(s[1] + s[3] + s[7]));
    default: { /* flex1 */
        const double dx = s[0] + s[2] + s[4] + s[6] + s[8], dy = s[1] + s[3] + s[5] + s[7] + s[9];
        const bool flat = fabs(dx) > fabs(dy);
        return curve_by(m, s[0], s[1], s[2], s[3], s[4], s[5]) &&
               curve_by(m, s[6], s[7], s[8], s[9], flat ? s[10] : -dx, flat ? -dy : s[10]);
    }
    }
}

static bool push(struct machine *m, double value)
{
    if (m->count == m->room)
        return false;
    m->stack[m->count++] = value;
    return true;
}

/* The arithmetic of Type 2. Each takes its numbers from the top of the stack. */
static bool arithmetic(struct machine *m, uint32_t op)
{
    static const uint8_t takes[] = {
        [3] = 2,  [4] = 2,  [5] = 1,  [9] = 1,  [10] = 2, [11] = 2, [12] = 2,
        [14] = 1, [15] = 2, [18] = 1, [20] = 2, [21] = 1, [22] = 4, [23] = 0,
        [24] = 2, [26] = 1, [27] = 1, [28] = 2, [29] = 1, [30] = 2};
    const uint32_t n = takes[op];

    if (m->count < n)
        return false;
    double *const s = m->stack + m->count - n;
    m->count -= n;
    switch (op) {
    case 3:
        return push(m, s[0] != 0 && s[1] != 0);
    case 4:
        return push(m, s[0] != 0 || s[1] != 0);
    case 5:
        return push(m, s[0] == 0);
    case 9:
        return push(m, fabs(s[0]));
    case 10:
        return push(m, s[0] + s[1]);
    case 11:
        return push(m, s[0] - s[1]);
    case 12:
        return s[1] != 0 && push(m, s[0] / s[1]);
    case 14:
        return push(m, -s[0]);
    case 15:
        return push(m, s[0] == s[1]);
    case 18:
        return true;
    case 20:
        if (!(s[1] >= 0 && s[1] < (double)MAX_TRANSIENT))
            return false;
        m->transient[(uint32_t)s[1]] = s[0];
        return true;
    case 21:
        return s[0] >= 0 && s[0] < (double)MAX_TRANSIENT && push(m, m->transient[(uint32_t)s[0]]);
    case 22:
        return push(m, s[2] <= s[3] ? s[0] : s[1]);
    case 23: /* random: the same outline every time matters more */
        return push(m, 0.5);
    case 24:
        return push(m, s[0] * s[1]);
    case 26:
        return s[0] >= 0 && push(m, sqrt(s[0]));
    case 27:
        return push(m, s[0]) && push(m, s[0]);
    case 28: {
        const double first = s[0];
        s[0] = s[1];
        s[1] = first;
        m->count += 2;
        return true;
    }
    case 29: {
        const double at = s[0] < 0 ? 0 : s[0];
        return at < m->count && push(m, m->stack[m->count - 1 - (uint32_t)at]);
    }
    default: { /* roll */
        if (!(s[0] >= 0 && s[0] <= m->count) || !(fabs(s[1]) <= 1e6))
            return false;
        const uint32_t size = (uint32_t)s[0];
        double turned[MAX_CFF2_STACK];
        if (size == 0)
            return true;
        const int32_t by = (int32_t)s[1] % (int32_t)size;
        double *const from = m->stack + m->count - size;
        for (uint32_t i = 0; i < size; i++)
            turned[(i + size + (uint32_t)(by + (int32_t)size)) % size] = from[i];
        memcpy(from, turned, size * sizeof(double));
        return true;
    }
    }
}

/* How much each region of data `store_index` counts at this face's place. */
static bool regions_read(struct machine *m)
{
    struct bytes data;
    uint32_t count, region;

    m->regions = 0;
    m->regions_known = true;
    if (!store_data(&m->cff->store, m->store_index, &data) || !read_u16(data, 4, &count) ||
        count > MAX_CFF2_STACK)
        return false;
    for (uint32_t i = 0; i < count; i++) {
        if (!read_u16(data, 6 + (uint64_t)i * 2, &region))
            return false;
        m->shares[i] = store_region(&m->cff->store, region);
    }
    m->regions = count;
    return true;
}

static bool blend(struct machine *m)
{
    if ((!m->regions_known && !regions_read(m)) || m->count == 0)
        return false;
    const double wanted = m->stack[--m->count];
    if (!(wanted >= 0 && wanted <= (double)MAX_CFF2_STACK))
        return false;
    const uint32_t n = (uint32_t)wanted;
    if ((uint64_t)n * (m->regions + 1) > m->count)
        return false;
    double *const values = m->stack + m->count - n * (m->regions + 1);
    const double *const deltas = values + n;
    for (uint32_t i = 0; i < n; i++) {
        for (uint32_t r = 0; r < m->regions; r++)
            values[i] += deltas[i * m->regions + r] * m->shares[r];
    }
    m->count -= n * m->regions;
    return true;
}

static bool run(struct machine *m, struct bytes code, uint32_t depth);

static bool call(struct machine *m, const struct cff_index *index, uint32_t depth)
{
    struct bytes code;

    if (m->count == 0 || depth >= MAX_SUBROUTINE_DEPTH)
        return false;
    const double bias = index->count < 1240 ? 107 : index->count < 33900 ? 1131 : 32768;
    const double number = m->stack[--m->count] + bias;
    return number >= 0 && number < index->count && index_get(index, (uint32_t)number, &code) &&
           run(m, code, depth + 1);
}

static bool machine_start(struct machine *m, uint32_t glyph, struct bytes *code);

/* endchar with four numbers: a letter and an accent of the standard encoding. */
static bool accented(struct machine *m, const double *s)
{
    const struct cff_font *const cff = m->cff;
    const double codes[2] = {s[2], s[3]};
    const double at[2][2] = {{0, 0}, {s[0], s[1]}};

    if (m->in_accent || cff->by_cid)
        return false;
    for (uint32_t i = 0; i < 2; i++) {
        struct bytes code;
        uint32_t glyph = 0;
        if (!(codes[i] >= 0 && codes[i] <= 255))
            return false;
        const char *const name = cff_standard_string(cff_standard_encoding((uint32_t)codes[i]));
        if (!cff_glyph_with_name(m->face, (struct bytes){(const uint8_t *)name, strlen(name)},
                                 &glyph))
            return false;
        const uint32_t operators = m->operators;
        if (!machine_start(m, glyph, &code))
            return false;
        m->operators = operators;
        m->in_accent = true;
        m->x = at[i][0];
        m->y = at[i][1];
        if (!run(m, code, 0))
            return false;
    }
    return true;
}

static bool draw(struct machine *m, uint32_t op)
{
    const double *const s = m->stack;
    const uint32_t n = m->count;
    uint32_t i = 0;

    switch (op) {
    case 4:  /* vmoveto */
    case 22: /* hmoveto */
        i = skip_width(m, n > 1);
        if (n < i + 1)
            return false;
        return op == 4 ? move_by(m, 0, s[i]) : move_by(m, s[i], 0);
    case 21: /* rmoveto */
        i = skip_width(m, n > 2);
        return n >= i + 2 && move_by(m, s[i], s[i + 1]);
    case 5: /* rlineto */
        for (; n - i >= 2; i += 2) {
            if (!line_by(m, s[i], s[i + 1]))
                return false;
        }
        return true;
    case 6: /* hlineto */
    case 7: /* vlineto */
        for (; i < n; i++) {
            const bool flat = (op == 6) == (i % 2 == 0);
            if (!line_by(m, flat ? s[i] : 0, flat ? 0 : s[i]))
                return false;
        }
        return true;
    case 8:  /* rrcurveto */
    case 24: /* rcurveline */
        for (; n - i >= 6; i += 6) {
            if (!curve_by(m, s[i], s[i + 1], s[i + 2], s[i + 3], s[i + 4], s[i + 5]))
                return false;
        }
        return op == 8 || (n - i >= 2 && line_by(m, s[i], s[i + 1]));
    case 25: /* rlinecurve */
        for (; n - i >= 8; i += 2) {
            if (!line_by(m, s[i], s[i + 1]))
                return false;
        }
        return n - i >= 6 && curve_by(m, s[i], s[i + 1], s[i + 2], s[i + 3], s[i + 4], s[i + 5]);
    case 26: /* vvcurveto */
        return curves_in_line(m, false);
    case 27: /* hhcurveto */
        return curves_in_line(m, true);
    case 30: /* vhcurveto */
        return curves_alternating(m, false);
    default: /* hvcurveto */
        return curves_alternating(m, true);
    }
}

static bool run(struct machine *m, struct bytes code, uint32_t depth)
{
    uint64_t at = 0;
    uint32_t b, low;

    while (!m->ended) {
        if (at == code.length)
            return m->cff->two || depth != 0; /* CFF2 has no return and no endchar */
        if (m->operators++ == MAX_OPERATORS || !read_u8(code, at++, &b))
            return false;

        if (b >= 32 || b == 28) {
            double value;
            if (b == 28) {
                int32_t number;
                if (!read_s16(code, at, &number))
                    return false;
                at += 2;
                value = number;
            }
            else if (b <= 246) {
                value = (double)b - 139;
            }
            else if (b <= 254) {
                if (!read_u8(code, at++, &low))
                    return false;
                value = b <= 250 ? (b - 247) * 256.0 + low + 108 : -((b - 251) * 256.0) - low - 108;
            }
            else {
                if (!read_fixed(code, at, &value))
                    return false;
                at += 4;
            }
            if (!push(m, value))
                return false;
            continue;
        }

        switch (b) {
        case 1: /* hstem, vstem, hstemhm, vstemhm */
        case 3:
        case 18:
        case 23:
            (void)skip_width(m, m->count % 2 != 0);
            m->hints += m->count / 2;
            if (m->hints > MAX_CFF_HINTS)
                return false;
            break;
        case 19: /* hintmask, cntrmask */
        case 20:
            (void)skip_width(m, m->count % 2 != 0);
            m->hints += m->count / 2;
            if (m->hints > MAX_CFF_HINTS || !has(code, at, (m->hints + 7) / 8))
                return false;
            at += (m->hints + 7) / 8;
            break;
        case 10: /* callsubr */
            if (!call(m, &m->subroutines, depth))
                return false;
            continue;
        case 29: /* callgsubr */
            if (!call(m, &m->cff->global_subroutines, depth))
                return false;
            continue;
        case 11: /* return */
            return !m->cff->two;
        case 14: { /* endchar */
            if (m->cff->two)
                return false;
            const uint32_t i = skip_width(m, m->count == 1 || m->count == 5);
            m->ended = true;
            if (m->count - i >= 4) {
                const double s[4] = {m->stack[i], m->stack[i + 1], m->stack[i + 2],
                                     m->stack[i + 3]};
                if (!accented(m, s))
                    return false;
                m->ended = true;
            }
            return true;
        }
        case 15: /* vsindex */
            if (!m->cff->two || m->count == 0 || m->regions_known ||
                !(m->stack[m->count - 1] >= 0 && m->stack[m->count - 1] <= 65535))
                return false;
            m->store_index = (uint32_t)m->stack[m->count - 1];
            break;
        case 16:
            if (!m->cff->two || !blend(m))
                return false;
            continue;
        case 12:
            if (!read_u8(code, at++, &low))
                return false;
            if (low >= 34 && low <= 37) {
                if (!flex(m, low))
                    return false;
                break;
            }
            if (low == 0 && !m->cff->two) /* dotsection, a hint of Type 1 */
                break;
            if (m->cff->two || low < 3 || low > 30 || (low >= 6 && low <= 8) || low == 13 ||
                low == 16 || low == 17 || low == 19 || low == 25 || !arithmetic(m, low))
                return false;
            continue;
        case 4:
        case 5:
        case 6:
        case 7:
        case 8:
        case 21:
        case 22:
        case 24:
        case 25:
        case 26:
        case 27:
        case 30:
        case 31:
            if (!draw(m, b))
                return false;
            break;
        default:
            return false;
        }
        m->count = 0;
    }
    return true;
}

static bool machine_start(struct machine *m, uint32_t glyph, struct bytes *code)
{
    const struct cff_font *const cff = m->cff;
    struct dict font, private;
    struct bytes bytes;
    uint32_t number;

    if (!index_get(&cff->charstrings, glyph, code))
        return false;
    if (cff->fonts.count != 0) {
        if (!font_of_glyph(cff, glyph, &number) || !index_get(&cff->fonts, number, &bytes) ||
            !dict_read(bytes, cff->two, &font))
            return false;
    }
    else {
        struct cff_index index;
        uint32_t head;
        uint64_t at;
        if (!read_u8(cff->table, 2, &head) || !index_open(cff->table, head, false, &index, &at) ||
            !index_open(cff->table, at, false, &index, &at) || !index_get(&index, 0, &bytes) ||
            !dict_read(bytes, false, &font))
            return false;
    }
    if (!private_read(cff, &font, &private, &m->subroutines))
        return false;
    matrix_of(cff, &font, m->matrix);
    m->count = m->hints = m->operators = m->regions = 0;
    m->store_index = private.store_index;
    m->has_width = m->open = m->ended = m->regions_known = false;
    m->x = m->y = 0;
    return true;
}

/*
 * In an OpenType font a charstring unit is a font unit, whatever scale the matrix has: fonts
 * with other than 1000 units to the em and a matrix of 0.001 are common. What is left
 * of the matrix is its shape, and the scale of one font of an array against the first.
 */
static void matrix_apply(struct machine *m)
{
    const double *const a = m->matrix;
    const double scale = m->cff->matrix_scale;

    if (a[0] == scale && a[1] == 0 && a[2] == 0 && a[3] == scale && a[4] == 0 && a[5] == 0)
        return;
    for (uint32_t i = 0; i < m->scratch->point_count; i++) {
        struct point *const p = &m->scratch->points[i];
        const double x = p->x, y = p->y;
        p->x = (x * a[0] + y * a[2] + a[4]) / scale;
        p->y = (x * a[1] + y * a[3] + a[5]) / scale;
    }
}

bool cff_points(font_face_t face, uint32_t glyph, font_scratch_t scratch)
{
    struct machine m;
    struct bytes code;

    m.face = face;
    m.scratch = scratch;
    m.cff = &face->cff;
    m.room = face->cff.two ? MAX_CFF2_STACK : MAX_CFF_STACK;
    m.in_accent = false;
    memset(m.transient, 0, sizeof(m.transient));
    if (!machine_start(&m, glyph, &code) || !run(&m, code, 0))
        return false;
    matrix_apply(&m);
    return true;
}

void cff_send(font_scratch_t scratch, const struct font_outline_sink *sink, void *context)
{
    const struct point *const points = scratch->points;
    const uint32_t count = scratch->point_count;
    bool open = false;

    for (uint32_t i = 0; i < count; i++) {
        switch ((enum element_kind)points[i].flags) {
        case ELEMENT_MOVE:
            if (open)
                sink->close(context);
            /* A move with nothing after it draws nothing. */
            open = i + 1 < count && points[i + 1].flags != ELEMENT_MOVE;
            if (open)
                sink->move(context, points[i].x, points[i].y);
            break;
        case ELEMENT_LINE:
            sink->line(context, points[i].x, points[i].y);
            break;
        case ELEMENT_CONTROL:
            break;
        case ELEMENT_CUBIC:
            sink->cubic(context, points[i - 2].x, points[i - 2].y, points[i - 1].x, points[i - 1].y,
                        points[i].x, points[i].y);
            break;
        }
    }
    if (open)
        sink->close(context);
}

/* ---- Names ---- */

/* One range of a character set in format 1 or 2: a first string and how many follow it. */
static bool range_read(struct bytes charset, uint32_t format, uint64_t offset, uint32_t *first,
                       uint32_t *left)
{
    return read_u16(charset, offset, first) &&
           (format == 1 ? read_u8(charset, offset + 2, left) : read_u16(charset, offset + 2, left));
}

/* Mark i is the range of glyph i * MARK_STEP; the first range starts at glyph 1. */
static void charset_mark(font_face_t face, struct marks *marks)
{
    const struct bytes charset = face->cff.charset;
    uint32_t format, first, left, glyph = 1, offset = 1;

    if (!read_u8(charset, 0, &format))
        return;
    while (glyph < face->cff.charstrings.count &&
           range_read(charset, format, offset, &first, &left)) {
        for (; marks->count * MARK_STEP <= glyph + left && marks->count < 65536 / MARK_STEP;
             marks->count++) {
            marks->at[marks->count].offset = offset;
            marks->at[marks->count].first = glyph;
        }
        glyph += left + 1;
        offset += format == 1 ? 3 : 4;
    }
}

static bool charset_string(font_face_t face, uint32_t glyph, uint32_t *sid)
{
    const struct cff_font *const cff = &face->cff;
    uint32_t format, first, left;

    *sid = 0;
    if (glyph == 0)
        return true;
    if (cff->charset_id <= 2) {
        *sid = cff_charset_string(cff->charset_id, glyph);
        return *sid != 0;
    }
    if (!read_u8(cff->charset, 0, &format) || format > 2)
        return false;
    if (format == 0)
        return read_u16(cff->charset, 1 + ((uint64_t)glyph - 1) * 2, sid);
    const struct marks *const marks = marks_get(face, &face->charset_marks, charset_mark);
    if (marks == NULL || glyph / MARK_STEP >= marks->count)
        return false; /* the ranges end before this glyph */
    uint32_t at = marks->at[glyph / MARK_STEP].first;
    for (uint64_t offset = marks->at[glyph / MARK_STEP].offset;; offset += format == 1 ? 3 : 4) {
        if (!range_read(cff->charset, format, offset, &first, &left))
            return false;
        if (glyph - at <= left) {
            *sid = first + glyph - at;
            return *sid <= 65535;
        }
        at += left + 1;
    }
}

static bool string_get(const struct cff_font *cff, uint32_t sid, struct bytes *string)
{
    if (sid >= 391)
        return index_get(&cff->strings, sid - 391, string) &&
               string->length <= MAX_GLYPH_NAME_BYTES;
    const char *const text = cff_standard_string(sid);
    *string = (struct bytes){(const uint8_t *)text, strlen(text)};
    return true;
}

bool cff_glyph_name(font_face_t face, uint32_t glyph, struct bytes *name)
{
    const struct cff_font *const cff = &face->cff;
    uint32_t sid;

    return !cff->two && !cff->by_cid && glyph < cff->charstrings.count &&
           charset_string(face, glyph, &sid) && string_get(cff, sid, name);
}

bool cff_glyph_with_name(font_face_t face, struct bytes name, uint32_t *glyph)
{
    const struct cff_font *const cff = &face->cff;
    const uint32_t count = cff->charstrings.count;
    uint32_t format = 0, first = 0, left = 0;
    uint64_t offset = 1;

    if (cff->two || cff->by_cid)
        return false;
    if (cff->charset_id > 2)
        (void)read_u8(cff->charset, 0, &format);
    const bool ranges = format == 1 || format == 2;
    for (uint32_t g = 0; g < count && g < face->metrics.glyph_count; g++) {
        struct bytes other;
        uint32_t sid;
        if (g == 0 || !ranges) {
            if (!charset_string(face, g, &sid))
                return false;
        }
        else {
            if (left == 0) {
                if (!range_read(cff->charset, format, offset, &first, &left))
                    return false;
                offset += format == 1 ? 3 : 4;
                left++;
            }
            sid = first++;
            left--;
        }
        if (string_get(cff, sid, &other) && name_spells(other, name)) {
            *glyph = g;
            return true;
        }
    }
    return false;
}
