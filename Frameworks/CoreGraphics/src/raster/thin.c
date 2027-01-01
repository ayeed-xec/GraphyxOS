// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

#include "thin.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

enum {
    BAND = 16, // rows that are made together
    FULL = 256,
    REACH = 3, // a piece covers no pixel further than this from its middle
};

// Lines are cut here, beyond every clip box. What is left is exact to 2^-30.
#define FAR (4.0 * RASTER_MAX_SIZE)

// A matrix or a division may end this much below a whole number of 256ths.
#define ROUNDING 0x1p-20
// A middle this close to an edge between pixels is on it.
#define NEAR 0x1p-28

// `a` is the axis the line runs more along and `b` the other.
struct line {
    double a0, a1, b0; // a0 < a1, and b at a0
    double slope;
    double half;        // of the parallelogram's extent along b, in 256ths
    int32_t strength;   // in 256ths
    int32_t row0, row1; // the rows it can touch, inside the clip
    uint32_t subpath;   // rises
    bool along_x;
};

struct thin {
    // The length of the image of a vector of length 1 along a line is the stroke's width across it.
    struct affine across;
    struct pixel_box clip, extent;
    bool antialias, failed;

    struct point start, at;
    uint32_t subpath;

    struct line *lines;
    size_t count, capacity;
    size_t taken;         // lines with a length, also those outside the clip
    struct point only[2]; // the first of them

    // For a sweep. All but `order`, `active` and `merged` are zero between bands.
    uint32_t *order, *active, *merged;
    size_t order_capacity, active_capacity, merged_capacity;
    size_t *first; // into `order`, for each band
    size_t first_capacity;
    uint8_t *mask, *sums; // BAND rows of the extent, of all subpaths and of one
    size_t mask_capacity, sum_capacity;
    uint32_t *added; // the places of `sums` that are not 0
    size_t added_capacity, added_count;
    uint64_t *used; // a bit for each byte of `mask` that is not 0
    size_t used_capacity;
    size_t stride, words; // of a row of `mask` and of `used`
    int32_t row;          // the first of the band
    int32_t x0, x1;       // the columns that lines of the band can touch
    bool alone;           // one line of its subpath is in the band
};

struct thin *thin_create(void)
{
    return calloc(1, sizeof(struct thin));
}

void thin_destroy(struct thin *thin)
{
    if (thin == NULL)
        return;
    free(thin->lines);
    free(thin->order);
    free(thin->active);
    free(thin->merged);
    free(thin->first);
    free(thin->mask);
    free(thin->sums);
    free(thin->added);
    free(thin->used);
    free(thin);
}

// Room for `need` elements, all zero when it is new. Without memory the old block stays.
static bool reserve(void **block, size_t *capacity, size_t need, size_t size)
{
    if (need <= *capacity)
        return true;
    size_t grown = need + need / 2;
    void *fresh = calloc(grown, size);
    if (fresh == NULL)
        return false;
    free(*block);
    *block = fresh;
    *capacity = grown;
    return true;
}

#define NEED(pointer, capacity, need)                                                              \
    reserve((void **)&(pointer), &(capacity), need, sizeof *(pointer))

bool thin_applies(const struct affine *m, double width)
{
    double determinant = fabs(m->a * m->d - m->b * m->c);
    double squares = m->a * m->a + m->b * m->b + m->c * m->c + m->d * m->d;
    double w = fabs(width);
    if (!(w > 0) || !isfinite(w) || !(determinant > 0) || !isfinite(squares))
        return false;
    // The larger of the matrix's two stretches.
    double root = sqrt(fmax((squares - 2 * determinant) * (squares + 2 * determinant), 0));
    return w * sqrt((squares + root) / 2) <= 1 + ROUNDING;
}

bool thin_begin(struct thin *thin, const struct affine *m, double width, struct pixel_box clip,
                bool antialias)
{
    thin->count = 0;
    thin->taken = 0;
    thin->subpath = 0;
    thin->failed = false;
    thin->start = thin->at = (struct point){NAN, NAN};
    thin->extent = (struct pixel_box){INT32_MAX, INT32_MAX, INT32_MIN, INT32_MIN};
    if (clip.x0 < -RASTER_MAX_SIZE || clip.y0 < -RASTER_MAX_SIZE || clip.x1 > RASTER_MAX_SIZE ||
        clip.y1 > RASTER_MAX_SIZE)
        return false;
    // No element is above 1 when the stroke is thin, and nothing is divided by the determinant,
    // which can be too small for that.
    double w = fabs(width);
    thin->across = (struct affine){w * m->d, -w * m->b, -w * m->c, w * m->a, 0, 0};
    thin->clip = clip;
    thin->antialias = antialias;
    return true;
}

// ---- lines ----

// The stroke's width in pixels at right angles to a line along `d`.
static double width_across(const struct thin *thin, struct point d)
{
    struct point u = affine_apply(&thin->across, d);
    return sqrt(u.x * u.x + u.y * u.y) / sqrt(d.x * d.x + d.y * d.y);
}

static double clamp(double v, double low, double high)
{
    return v < low ? low : v > high ? high : v;
}

static bool keep_line(struct thin *thin, const struct line *line)
{
    if (thin->count == thin->capacity) {
        size_t grown = thin->capacity == 0 ? 64 : 2 * thin->capacity;
        struct line *lines =
            grown > THIN_MAX_LINES ? NULL : realloc(thin->lines, grown * sizeof *lines);
        if (lines == NULL) {
            thin->failed = true;
            return false;
        }
        thin->lines = lines;
        thin->capacity = grown;
    }
    thin->lines[thin->count++] = *line;
    return true;
}

// The pixels lo .. hi that hold `from` .. `to` and REACH more, inside the clip's low .. high.
static bool pixels_near(double from, double to, int32_t *low, int32_t *high)
{
    double lo = clamp(floor(from) - REACH, *low, *high), hi = clamp(ceil(to) + REACH, *low, *high);
    *low = (int32_t)lo;
    *high = (int32_t)hi;
    return *low < *high;
}

static bool add_line(struct thin *thin, struct point p, struct point q)
{
    struct point d = {q.x - p.x, q.y - p.y};
    if (!isfinite(d.x) || !isfinite(d.y) || (d.x == 0 && d.y == 0))
        return true;
    if (thin->taken++ == 0) {
        thin->only[0] = p;
        thin->only[1] = q;
    }
    struct line line = {.along_x = fabs(d.x) > fabs(d.y), .subpath = thin->subpath};
    double b1;
    if (line.along_x)
        line.a0 = p.x, line.b0 = p.y, line.a1 = q.x, b1 = q.y;
    else
        line.a0 = p.y, line.b0 = p.x, line.a1 = q.y, b1 = q.x;
    // Of unit size along its axis, so that no square overflows or is lost.
    double length = fabs(line.a1 - line.a0);
    double across = width_across(thin, (struct point){d.x / length, d.y / length});
    line.slope = (b1 - line.b0) / (line.a1 - line.a0);
    line.strength = across >= 1 - ROUNDING ? FULL : (int32_t)ceil(across * 255 - 0.5 - ROUNDING);
    line.half = sqrt(1 + line.slope * line.slope) * (FULL / 2.0);
    if (line.a0 > line.a1) {
        double a = line.a0;
        line.a0 = line.a1;
        line.a1 = a;
        line.b0 = b1;
    }
    // Cuts it to where both coordinates are at most FAR.
    double from = fmax(line.a0, -FAR), to = fmin(line.a1, FAR);
    if (line.slope != 0) {
        double low = line.a0 + (-FAR - line.b0) / line.slope;
        double high = line.a0 + (FAR - line.b0) / line.slope;
        from = fmax(from, fmin(low, high));
        to = fmin(to, fmax(low, high));
    }
    if (!(from < to) || !isfinite(line.half))
        return true;
    line.b0 = clamp(line.b0 + line.slope * (from - line.a0), -FAR, FAR);
    line.a0 = from;
    line.a1 = to;

    b1 = line.b0 + line.slope * (to - from);
    double b_low = fmin(line.b0, b1), b_high = fmax(line.b0, b1);
    int32_t x0 = thin->clip.x0, x1 = thin->clip.x1;
    line.row0 = thin->clip.y0;
    line.row1 = thin->clip.y1;
    bool seen =
        line.along_x
            ? pixels_near(from, to, &x0, &x1) && pixels_near(b_low, b_high, &line.row0, &line.row1)
            : pixels_near(b_low, b_high, &x0, &x1) && pixels_near(from, to, &line.row0, &line.row1);
    if (!seen)
        return true;
    struct pixel_box *e = &thin->extent;
    e->x0 = x0 < e->x0 ? x0 : e->x0;
    e->x1 = x1 > e->x1 ? x1 : e->x1;
    e->y0 = line.row0 < e->y0 ? line.row0 : e->y0;
    e->y1 = line.row1 > e->y1 ? line.row1 : e->y1;
    return keep_line(thin, &line);
}

static bool sink_move(void *context, struct point p)
{
    struct thin *thin = context;
    thin->subpath += thin->subpath < UINT32_MAX;
    thin->start = thin->at = p;
    return true;
}

static bool sink_line(void *context, struct point p)
{
    struct thin *thin = context;
    struct point from = thin->at;
    thin->at = p;
    return add_line(thin, from, p);
}

static bool sink_close(void *context)
{
    return sink_line(context, ((struct thin *)context)->start);
}

struct path_sink thin_sink(struct thin *thin)
{
    return (struct path_sink){thin, sink_move, sink_line, NULL, sink_close};
}

// ---- coverage ----

// a + b - a b / 255, rounded down.
static uint8_t unite(uint32_t a, uint32_t b)
{
    uint32_t x = a * (255 - b);
    return (uint8_t)(b + ((x + 1 + (x >> 8)) >> 8));
}

static void put_mask(struct thin *thin, size_t row, size_t column, uint32_t coverage)
{
    uint8_t *at = &thin->mask[row * thin->stride + column];
    *at = unite(*at, coverage);
    thin->used[row * thin->words + column / 64] |= (uint64_t)1 << (column % 64);
}

// Coverage 1 .. 255 of the line in a pixel, which may be outside of the band.
static inline void put(struct thin *thin, int32_t x, int32_t y, int32_t coverage)
{
    if (coverage <= 0 || x < thin->extent.x0 || x >= thin->extent.x1 || y < thin->row ||
        y >= thin->row + BAND || y >= thin->extent.y1)
        return;
    size_t row = (size_t)(y - thin->row), column = (size_t)(x - thin->extent.x0);
    uint32_t v = coverage > 255 ? 255 : (uint32_t)coverage;
    if (thin->alone) {
        put_mask(thin, row, column, v);
        return;
    }
    size_t place = row * thin->stride + column;
    uint32_t sum = thin->sums[place] + v;
    if (thin->sums[place] == 0)
        thin->added[thin->added_count++] = (uint32_t)place;
    thin->sums[place] = (uint8_t)(sum > 255 ? 255 : sum);
}

static void unite_subpath(struct thin *thin)
{
    for (size_t i = 0; i < thin->added_count; i++) {
        size_t place = thin->added[i];
        put_mask(thin, place / thin->stride, place % thin->stride, thin->sums[place]);
        thin->sums[place] = 0;
    }
    thin->added_count = 0;
}

// floor() for the numbers that are left after the cuts; it is a call on x86_64.
static inline int32_t floor_small(double v)
{
    int32_t n = (int32_t)v;
    return n - (v < n);
}

// The inner loop is made for each axis: `along_x` is a constant in all that it calls.
static inline void put_piece(struct thin *thin, bool along_x, int32_t a, int32_t b,
                             int32_t coverage)
{
    if (along_x)
        put(thin, a, b, coverage);
    else
        put(thin, b, a, coverage);
}

// Twice the area between 0 and a side that goes from height u to height v over one pixel, without
// what is below 0, as a fraction.
static inline int32_t area_above(int32_t u, int32_t v, int32_t *below)
{
    int32_t high = u > v ? u : v, low = u > v ? v : u;
    *below = low < 0 ? high - low : 1;
    return low >= 0 ? u + v : high > 0 ? high * high : 0;
}

// The pixels from the edge of the middle one away from it. The side is u and v 256ths beyond
// that edge at the two ends of the piece. Returns what they have together.
static inline int32_t put_beyond(struct thin *thin, bool along_x, int32_t a, int32_t b,
                                 int32_t step, double from, double to, int32_t weight,
                                 int32_t strength)
{
    int32_t u = floor_small(from + ROUNDING), v = floor_small(to + ROUNDING), sum = 0;
    while (u > 0 || v > 0) {
        int32_t below, next_below = 1, next = 0;
        int32_t area = area_above(u, v, &below);
        u -= FULL;
        v -= FULL;
        if (u > 0 || v > 0)
            next = area_above(u, v, &next_below);
        // No factor is above 2^18, so the products are exact, and no quotient of whole numbers
        // of this size is rounded up to the next one.
        int32_t here = next == 0 ? (int32_t)(area / (2.0 * below))
                                 : (int32_t)(((double)area * next_below - (double)next * below) /
                                             (2.0 * below * next_below));
        b += step;
        put_piece(thin, along_x, a, b, here * weight / FULL * strength / FULL);
        sum += here;
    }
    return sum;
}

// The pieces with a in from .. to - 1, which the line reaches.
static inline void cover(struct thin *thin, const struct line *line, bool along_x, int32_t from,
                         int32_t to)
{
    const double half = line->half, step = line->slope * FULL;
    const int32_t height = (int32_t)(2 * half + ROUNDING);
    for (int32_t a = from; a < to; a++) {
        double c = line->b0 + line->slope * (a + 0.5 - line->a0);
        int32_t b = floor_small(c + NEAR);
        double begin = line->a0 > a ? line->a0 : a, end = line->a1 < a + 1 ? line->a1 : a + 1;
        int32_t weight = (int32_t)((end - begin) * FULL + ROUNDING);
        // Over the middle pixel's lower edge, at the piece's two ends.
        double u = (c - b) * FULL - step / 2, v = u + step;
        int32_t rest = height;
        rest -= put_beyond(thin, along_x, a, b, -1, half - u, half - v, weight, line->strength);
        rest -= put_beyond(thin, along_x, a, b, 1, half + u - FULL, half + v - FULL, weight,
                           line->strength);
        // At most 256: no parallelogram holds the corners of a pixel and more.
        put_piece(thin, along_x, a, b, rest * weight / FULL * line->strength / FULL);
    }
}

static void cover_aliased(struct thin *thin, const struct line *line, int32_t from, int32_t to)
{
    for (int32_t a = from; a < to; a++) {
        double middle = a + 0.5;
        if (middle < line->a0 || middle >= line->a1)
            continue;
        double c = line->b0 + line->slope * (middle - line->a0);
        put_piece(thin, line->along_x, a,
                  (int32_t)(line->along_x ? ceil(c - NEAR) - 1 : floor(c + NEAR)), 255);
    }
}

static void cover_band(struct thin *thin, const struct line *line)
{
    const struct pixel_box *e = &thin->extent;
    int32_t from = line->along_x ? e->x0 : thin->row, to = line->along_x ? e->x1 : thin->row + BAND;
    if (!line->along_x && to > e->y1)
        to = e->y1;
    double a0 = line->a0, a1 = line->a1;
    if (line->along_x && line->slope != 0) {
        // The part of the line that comes near the band.
        double reach = line->half / FULL + fabs(line->slope) / 2;
        double low = line->a0 + (thin->row - reach - line->b0) / line->slope;
        double high = line->a0 + (thin->row + BAND + reach - line->b0) / line->slope;
        a0 = fmax(a0, fmin(low, high) - 1);
        a1 = fmin(a1, fmax(low, high) + 1);
    }
    from = (int32_t)clamp(floor(a0), from, to);
    to = (int32_t)clamp(ceil(a1), from, to);
    if (from >= to)
        return;
    int32_t x0 = from, x1 = to;
    if (!line->along_x) {
        double begin = line->b0 + line->slope * (from - line->a0);
        double end = line->b0 + line->slope * (to - line->a0);
        x0 = e->x0;
        x1 = e->x1;
        if (!pixels_near(fmin(begin, end), fmax(begin, end), &x0, &x1))
            return;
    }
    thin->x0 = x0 < thin->x0 ? x0 : thin->x0;
    thin->x1 = x1 > thin->x1 ? x1 : thin->x1;
    if (!thin->antialias)
        cover_aliased(thin, line, from, to);
    else if (line->along_x)
        cover(thin, line, true, from, to);
    else
        cover(thin, line, false, from, to);
}

// ---- the sweep ----

// The first place from `at` on whose bit is `value`, or a place from `end` on.
static size_t next_place(const uint64_t *used, size_t end, size_t at, bool value)
{
    for (size_t w = at / 64; 64 * w < end; w++) {
        uint64_t bits = value ? used[w] : ~used[w];
        if (w == at / 64)
            bits &= ~(uint64_t)0 << (at % 64);
        if (bits != 0)
            return 64 * w + (size_t)__builtin_ctzll(bits);
    }
    return end;
}

// Sends the row, and makes it zero.
static void send_row(struct thin *thin, size_t row, span_function function, void *context)
{
    uint8_t *mask = &thin->mask[row * thin->stride];
    uint64_t *used = &thin->used[row * thin->words];
    size_t last = (size_t)(thin->x1 - thin->extent.x0), end;
    size_t start = next_place(used, last, (size_t)(thin->x0 - thin->extent.x0), true);
    while (start < last) {
        end = next_place(used, last, start, false);
        end = end < last ? end : last;
        struct span span = {.y = thin->row + (int32_t)row,
                            .x = thin->extent.x0 + (int32_t)start,
                            .length = (int32_t)(end - start),
                            .coverage = 255,
                            .mask = mask + start};
        function(context, &span);
        memset(mask + start, 0, end - start);
        start = next_place(used, last, end, true);
    }
    size_t first = (size_t)(thin->x0 - thin->extent.x0) / 64;
    memset(used + first, 0, ((last + 63) / 64 - first) * sizeof *used);
}

// Lines in order[first[i]] .. order[first[i + 1] - 1] start in band i, in their own order.
static void sort_lines(struct thin *thin, size_t bands)
{
    memset(thin->first, 0, (bands + 1) * sizeof *thin->first);
#define BAND_OF(i) ((size_t)(thin->lines[i].row0 - thin->extent.y0) / BAND)
    for (size_t i = 0; i < thin->count; i++)
        thin->first[BAND_OF(i) + 1]++;
    for (size_t b = 0; b < bands; b++)
        thin->first[b + 1] += thin->first[b];
    for (size_t i = 0; i < thin->count; i++)
        thin->order[thin->first[BAND_OF(i)]++] = (uint32_t)i;
#undef BAND_OF
    memmove(thin->first + 1, thin->first, bands * sizeof *thin->first);
    thin->first[0] = 0;
}

// The `active` lines that reach the band and the `count` new ones, both in rising order, become
// the active ones in rising order, so that the lines of a subpath stay together.
static size_t merge_lines(struct thin *thin, size_t active, const uint32_t *fresh, size_t count)
{
    size_t i = 0, j = 0, n = 0;
    while (i < active || j < count) {
        if (j == count || (i < active && thin->active[i] < fresh[j])) {
            uint32_t line = thin->active[i++];
            if (thin->lines[line].row1 > thin->row)
                thin->merged[n++] = line;
        }
        else
            thin->merged[n++] = fresh[j++];
    }
    uint32_t *old = thin->active;
    size_t capacity = thin->active_capacity;
    thin->active = thin->merged;
    thin->active_capacity = thin->merged_capacity;
    thin->merged = old;
    thin->merged_capacity = capacity;
    return n;
}

// One line along an axis, one pixel wide.
static bool is_rectangle(const struct thin *thin)
{
    struct point p = thin->only[0], q = thin->only[1];
    if (thin->taken != 1 || !thin->antialias || (p.x != q.x && p.y != q.y))
        return false;
    struct point d = {p.y == q.y ? 1 : 0, p.y == q.y ? 0 : 1};
    return width_across(thin, d) >= 1 - ROUNDING;
}

static void send_rectangle(const struct thin *thin, span_function function, void *context)
{
    struct point p = thin->only[0], q = thin->only[1];
    double x = p.y == q.y ? 0 : 0.5, y = 0.5 - x;
    struct box box = {fmin(p.x, q.x) - x, fmin(p.y, q.y) - y, fmax(p.x, q.x) + x,
                      fmax(p.y, q.y) + y};
    raster_rect(box, thin->clip, true, function, context);
}

bool thin_sweep(struct thin *thin, span_function function, void *context)
{
    if (thin->failed)
        return false;
    if (is_rectangle(thin)) {
        send_rectangle(thin, function, context);
        return true;
    }
    if (thin->count == 0)
        return true;

    const struct pixel_box e = thin->extent;
    const size_t bands = ((size_t)(e.y1 - e.y0) + BAND - 1) / BAND;
    thin->words = ((size_t)(e.x1 - e.x0) + 63) / 64;
    thin->stride = 64 * thin->words;
    if (!NEED(thin->order, thin->order_capacity, thin->count) ||
        !NEED(thin->active, thin->active_capacity, thin->count) ||
        !NEED(thin->merged, thin->merged_capacity, thin->count) ||
        !NEED(thin->first, thin->first_capacity, bands + 1) ||
        !NEED(thin->mask, thin->mask_capacity, BAND * thin->stride) ||
        !NEED(thin->sums, thin->sum_capacity, BAND * thin->stride) ||
        !NEED(thin->added, thin->added_capacity, BAND * thin->stride) ||
        !NEED(thin->used, thin->used_capacity, BAND * thin->words))
        return false;
    sort_lines(thin, bands);

    size_t active = 0;
    for (size_t band = 0; band < bands; band++) {
        thin->row = e.y0 + (int32_t)(band * BAND);
        active = merge_lines(thin, active, thin->order + thin->first[band],
                             thin->first[band + 1] - thin->first[band]);
        thin->x0 = INT32_MAX;
        thin->x1 = INT32_MIN;
        for (size_t i = 0, next; i < active; i = next) {
            uint32_t subpath = thin->lines[thin->active[i]].subpath;
            for (next = i + 1; next < active; next++)
                if (thin->lines[thin->active[next]].subpath != subpath)
                    break;
            thin->alone = next == i + 1;
            for (size_t k = i; k < next; k++)
                cover_band(thin, &thin->lines[thin->active[k]]);
            unite_subpath(thin);
        }
        for (size_t row = 0; thin->x0 < thin->x1 && row < BAND && thin->row + (int32_t)row < e.y1;
             row++)
            send_row(thin, row, function, context);
    }
    return true;
}
