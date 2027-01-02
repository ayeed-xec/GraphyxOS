// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

#include "thin.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

enum {
    BAND = 64, // rows that are made together
    // Around the rows and columns that are reported, for what lines write beyond them: then no
    // single pixel needs a test. cover_band says why this is enough.
    MARGIN = 8,
    CHUNK = 64,  // columns
    PIECES = 16, // that are made together
    FULL = 256,
    STRONG = 1 << 16, // the strength of a pen one pixel wide
    REACH = 3,        // a piece covers no pixel further than this from its middle
};

// Lines are cut here, beyond every clip box. What is left is exact to 2^-30.
#define FAR (4 * (double)RASTER_MAX_SIZE)

// A matrix or a division may end this much below a whole number of 256ths.
#define ROUNDING 0x1p-20
// A line that runs more along the other axis than the one it goes on from starts this much earlier.
#define EARLY 0.5
// Lines shorter than SHORT paint more than their length: a quarter of what is missing to it, and
// half of that where they go on from another line. Below SHORTEST that goes to nothing.
#define SHORT 0.75
#define SHORTEST 0x1p-16
// A middle this close to an edge between pixels is on it.
#define NEAR 0x1p-28

// `a` is the axis the line runs more along and `b` the other.
struct line {
    double a0, a1, b0; // a0 < a1, and b at a0
    double slope;
    double half;        // of the parallelogram's extent along b, in 256ths
    int32_t height;     // the same, both halves, without the fraction
    int32_t strength;   // in 65536ths
    int32_t row0, row1; // the rows it can touch, inside the clip
    bool along_x;
    bool level;    // along an axis
    double weight; // of a piece as long as a column, in 256ths
};

struct thin {
    double width; // of the pen, in pixels
    double share; // of it that paints
    bool caps;
    struct pixel_box clip, extent;
    struct box box; // of the centre lines
    struct pixel_box painted;
    bool antialias, failed;

    struct point start, at;
    // Where the last line ended, and along what it ran. NAN after one along an axis.
    struct point ended;
    bool ended_along_x;

    struct line *lines;
    size_t count, capacity;
    // Lines with a length and lines without one, also those outside the clip; 2 stands for more.
    int taken, points;
    struct point only[2]; // the last one taken, or the last point while there is none

    // For a sweep. `mask` and `touched` are zero between bands.
    uint32_t *order, *active, *merged;
    size_t order_capacity, active_capacity, merged_capacity;
    size_t *first; // into `order`, for each band
    size_t first_capacity;
    uint8_t *mask; // BAND rows of the extent with a margin on each side
    size_t mask_capacity;
    bool *touched; // for each CHUNK of columns of `mask`: lines of the band can have written there
    size_t touched_capacity;
    struct run {
        size_t from, to;
    } *runs; // of touched chunks
    size_t runs_capacity;
    size_t stride, chunks; // of a row of `mask`
    int32_t row;           // the first of the band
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
    free(thin->touched);
    free(thin->runs);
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
    // Both columns of the matrix are as long and at right angles: the pen stays a circle.
    double x = m->a * m->a + m->b * m->b, y = m->c * m->c + m->d * m->d;
    if (fabs(x - y) > ROUNDING * squares || fabs(m->a * m->c + m->b * m->d) > ROUNDING * squares)
        return false;
    return w * sqrt(squares / 2) <= 1 + ROUNDING;
}

bool thin_begin(struct thin *thin, const struct affine *m, const struct thin_pen *pen,
                struct pixel_box clip, bool antialias)
{
    thin->count = 0;
    thin->taken = thin->points = 0;
    thin->failed = false;
    thin->start = thin->at = thin->ended = (struct point){NAN, NAN};
    thin->box = (struct box){INFINITY, INFINITY, -INFINITY, -INFINITY};
    thin->extent = (struct pixel_box){INT32_MAX, INT32_MAX, INT32_MIN, INT32_MIN};
    if (clip.x0 < -RASTER_MAX_SIZE || clip.y0 < -RASTER_MAX_SIZE || clip.x1 > RASTER_MAX_SIZE ||
        clip.y1 > RASTER_MAX_SIZE)
        return false;
    thin->width = fmin(fabs(pen->width) * sqrt(fabs(m->a * m->d - m->b * m->c)), 1);
    thin->share = pen->share;
    thin->caps = pen->caps;
    thin->clip = clip;
    thin->antialias = antialias;
    return true;
}

// ---- lines ----

// floor() for the numbers that are left after the cuts; it is a call on x86_64.
static inline int32_t floor_small(double v)
{
    int32_t n = (int32_t)v;
    return n - (v < n);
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
    double lo = clamp(floor(from) - (double)REACH, *low, *high),
           hi = clamp(ceil(to) + (double)REACH, *low, *high);
    *low = (int32_t)lo;
    *high = (int32_t)hi;
    return *low < *high;
}

static bool add_line(struct thin *thin, struct point p, struct point q)
{
    struct point d = {q.x - p.x, q.y - p.y};
    if (!isfinite(d.x) || !isfinite(d.y))
        return true;
    const bool point = d.x == 0 && d.y == 0;
    if (!point || thin->taken == 0) {
        thin->only[0] = p;
        thin->only[1] = q;
    }
    if (point) {
        thin->points += thin->points < 2;
        return true;
    }
    thin->taken += thin->taken < 2;
    thin->box =
        (struct box){fmin(thin->box.x0, fmin(p.x, q.x)), fmin(thin->box.y0, fmin(p.y, q.y)),
                     fmax(thin->box.x1, fmax(p.x, q.x)), fmax(thin->box.y1, fmax(p.y, q.y))};
    // Decided in single precision, as on macOS; the same both ways counts as steep.
    const float run = (float)fabs(d.x), rise = (float)fabs(d.y);
    struct line line = {.along_x = d.y == 0 || (d.x != 0 && run > rise),
                        .level = d.x == 0 || d.y == 0};
    double b1;
    if (line.along_x)
        line.a0 = p.x, line.b0 = p.y, line.a1 = q.x, b1 = q.y;
    else
        line.a0 = p.y, line.b0 = p.x, line.a1 = q.y, b1 = q.x;
    line.slope = (b1 - line.b0) / (line.a1 - line.a0);
    line.strength = (int32_t)(thin->width * thin->share * (double)STRONG + ROUNDING);
    line.half = sqrt(1 + line.slope * line.slope) * ((double)FULL / 2);
    const bool goes_on = p.x == thin->ended.x && p.y == thin->ended.y;
    const double length = fmax(sqrt(d.x * d.x + d.y * d.y), SHORTEST),
                 reach = fabs(line.a1 - line.a0);
    double more = length < SHORT ? (SHORT / length - 1) / 4 : 0;
    double early = 0;
    if (!line.level && goes_on && line.along_x != thin->ended_along_x) {
        early = line.a0 < line.a1 ? -EARLY : EARLY;
        line.a0 += early;
        line.b0 += line.slope * early;
    }
    // The early part has no more weight than any other line.
    more *= (goes_on ? 0.5 : 1) * reach / (reach + fabs(early));
    line.weight = (double)FULL * (1 + more);
    thin->ended = line.level ? (struct point){NAN, NAN} : q;
    thin->ended_along_x = line.along_x;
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
    line.height = (int32_t)(2 * line.half + ROUNDING);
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

// The place in `mask` of a pixel, in the margins too.
static inline size_t place_of(const struct thin *thin, int32_t x, int32_t y)
{
    return (size_t)(y - thin->row + MARGIN) * thin->stride + (size_t)(x - thin->extent.x0 + MARGIN);
}

// Coverage, 0 or more, of a piece at an end of its line: it is added to what is there.
static inline void add(uint8_t *at, int32_t coverage)
{
    int32_t sum = *at + coverage;
    *at = (uint8_t)(sum > 255 ? 255 : sum);
}

// Of a piece between the ends: the larger of the two and a quarter of the other.
static inline void merge(uint8_t *at, int32_t coverage)
{
    int32_t old = *at, large = old > coverage ? old : coverage, small = old + coverage - large;
    int32_t both = large + (small >> 2);
    *at = (uint8_t)(both > 255 ? 255 : both);
}

static void put(struct thin *thin, size_t place, int32_t coverage, bool end)
{
    if (end)
        add(&thin->mask[place], coverage);
    else
        merge(&thin->mask[place], coverage);
}

// Twice the area between 0 and a side that goes from height `high` to height `low` over one pixel,
// without what is below 0, as a fraction.
static inline int32_t area_above(int32_t high, int32_t low, int32_t *below)
{
    *below = low < 0 ? high - low : 1;
    return low >= 0 ? high + low : high > 0 ? high * high : 0;
}

// At most 2^15 in 256ths, by a strength in 65536ths.
static inline int32_t weaken(int32_t coverage, int32_t strength)
{
    return (int32_t)((uint32_t)coverage * (uint32_t)strength >> 16);
}

// What a line covers beyond the pixel of its middle, on one side, where it reaches `high` and `low`
// 256ths beyond that pixel's edge at the two ends of the piece. Paints those pixels, which are
// `step` apart, and returns what they have together.
static int32_t put_beyond(struct thin *thin, size_t place, ptrdiff_t step, int32_t high,
                          int32_t low, int32_t weight, int32_t strength, bool end)
{
    int32_t sum = 0;
    while (high > 0) {
        int32_t below, next_below = 1, next = 0;
        int32_t area = area_above(high, low, &below);
        high -= FULL;
        low -= FULL;
        if (high > 0)
            next = area_above(high, low, &next_below);
        // No factor is above 2^18, so the products are exact, and no quotient of whole numbers
        // of this size is rounded up to the next one.
        int32_t here = (int32_t)(((double)area * next_below - (double)next * below) /
                                 (2.0 * below * next_below));
        place += (size_t)step;
        put(thin, place, weaken(here * weight / FULL, strength), end);
        sum += here;
    }
    return sum;
}

// Pieces of one line, one after the other.
struct pieces {
    int32_t b[PIECES]; // the pixel of the middle
    // How far the piece reaches beyond that pixel, below [0] and above [1], in 256ths, and how far
    // at its other end.
    int32_t high[2][PIECES], low[2][PIECES];
    // The coverage of the pixels below, above and of the middle, where the piece is whole and
    // reaches no others.
    int32_t beyond[2][PIECES], middle[PIECES];
};

// Makes `count` pieces from `from` on, a multiple of 4. The loops have no branches and no calls, so
// that the compiler does several pieces at once.
static inline void make_pieces(const struct line *line, int32_t from, int32_t count,
                               struct pieces *out)
{
    const double half = line->half, step = line->slope * (double)FULL;
    const double a0 = line->a0, b0 = line->b0, slope = line->slope;
    for (int32_t i = 0; i < count; i++) {
        double c = b0 + slope * (from + i + 0.5 - a0);
        int32_t b = floor_small(c + NEAR);
        // Over the middle pixel's lower edge, at the piece's two ends.
        double u = (c - b) * (double)FULL - step / 2, v = u + step;
        double least = u < v ? u : v, most = u < v ? v : u;
        out->b[i] = b;
        out->high[0][i] = floor_small(half - least + ROUNDING);
        out->low[0][i] = floor_small(half - most + ROUNDING);
        out->high[1][i] = floor_small(half + most - (double)FULL + ROUNDING);
        out->low[1][i] = floor_small(half + least - (double)FULL + ROUNDING);
    }
    const int32_t height = line->height, strength = line->strength;
    for (int32_t i = 0; i < count; i++)
        out->middle[i] = height;
    for (int side = 0; side < 2; side++) {
        const int32_t *highs = out->high[side], *lows = out->low[side];
        int32_t *beyond = out->beyond[side], *middle = out->middle;
        for (int32_t i = 0; i < count; i++) {
            int32_t high = highs[i], low = lows[i], up = high > 0 ? high : 0;
            int32_t width = high > low ? high - low : 1;
            // A square of at most 2^16 and a divisor of at most 2^10 are exact in a float, and the
            // quotient, which is below 2^8, is not rounded up to a whole number.
            int32_t corner = (int32_t)((float)up * (float)up / (float)(2 * width));
            int32_t area = low < 0 ? corner : (high + low) >> 1;
            beyond[i] = area;
            middle[i] -= area;
        }
    }
    if (strength == STRONG)
        return;
    for (int32_t i = 0; i < count; i++) {
        out->beyond[0][i] = weaken(out->beyond[0][i], strength);
        out->beyond[1][i] = weaken(out->beyond[1][i], strength);
        out->middle[i] = weaken(out->middle[i], strength);
    }
}

// The same for piece `i` of `p` at `a`, when the line starts or ends in it or it reaches further.
static void put_odd_piece(struct thin *thin, const struct line *line, const struct pieces *p,
                          int32_t i, int32_t a, size_t place, ptrdiff_t up, bool end_piece)
{
    double begin = line->a0 > a ? line->a0 : a, end = line->a1 < a + 1 ? line->a1 : a + 1;
    int32_t weight = (int32_t)((end - begin) * line->weight + ROUNDING), rest = line->height;
    rest -= put_beyond(thin, place, -up, p->high[0][i], p->low[0][i], weight, line->strength,
                       end_piece);
    rest -=
        put_beyond(thin, place, up, p->high[1][i], p->low[1][i], weight, line->strength, end_piece);
    put(thin, place, weaken(rest * weight / FULL, line->strength), end_piece);
}

// The pieces with a in from .. to - 1, which the line reaches.
static void cover(struct thin *thin, const struct line *line, int32_t from, int32_t to)
{
    const int32_t first = floor_small(line->a0), last = -floor_small(-line->a1) - 1;
    const ptrdiff_t stride = (ptrdiff_t)thin->stride;
    const ptrdiff_t along = line->along_x ? 1 : stride, up = line->along_x ? stride : 1;
    const ptrdiff_t origin = (MARGIN - (ptrdiff_t)thin->row) * stride + MARGIN - thin->extent.x0;
    uint8_t *mask = thin->mask;
    struct pieces p;
    for (int32_t count; from < to; from += count) {
        count = to - from < PIECES ? to - from : PIECES;
        make_pieces(line, from, (count + 3) / 4 * 4, &p);
        for (int32_t i = 0; i < count; i++) {
            int32_t a = from + i;
            size_t place = (size_t)(origin + a * along + p.b[i] * up);
            bool end = a == first || a == last;
            if (end || p.high[0][i] > FULL || p.high[1][i] > FULL) {
                put_odd_piece(thin, line, &p, i, a, place, up, end);
                continue;
            }
            merge(mask + place - up, p.beyond[0][i]);
            merge(mask + place, p.middle[i]);
            merge(mask + place + up, p.beyond[1][i]);
        }
    }
}

static void cover_aliased(struct thin *thin, const struct line *line, int32_t from, int32_t to)
{
    for (int32_t a = from; a < to; a++) {
        double c = line->b0 + line->slope * (a + 0.5 - line->a0);
        size_t place = line->along_x ? place_of(thin, a, -floor_small(-(c - NEAR)) - 1)
                                     : place_of(thin, floor_small(c + NEAR), a);
        thin->mask[place] = 255;
    }
}

// Paints the line's pieces in the band and some more.
static void cover_band(struct thin *thin, const struct line *line)
{
    const struct pixel_box *e = &thin->extent;
    const bool along_x = line->along_x;
    const int32_t end_row = thin->row + BAND < e->y1 ? thin->row + BAND : e->y1;
    const double a_low = along_x ? e->x0 : thin->row, a_high = along_x ? e->x1 : end_row;
    const double b_low = along_x ? thin->row : e->x0, b_high = along_x ? end_row : e->x1;
    double a0 = line->a0 > a_low ? line->a0 : a_low, a1 = line->a1 < a_high ? line->a1 : a_high;
    if (!(a0 < a1))
        return;
    // A piece reaches less than 1.5 from its middle, so those whose middle is further from the
    // pixels that are reported can be left out. Where the line goes further than that, it is cut 1
    // beyond there, and the piece in which it is cut has its middle less than 1 further out. So
    // a middle is at most 3.5 outside, and no piece writes more than 2 pixels from the one of its
    // middle, which is less than MARGIN.
    double begin = line->b0 + line->slope * (a0 - line->a0);
    double end = line->b0 + line->slope * (a1 - line->a0);
    double least = begin < end ? begin : end, most = begin < end ? end : begin;
    if (most < b_low - 2 || least > b_high + 2)
        return;
    if (least < b_low - 2 || most > b_high + 2) {
        double low = line->a0 + (b_low - 1.5 - line->b0) / line->slope;
        double high = line->a0 + (b_high + 1.5 - line->b0) / line->slope;
        a0 = clamp((low < high ? low : high) - 1, a0, a1);
        a1 = clamp((low < high ? high : low) + 1, a0, a1);
    }
    int32_t from = floor_small(a0), to = -floor_small(-a1);
    if (along_x)
        least = from, most = to;
    int32_t x0 = e->x0 - MARGIN, x1 = e->x1 + MARGIN; // the margins must be cleared too
    if (from >= to || !pixels_near(least, most, &x0, &x1))
        return;
    size_t first = (size_t)(x0 - e->x0 + MARGIN) / CHUNK;
    size_t last = (size_t)(x1 - 1 - e->x0 + MARGIN) / CHUNK;
    memset(thin->touched + first, true, last - first + 1);
    if (!thin->antialias)
        cover_aliased(thin, line, from, to);
    else
        cover(thin, line, from, to);
}

// ---- the sweep ----

// Bit n says that byte n of a chunk is not 0.
static inline uint64_t chunk_bits(const uint8_t *chunk)
{
    const uint64_t low = 0x7f7f7f7f7f7f7f7f;
    uint64_t bits = 0;
    for (int i = 0; i < CHUNK / 8; i++) {
        uint64_t bytes;
        memcpy(&bytes, chunk + 8 * i, 8);
        // The top bit of each byte, and then those together in the top byte.
        bytes = (((bytes & low) + low) | bytes) & ~low;
        bits |= (bytes >> 7) * 0x0102040810204080 >> 56 << 8 * i;
    }
    return bits;
}

// The pixels less than half the pen outside the box of the lines: no others are painted.
static struct pixel_box painted_box(const struct thin *thin)
{
    const struct pixel_box *e = &thin->extent;
    const struct box *b = &thin->box;
    const double half = thin->width / 2;
    return (struct pixel_box){
        (int32_t)clamp(floor(b->x0 - half + NEAR), e->x0, e->x1),
        (int32_t)clamp(floor(b->y0 - half + NEAR), e->y0, e->y1),
        (int32_t)clamp(ceil(b->x1 + half - NEAR), e->x0, e->x1),
        (int32_t)clamp(ceil(b->y1 + half - NEAR), e->y0, e->y1),
    };
}

// Sends what the chunks from .. to - 1 of a row have. Their last column is empty, because what a
// line touches is counted one column further than it writes.
static void send_chunks(const struct thin *thin, size_t row, size_t from, size_t to,
                        span_function function, void *context)
{
    const uint8_t *mask = &thin->mask[(row + MARGIN) * thin->stride];
    const size_t first = MARGIN + (size_t)(thin->painted.x0 - thin->extent.x0);
    const size_t last = MARGIN + (size_t)(thin->painted.x1 - thin->extent.x0);
    struct span span = {.y = thin->row + (int32_t)row, .coverage = 255};
    size_t start = 0;
    uint64_t before = 0; // 1 inside a span
    for (size_t chunk = from; chunk < to; chunk++) {
        uint64_t bits = chunk_bits(mask + chunk * CHUNK);
        if (chunk * CHUNK < first)
            bits &= first >= (chunk + 1) * CHUNK ? 0 : ~(uint64_t)0 << (first - chunk * CHUNK);
        if ((chunk + 1) * CHUNK > last)
            bits &= last <= chunk * CHUNK ? 0 : ~(uint64_t)0 >> ((chunk + 1) * CHUNK - last);
        // Where spans start and end, in turn.
        uint64_t edges = bits ^ (bits << 1 | before);
        for (bool inside = before; edges != 0; edges &= edges - 1, inside = !inside) {
            size_t at = chunk * CHUNK + (size_t)__builtin_ctzll(edges);
            if (!inside) {
                start = at;
                continue;
            }
            span.x = thin->extent.x0 + (int32_t)(start - MARGIN);
            span.length = (int32_t)(at - start);
            span.mask = mask + start;
            function(context, &span);
        }
        before = bits >> 63;
    }
}

static size_t find_runs(struct thin *thin)
{
    size_t count = 0;
    for (size_t i = 0; i < thin->chunks; i++) {
        if (!thin->touched[i])
            continue;
        if (i == 0 || !thin->touched[i - 1])
            thin->runs[count++].from = i;
        thin->runs[count - 1].to = i + 1;
    }
    return count;
}

// Sends the band's rows, and makes all zero again.
static void send_band(struct thin *thin, span_function function, void *context)
{
    const size_t runs = find_runs(thin);
    for (size_t row = 0; row < BAND; row++) {
        int32_t y = thin->row + (int32_t)row;
        if (y < thin->painted.y0 || y >= thin->painted.y1)
            continue;
        for (size_t i = 0; i < runs; i++)
            send_chunks(thin, row, thin->runs[i].from, thin->runs[i].to, function, context);
    }
    for (size_t i = 0; i < runs; i++) {
        const size_t from = thin->runs[i].from, count = thin->runs[i].to - from;
        for (size_t row = 0; row < BAND + 2 * MARGIN; row++)
            memset(&thin->mask[row * thin->stride + from * CHUNK], 0, count * CHUNK);
        memset(&thin->touched[from], 0, count * sizeof *thin->touched);
    }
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
// the active ones in rising order, because what lines give together depends on their order.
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

// How much of the pixel `p` lies between `from` and `to`, in 255ths: the lower edge rounded down to
// a 256th and the upper one to the 256th before it.
static int32_t part_of(int32_t p, double from, double to)
{
    double low = clamp(from - p, 0, 1), high = clamp(to - p, 0, 1);
    int32_t part =
        (int32_t)ceil(high * (double)FULL - NEAR) - 1 - (int32_t)floor(low * (double)FULL + NEAR);
    return high > low && part > 0 ? part : 0;
}

// The stroke that is one line along an axis, or one point: a rectangle. Caps that are not flat
// make it longer at both ends.
static bool is_rectangle(const struct thin *thin)
{
    struct point p = thin->only[0], q = thin->only[1];
    if (!thin->antialias || thin->share < 1)
        return false;
    return thin->taken == 0 ? thin->points == 1 && thin->caps
                            : thin->taken == 1 && (p.x == q.x || p.y == q.y);
}

static void send_rectangle(const struct thin *thin, span_function function, void *context)
{
    const struct point p = thin->only[0], q = thin->only[1];
    const double half = thin->width / 2, cap = thin->caps ? half : 0;
    const double x = p.x == q.x && p.y != q.y ? half : cap,
                 y = p.y == q.y && p.x != q.x ? half : cap;
    struct box box = {fmin(p.x, q.x) - x, fmin(p.y, q.y) - y, fmax(p.x, q.x) + x,
                      fmax(p.y, q.y) + y};
    const struct pixel_box *c = &thin->clip;
    struct pixel_box in = {
        (int32_t)clamp(floor(box.x0), c->x0, c->x1), (int32_t)clamp(floor(box.y0), c->y0, c->y1),
        (int32_t)clamp(ceil(box.x1), c->x0, c->x1), (int32_t)clamp(ceil(box.y1), c->y0, c->y1)};

    for (int32_t row = in.y0; row < in.y1; row++) {
        const int32_t part = part_of(row, box.y0, box.y1);
        for (int32_t at = in.x0; part > 0 && at < in.x1;) {
            const int32_t across = part_of(at, box.x0, box.x1);
            // Every pixel between the first and the last one is whole.
            const int32_t next = across == 255 && in.x1 - 1 > at + 1 ? in.x1 - 1 : at + 1;
            struct span span = {row, at, next - at, (uint8_t)(across * part / 255), NULL};
            if (span.coverage > 0)
                function(context, &span);
            at = next;
        }
    }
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
    thin->chunks = ((size_t)(e.x1 - e.x0) + 2 * MARGIN + CHUNK - 1) / CHUNK;
    thin->stride = CHUNK * thin->chunks;
    const size_t places = (BAND + 2 * MARGIN) * thin->stride;
    if (!NEED(thin->order, thin->order_capacity, thin->count) ||
        !NEED(thin->active, thin->active_capacity, thin->count) ||
        !NEED(thin->merged, thin->merged_capacity, thin->count) ||
        !NEED(thin->first, thin->first_capacity, bands + 1) ||
        !NEED(thin->mask, thin->mask_capacity, places) ||
        !NEED(thin->touched, thin->touched_capacity, thin->chunks) ||
        !NEED(thin->runs, thin->runs_capacity, thin->chunks))
        return false;
    sort_lines(thin, bands);
    thin->painted = painted_box(thin);

    size_t active = 0;
    for (size_t band = 0; band < bands; band++) {
        thin->row = e.y0 + (int32_t)(band * BAND);
        active = merge_lines(thin, active, thin->order + thin->first[band],
                             thin->first[band + 1] - thin->first[band]);
        for (size_t i = 0; i < active; i++)
            cover_band(thin, &thin->lines[thin->active[i]]);
        if (active > 0)
            send_band(thin, function, context);
    }
    return true;
}
