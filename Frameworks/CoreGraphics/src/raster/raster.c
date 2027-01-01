// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// The rasteriser (ADR-894). Lines become edges on a grid of 1/256 pixel. Each edge adds the
// signed area it leaves to its right to the cells it passes, in integers, and a running sum
// along the row turns that into the coverage of every pixel.
//
// The two numbers of a cell in the design, cover and area, are kept as one: an edge piece of
// height `d` in cell c whose two ends lie `s` (summed) from the cell's left side covers
// d * (2 * ONE - s) of that cell and d * 2 * ONE of every cell after it. So it adds
// d * (2 * ONE - s) to cell c and d * s to cell c + 1, and the plain running sum of the cells
// is the covered area in units of 1 / FULL pixel.

#include "raster.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

#if defined(__SSE2__)
#include <emmintrin.h>
#define HAVE_SIMD 1
#elif defined(__AARCH64EL__) && defined(__ARM_NEON)
#include <arm_neon.h>
#define HAVE_SIMD 1
#else
#define HAVE_SIMD 0
#endif

enum {
    BITS = RASTER_SUBPIXEL_BITS,
    ONE = 1 << BITS,
    HALF = ONE / 2,
    FULL_BITS = 2 * BITS + 1,
    FULL = 1 << FULL_BITS, // the running sum of a pixel that is covered once

    // Lines are cut to +-LIMIT pixels before they become integers. The differences of two
    // such coordinates are at most 2^(23 + BITS), so their products fit in 64 bits.
    LIMIT = 1 << 22,

    GROUP_BITS = 2, // one touched bit for each group of 4 cells
    GROUP = 1 << GROUP_BITS,

    // A run of one coverage gets a span of its own from this length on. A shorter one that
    // touches a mask becomes part of the mask, which costs less than one more call.
    SOLID_MIN = 16,

    // Up to this many edges in a row the running sum cannot leave 32 bits.
    NARROW_EDGES = 1 << (31 - FULL_BITS),
    WIDE_CHUNK = NARROW_EDGES / 2,

    // Without anti-aliasing: does a centre that lies exactly on a horizontal edge belong to the
    // shape on the side of larger y (1), which is below it here, or of smaller y (0)?
    CENTRE_TIE_TO_LARGER_Y = 1,
};

_Static_assert(BITS >= 1 && BITS <= 8, "the products of coordinates must fit in 64 bits");

// From (x0, y0) to (x1, y1) with y0 < y1, on the subpixel grid. `sign` is -1 when the path ran
// the other way. An edge is the same whichever way it was drawn, so two shapes that share one
// get exact complements.
struct edge {
    int32_t x0, y0, x1, y1;
    int32_t sign;
};

// What the edges kept so far span, on the subpixel grid, x inside the clip.
struct extent {
    int32_t x0, y0, x1, y1;
};

struct raster {
    struct pixel_box clip;
    bool antialias;
    bool failed; // an edge was lost: no memory, or too many

    struct edge *edges;
    size_t edge_count, edge_capacity;
    struct extent extent;

    // The subpath being received and what to go back to when it turns out not to be finite.
    bool open, finite;
    struct point start, current;
    int32_t current_x, current_y; // on the grid, when current_near
    bool current_near;
    size_t subpath_edges;
    struct extent subpath_extent;

    // Working memory of raster_sweep. `cells` and `touched` are all zero between calls.
    uint32_t *order, *active;
    size_t order_capacity, active_capacity;
    size_t *band_first;
    size_t band_capacity;
    uint32_t *cells;
    size_t cell_capacity;
    uint64_t *touched;
    size_t touched_capacity;
    uint8_t *mask;
    size_t mask_capacity;
    int64_t *wide;
    size_t wide_capacity;
};

static int32_t min32(int32_t a, int32_t b)
{
    return a < b ? a : b;
}

static int32_t max32(int32_t a, int32_t b)
{
    return a > b ? a : b;
}

// ---- memory ----

struct raster *raster_create(void)
{
    return calloc(1, sizeof(struct raster));
}

void raster_destroy(struct raster *raster)
{
    if (raster == NULL)
        return;
    free(raster->edges);
    free(raster->order);
    free(raster->active);
    free(raster->band_first);
    free(raster->cells);
    free(raster->touched);
    free(raster->mask);
    free(raster->wide);
    free(raster);
}

// Room for `need` elements, all zero when it is new. The old contents are lost; without memory
// the old block stays.
static bool reserve_zeroed(void **block, size_t *capacity, size_t need, size_t size)
{
    if (need <= *capacity)
        return true;
    size_t grown = need;
    if (*capacity <= SIZE_MAX / 2 && *capacity + *capacity / 2 > need)
        grown = *capacity + *capacity / 2;
    void *fresh = calloc(grown, size);
    if (fresh == NULL)
        return false;
    free(*block);
    *block = fresh;
    *capacity = grown;
    return true;
}

#define RESERVE(pointer, capacity, need)                                                           \
    reserve_zeroed((void **)&(pointer), &(capacity), need, sizeof *(pointer))

static bool grow_edges(struct raster *r)
{
    // A power of two, and so is the limit.
    const size_t grown = r->edge_capacity == 0 ? 64 : r->edge_capacity * 2;
    if (grown > RASTER_MAX_EDGES)
        return false;
    struct edge *edges = realloc(r->edges, grown * sizeof(struct edge));
    if (edges == NULL)
        return false;
    r->edges = edges;
    r->edge_capacity = grown;
    return true;
}

// ---- from doubles to the grid ----

// The nearest grid line, the larger one in a tie. |v| <= LIMIT.
static int32_t to_grid(double v)
{
    const double scaled = v * ONE;
    int32_t whole = (int32_t)scaled;
    whole -= (double)whole > scaled; // floor
    return whole + (scaled - (double)whole >= 0.5);
}

static bool is_near(struct point p)
{
    return fabs(p.x) <= LIMIT && fabs(p.y) <= LIMIT;
}

// Keeps the part of a line on the grid that can change a pixel of the clip.
static bool add_edge(struct raster *r, int32_t x0, int32_t y0, int32_t x1, int32_t y1)
{
    if (y0 == y1)
        return true;
    struct edge e = {x0, y0, x1, y1, 1};
    if (y0 > y1)
        e = (struct edge){x1, y1, x0, y0, -1};
    if (e.y1 <= r->clip.y0 * ONE || e.y0 >= r->clip.y1 * ONE)
        return true;

    const int32_t left = r->clip.x0 * ONE, right = r->clip.x1 * ONE;
    int32_t low = min32(x0, x1), high = max32(x0, x1);
    if (low >= right) {
        // Nothing to its right is visible, but what lies to its left may be inside the shape.
        r->extent.x1 = right;
        return true;
    }
    if (high <= left) {
        e.x0 = e.x1 = left;
        high = left;
    }
    if (r->edge_count == r->edge_capacity && !grow_edges(r)) {
        r->failed = true;
        return false;
    }
    r->edges[r->edge_count++] = e;
    r->extent.x0 = min32(r->extent.x0, max32(low, left));
    r->extent.x1 = max32(r->extent.x1, min32(high, right));
    r->extent.y0 = min32(r->extent.y0, e.y0);
    r->extent.y1 = max32(r->extent.y1, e.y1);
    return true;
}

// A line as x * dy - y * dx = offset. The offset is a difference of two products that may be
// equal in all but their last digits, for a line that comes from far away and passes near the
// origin; it is computed so that only its own last digit is rounded.
struct line {
    struct point a, b;
    double dx, dy, offset;
};

// The power of two at which p's larger coordinate is below 1.
static int exponent_of(struct point p)
{
    int exponent;
    (void)frexp(fmax(fabs(p.x), fabs(p.y)), &exponent);
    return exponent;
}

// No coordinate may be above a quarter of the largest double.
static struct line make_line(struct point a, struct point b)
{
    const int ea = exponent_of(a), eb = exponent_of(b), most = ea > eb ? ea : eb;
    const struct point p = {ldexp(a.x, -ea), ldexp(a.y, -ea)};
    const struct point q = {ldexp(b.x, -eb), ldexp(b.y, -eb)};
    const double second = p.y * q.x;
    const double cross = fma(p.x, q.y, -second) + fma(-p.y, q.x, second);
    return (struct line){a, b, ldexp(b.x, -most) - ldexp(a.x, -most),
                         ldexp(b.y, -most) - ldexp(a.y, -most), ldexp(cross, ea + eb - most)};
}

static double between_ends(double v, double a, double b)
{
    // A quotient that is not a number, from a line that is flat to the last digit, becomes an
    // end too.
    return fmin(fmax(v, fmin(a, b)), fmax(a, b));
}

static double x_on_line(const struct line *l, double y)
{
    return between_ends((l->offset + y * l->dx) / l->dy, l->a.x, l->b.x);
}

static double y_on_line(const struct line *l, double x)
{
    return between_ends((x * l->dy - l->offset) / l->dx, l->a.y, l->b.y);
}

// A line with an end beyond LIMIT. It is cut at +-LIMIT: above and below the rest is dropped,
// on the left and right it becomes a vertical line there. The cut points do not depend on the
// clip or on the line's direction. They are rounded to the grid, which may move the visible
// part by up to half a grid step; nearer lines are not touched by this.
static bool add_far_line(struct raster *r, struct point a, struct point b)
{
    const bool swap = a.y > b.y;
    if (a.y == b.y)
        return true;
    if (swap) {
        const struct point t = a;
        a = b;
        b = t;
    }
    // A quarter of each coordinate, so that no difference overflows.
    const double limit = LIMIT / 4.0;
    a.x /= 4;
    a.y /= 4;
    b.x /= 4;
    b.y /= 4;
    if (b.y <= -limit || a.y >= limit || a.y == b.y)
        return true;

    const struct line whole = make_line(a, b);
    struct point points[4];
    int count = 0;
    struct point first = a, last = b;
    if (a.y < -limit)
        first = (struct point){x_on_line(&whole, -limit), -limit};
    if (b.y > limit)
        last = (struct point){x_on_line(&whole, limit), limit};
    points[count++] = first;
    const double towards = first.x < last.x ? limit : -limit;
    for (int i = 0; i < 2; i++) {
        const double side = i == 0 ? -towards : towards;
        if ((first.x < side && side < last.x) || (last.x < side && side < first.x)) {
            const double above = points[count - 1].y;
            const double y = y_on_line(&whole, side);
            points[count++] = (struct point){side, fmin(fmax(y, above), last.y)};
        }
    }
    points[count++] = last;

    int32_t x[4], y[4];
    for (int i = 0; i < count; i++) {
        x[i] = to_grid(fmin(fmax(points[i].x, -limit), limit) * 4);
        y[i] = to_grid(points[i].y * 4);
    }
    for (int i = 0; i + 1 < count; i++) {
        const int from = swap ? i + 1 : i, to = swap ? i : i + 1;
        if (!add_edge(r, x[from], y[from], x[to], y[to]))
            return false;
    }
    return true;
}

// ---- receiving lines ----

static void begin_subpath(struct raster *r, struct point p)
{
    r->open = true;
    r->finite = isfinite(p.x) && isfinite(p.y);
    r->start = r->current = p;
    r->current_near = r->finite && is_near(p);
    if (r->current_near) {
        r->current_x = to_grid(p.x);
        r->current_y = to_grid(p.y);
    }
    r->subpath_edges = r->edge_count;
    r->subpath_extent = r->extent;
}

static bool line_to(struct raster *r, struct point p)
{
    if (!r->finite)
        return true;
    if (!isfinite(p.x) || !isfinite(p.y)) {
        r->finite = false;
        r->edge_count = r->subpath_edges;
        r->extent = r->subpath_extent;
        return true;
    }
    const bool near = is_near(p);
    bool added;
    if (near) {
        const int32_t x = to_grid(p.x), y = to_grid(p.y);
        added = r->current_near ? add_edge(r, r->current_x, r->current_y, x, y)
                                : add_far_line(r, r->current, p);
        r->current_x = x;
        r->current_y = y;
    }
    else {
        added = add_far_line(r, r->current, p);
    }
    r->current = p;
    r->current_near = near;
    return added;
}

static bool end_subpath(struct raster *r)
{
    const bool added = !r->open || line_to(r, r->start);
    r->open = false;
    return added;
}

static bool sink_move(void *context, struct point p)
{
    struct raster *r = context;
    if (!end_subpath(r))
        return false;
    begin_subpath(r, p);
    return true;
}

static bool sink_line(void *context, struct point p)
{
    struct raster *r = context;
    // After a close the next subpath starts where the closed one did.
    if (!r->open)
        begin_subpath(r, r->start);
    return line_to(r, p);
}

static bool sink_close(void *context)
{
    return end_subpath(context);
}

struct path_sink raster_sink(struct raster *raster)
{
    return (struct path_sink){raster, sink_move, sink_line, NULL, sink_close};
}

static bool box_is_allowed(struct pixel_box b)
{
    return b.x0 >= -RASTER_MAX_SIZE && b.y0 >= -RASTER_MAX_SIZE && b.x1 <= RASTER_MAX_SIZE &&
           b.y1 <= RASTER_MAX_SIZE;
}

bool raster_begin(struct raster *raster, struct pixel_box clip, bool antialias)
{
    bool allowed = true;
    if (pixel_box_is_empty(clip)) {
        clip = (struct pixel_box){0, 0, 0, 0};
    }
    else if (!box_is_allowed(clip)) {
        clip = (struct pixel_box){0, 0, 0, 0};
        allowed = false;
    }
    raster->clip = clip;
    raster->antialias = antialias;
    raster->failed = false;
    raster->edge_count = 0;
    raster->extent = (struct extent){INT32_MAX, INT32_MAX, INT32_MIN, INT32_MIN};
    raster->open = false;
    raster->finite = false;
    raster->start = (struct point){NAN, NAN}; // a line before any move draws nothing
    return allowed;
}

// ---- one band of cells ----

struct band {
    uint32_t *cells;   // `stride` a row
    uint64_t *touched; // `words` a row
    size_t stride, words;
    int32_t y0, y1; // rows
    int32_t x0, x1; // columns; cell 0 of a row is x0
};

// Marks cells first .. last of a row.
static inline void touch(uint64_t *touched, uint32_t first, uint32_t last)
{
    const uint32_t g0 = first >> GROUP_BITS, g1 = last >> GROUP_BITS;
    uint32_t w = g0 / 64;
    const uint32_t end = g1 / 64;
    uint64_t bits = ~(uint64_t)0 << (g0 % 64);
    while (w < end) {
        touched[w++] |= bits;
        bits = ~(uint64_t)0;
    }
    touched[w] |= bits & (~(uint64_t)0 >> (63 - g1 % 64));
}

// Adds a piece of signed height `d` in cell c; `s` is the sum of its ends' distances from the
// cell's left side. The sums wrap, which is harmless: see NARROW_EDGES.
static inline void add_piece(uint32_t *cells, uint32_t c, int32_t d, int32_t s)
{
    cells[c] += (uint32_t)(d * (2 * ONE - s));
    cells[c + 1] += (uint32_t)(d * s);
}

static inline int64_t floor_div(int64_t n, int64_t d, int64_t *rest)
{
    int64_t q = n / d, r = n % d;
    if (r < 0) {
        q--;
        r += d;
    }
    *rest = r;
    return q;
}

// Steps along an edge. `value` and `rest` are always the exact quotient and remainder for the
// whole edge, so that it does not matter where the steps began.
struct stepper {
    int64_t value, rest;
    int64_t step, step_rest;
};

static inline void step_on(struct stepper *s, int64_t divisor)
{
    s->value += s->step;
    s->rest += s->step_rest;
    if (s->rest >= divisor) {
        s->rest -= divisor;
        s->value++;
    }
}

// Where an edge crosses the sides of cells: y at each boundary between columns, to the nearest
// grid line.
struct crossings {
    const struct edge *edge;
    int64_t width; // |x1 - x0|
    int32_t at;    // the boundary that `y` belongs to
    bool ready, can_step;
    struct stepper y;
};

// `direction` is the way the edge runs, 1 or -1: the boundaries come in that order.
static inline int32_t y_at_boundary(struct crossings *k, int32_t boundary, int32_t direction)
{
    struct stepper *y = &k->y;
    if (k->ready && boundary == k->at + direction) {
        if (!k->can_step) {
            const int64_t height = (int64_t)k->edge->y1 - k->edge->y0;
            y->step = floor_div(height * ONE, k->width, &y->step_rest);
            k->can_step = true;
        }
        step_on(y, k->width);
    }
    else {
        const struct edge *e = k->edge;
        const int64_t height = (int64_t)e->y1 - e->y0;
        const int64_t away = llabs((int64_t)boundary * ONE - e->x0);
        y->value = e->y0 + floor_div(away * height + k->width / 2, k->width, &y->rest);
        k->ready = true;
    }
    k->at = boundary;
    return (int32_t)y->value;
}

static inline int32_t clamp32(int32_t v, int32_t low, int32_t high)
{
    return v < low ? low : v > high ? high : v;
}

// The part of an edge inside one row, from (xa, ya) down to (xb, yb), when it passes more than
// one cell or may leave the band's columns.
static void add_row(const struct band *b, uint32_t *cells, uint64_t *touched, struct crossings *k,
                    int32_t xa, int32_t ya, int32_t xb, int32_t yb)
{
    const int32_t sign = k->edge->sign;
    const int32_t left = b->x0 * ONE, right = b->x1 * ONE;
    const int32_t low = min32(xa, xb), high = max32(xa, xb);

    if (low >= right)
        return;
    if (high <= left) {
        cells[0] += (uint32_t)((yb - ya) * sign * 2 * ONE);
        touch(touched, 0, 0);
        return;
    }
    // The last cell of a piece that ends on a boundary is the one before it; the cell after
    // the last one gets a share too.
    touch(touched, (uint32_t)((max32(low, left) >> BITS) - b->x0),
          (uint32_t)(((min32(high, right) - 1) >> BITS) - b->x0 + 1));

    int32_t y = ya;
    if (xa <= xb) {
        int32_t column = xa >> BITS, from = xa & (ONE - 1);
        if (xa < left) {
            y = clamp32(y_at_boundary(k, b->x0, 1), ya, yb);
            cells[0] += (uint32_t)((y - ya) * sign * 2 * ONE);
            column = b->x0;
            from = 0;
        }
        while ((column + 1) * ONE < xb) {
            const int32_t next = clamp32(y_at_boundary(k, column + 1, 1), y, yb);
            add_piece(cells, (uint32_t)(column - b->x0), (next - y) * sign, from + ONE);
            y = next;
            from = 0;
            if (++column >= b->x1)
                return;
        }
        add_piece(cells, (uint32_t)(column - b->x0), (yb - y) * sign, from + xb - column * ONE);
    }
    else {
        int32_t column = (xa - 1) >> BITS, from = xa - column * ONE;
        if (xa > right) {
            y = clamp32(y_at_boundary(k, b->x1, -1), ya, yb);
            column = b->x1 - 1;
            from = ONE;
        }
        while (column * ONE > xb) {
            const int32_t next = clamp32(y_at_boundary(k, column, -1), y, yb);
            add_piece(cells, (uint32_t)(column - b->x0), (next - y) * sign, from);
            y = next;
            from = ONE;
            if (--column < b->x0) {
                cells[0] += (uint32_t)((yb - y) * sign * 2 * ONE);
                return;
            }
        }
        add_piece(cells, (uint32_t)(column - b->x0), (yb - y) * sign, from + xb - column * ONE);
    }
}

// Adds the part of an edge that lies in the band.
static void add_to_band(const struct band *b, const struct edge *e)
{
    int32_t row = max32(b->y0, e->y0 >> BITS);
    const int32_t end = min32(b->y1, (e->y1 + ONE - 1) >> BITS);
    uint32_t *cells = b->cells + (size_t)(row - b->y0) * b->stride;
    uint64_t *touched = b->touched + (size_t)(row - b->y0) * b->words;
    int32_t y = max32(e->y0, row * ONE);
    const int64_t width = (int64_t)e->x1 - e->x0, height = (int64_t)e->y1 - e->y0;

    if (width == 0) {
        // add_edge has put it inside the clip's columns; on the right side it is not stored.
        const uint32_t c = (uint32_t)((e->x0 >> BITS) - b->x0);
        const int32_t s = 2 * (e->x0 & (ONE - 1));
        for (; row < end; row++) {
            const int32_t next = min32(e->y1, (row + 1) * ONE);
            add_piece(cells, c, (next - y) * e->sign, s);
            touch(touched, c, c + (s != 0));
            y = next;
            cells += b->stride;
            touched += b->words;
        }
        return;
    }

    // x at each boundary between rows: x0 + round((y - y0) * width / height), from the whole
    // edge every time, so neither the band nor the clip changes it.
    struct stepper x = {e->x0, 0, 0, 0};
    const int32_t boundary = y > e->y0 ? y : (row + 1) * ONE;
    if (boundary < e->y1) {
        x.value =
            e->x0 + floor_div((int64_t)(boundary - e->y0) * width + height / 2, height, &x.rest);
        if (e->y1 - boundary > ONE)
            x.step = floor_div(width * ONE, height, &x.step_rest);
    }
    int32_t xa = e->x0;
    bool have_next = true;
    if (y > e->y0) {
        xa = (int32_t)x.value;
        have_next = false;
    }

    struct crossings k = {.edge = e, .width = width < 0 ? -width : width};
    const bool inside = min32(e->x0, e->x1) >= b->x0 * ONE && max32(e->x0, e->x1) < b->x1 * ONE;
    for (;;) {
        const int32_t next = min32(e->y1, (row + 1) * ONE);
        int32_t xb = e->x1;
        if (next < e->y1) {
            if (!have_next)
                step_on(&x, height);
            have_next = false;
            xb = (int32_t)x.value;
        }
        if (inside && (xa >> BITS) == (xb >> BITS)) {
            const uint32_t c = (uint32_t)((xa >> BITS) - b->x0);
            add_piece(cells, c, (next - y) * e->sign, (xa & (ONE - 1)) + (xb & (ONE - 1)));
            touch(touched, c, c + 1);
        }
        else {
            add_row(b, cells, touched, &k, xa, y, xb, next);
        }
        if (++row >= end)
            break;
        xa = xb;
        y = next;
        cells += b->stride;
        touched += b->words;
    }
}

// The first row or column whose centre is at or after a position on the grid.
static int32_t first_centre(int32_t v)
{
    return (v + ONE - 1 - HALF) >> BITS;
}

// The same for rows, where CENTRE_TIE_TO_LARGER_Y decides about a centre at the position.
static int32_t first_centre_row(int32_t y)
{
    return first_centre(y + (CENTRE_TIE_TO_LARGER_Y ? 0 : 1));
}

// Without anti-aliasing: every centre at or to the right of the edge counts it in full. The
// crossing is rounded up to the grid; centres lie on the grid, so the comparison is exact.
static void add_to_band_aliased(const struct band *b, const struct edge *e)
{
    int32_t row = max32(b->y0, first_centre_row(e->y0));
    const int32_t end = min32(b->y1, first_centre_row(e->y1));
    if (row >= end)
        return;
    const int64_t width = (int64_t)e->x1 - e->x0, height = (int64_t)e->y1 - e->y0;
    // With a tie towards smaller y the row of a centre on the edge's top is not reached, and
    // the one on its bottom is: both lie on the edge, so the formula holds for all of them.
    struct stepper x;
    x.step = floor_div(width * ONE, height, &x.step_rest);
    x.value = e->x0 +
              floor_div((int64_t)(row * ONE + HALF - e->y0) * width + height - 1, height, &x.rest);
    for (; row < end; row++) {
        const int32_t column = max32(b->x0, first_centre((int32_t)x.value));
        if (column < b->x1) {
            const size_t at = (size_t)(row - b->y0);
            const uint32_t c = (uint32_t)(column - b->x0);
            b->cells[at * b->stride + c] += (uint32_t)(e->sign * FULL);
            touch(b->touched + at * b->words, c, c);
        }
        step_on(&x, height);
    }
}

// ---- from areas to bytes ----

// 0 .. FULL to 0 .. 255, to the nearest; the one tie, exactly one half, goes up to 128.
static inline uint8_t to_byte(uint32_t area)
{
    return (uint8_t)((area * 255 + FULL / 2) >> FULL_BITS);
}

static inline uint8_t coverage_of(uint32_t sum, enum fill_rule rule)
{
    if (rule == FILL_EVEN_ODD) {
        // Folded to 0 .. FULL with period 2 * FULL.
        const uint32_t rest = sum & (2 * FULL - 1);
        return to_byte(rest > FULL ? 2 * FULL - rest : rest);
    }
    const uint32_t size = sum >> 31 != 0 ? 0u - sum : sum;
    return to_byte(size > FULL ? FULL : size);
}

// Adds up `groups` groups of cells from `*sum` on, writes the coverage of each and clears them.
// This form is the definition; the others must give the same bytes.
static void accumulate_scalar(uint32_t *cells, size_t groups, uint32_t *sum, uint8_t *out,
                              enum fill_rule rule)
{
    uint32_t running = *sum;
    for (size_t i = 0; i < groups * GROUP; i++) {
        running += cells[i];
        cells[i] = 0;
        out[i] = coverage_of(running, rule);
    }
    *sum = running;
}

#if defined(__SSE2__)

static inline __m128i coverage_4(__m128i sums, __m128i fold)
{
    // Even-odd: the sum's low bits as a signed number have the folded area as their size.
    sums = _mm_sra_epi32(_mm_sll_epi32(sums, fold), fold);
    const __m128i negative = _mm_srai_epi32(sums, 31);
    const __m128i size = _mm_sub_epi32(_mm_xor_si128(sums, negative), negative);
    const __m128i full = _mm_set1_epi32(FULL);
    const __m128i over = _mm_cmpgt_epi32(size, full);
    const __m128i area = _mm_or_si128(_mm_and_si128(over, full), _mm_andnot_si128(over, size));
    const __m128i product = _mm_sub_epi32(_mm_slli_epi32(area, 8), area);
    return _mm_srli_epi32(_mm_add_epi32(product, _mm_set1_epi32(FULL / 2)), FULL_BITS);
}

static inline __m128i sum_4(uint32_t *cells, __m128i running)
{
    __m128i v = _mm_loadu_si128((const __m128i *)(const void *)cells);
    _mm_storeu_si128((__m128i *)(void *)cells, _mm_setzero_si128());
    v = _mm_add_epi32(v, _mm_slli_si128(v, 4));
    v = _mm_add_epi32(v, _mm_slli_si128(v, 8));
    return _mm_add_epi32(v, running);
}

static void accumulate_simd(uint32_t *cells, size_t groups, uint32_t *sum, uint8_t *out,
                            enum fill_rule rule)
{
    const __m128i fold = _mm_cvtsi32_si128(rule == FILL_EVEN_ODD ? 31 - FULL_BITS : 0);
    __m128i running = _mm_set1_epi32((int32_t)*sum);
    for (; groups >= 4; groups -= 4, cells += 16, out += 16) {
        __m128i c[4];
        for (int i = 0; i < 4; i++) {
            running = sum_4(cells + 4 * i, running);
            c[i] = coverage_4(running, fold);
            running = _mm_shuffle_epi32(running, 0xff);
        }
        _mm_storeu_si128((__m128i *)(void *)out, _mm_packus_epi16(_mm_packs_epi32(c[0], c[1]),
                                                                  _mm_packs_epi32(c[2], c[3])));
    }
    for (; groups > 0; groups--, cells += 4, out += 4) {
        running = sum_4(cells, running);
        const __m128i words = _mm_packs_epi32(coverage_4(running, fold), _mm_setzero_si128());
        const int32_t bytes = _mm_cvtsi128_si32(_mm_packus_epi16(words, words));
        memcpy(out, &bytes, 4);
        running = _mm_shuffle_epi32(running, 0xff);
    }
    *sum = (uint32_t)_mm_cvtsi128_si32(running);
}

#elif HAVE_SIMD

static inline uint16x4_t coverage_4(uint32x4_t sums, int32x4_t fold)
{
    // Even-odd: the sum's low bits as a signed number have the folded area as their size.
    const int32x4_t folded =
        vshlq_s32(vshlq_s32(vreinterpretq_s32_u32(sums), fold), vnegq_s32(fold));
    const uint32x4_t size = vreinterpretq_u32_s32(vabsq_s32(folded));
    const uint32x4_t area = vminq_u32(size, vdupq_n_u32(FULL));
    const uint32x4_t product = vsubq_u32(vshlq_n_u32(area, 8), area);
    return vmovn_u32(vrshrq_n_u32(product, FULL_BITS));
}

static inline uint32x4_t sum_4(uint32_t *cells, uint32x4_t running)
{
    const uint32x4_t zero = vdupq_n_u32(0);
    uint32x4_t v = vld1q_u32(cells);
    vst1q_u32(cells, zero);
    v = vaddq_u32(v, vextq_u32(zero, v, 3));
    v = vaddq_u32(v, vextq_u32(zero, v, 2));
    return vaddq_u32(v, running);
}

static void accumulate_simd(uint32_t *cells, size_t groups, uint32_t *sum, uint8_t *out,
                            enum fill_rule rule)
{
    const int32x4_t fold = vdupq_n_s32(rule == FILL_EVEN_ODD ? 31 - FULL_BITS : 0);
    uint32x4_t running = vdupq_n_u32(*sum);
    for (; groups >= 4; groups -= 4, cells += 16, out += 16) {
        uint16x4_t c[4];
        for (int i = 0; i < 4; i++) {
            running = sum_4(cells + 4 * i, running);
            c[i] = coverage_4(running, fold);
            running = vdupq_laneq_u32(running, 3);
        }
        vst1q_u8(out, vcombine_u8(vmovn_u16(vcombine_u16(c[0], c[1])),
                                  vmovn_u16(vcombine_u16(c[2], c[3]))));
    }
    for (; groups > 0; groups--, cells += 4, out += 4) {
        running = sum_4(cells, running);
        const uint16x4_t c = coverage_4(running, fold);
        const uint32_t bytes = vget_lane_u32(vreinterpret_u32_u8(vmovn_u16(vcombine_u16(c, c))), 0);
        memcpy(out, &bytes, 4);
        running = vdupq_laneq_u32(running, 3);
    }
    *sum = vgetq_lane_u32(running, 0);
}

#else

static void accumulate_simd(uint32_t *cells, size_t groups, uint32_t *sum, uint8_t *out,
                            enum fill_rule rule)
{
    accumulate_scalar(cells, groups, sum, out, rule);
}

#endif

static void accumulate(uint32_t *cells, size_t groups, uint32_t *sum, uint8_t *out,
                       enum fill_rule rule)
{
    if (HAVE_SIMD)
        accumulate_simd(cells, groups, sum, out, rule);
    else
        accumulate_scalar(cells, groups, sum, out, rule);
}

// ---- spans ----

// Joins the pieces of one row into spans. At most one span is waiting: a run of one coverage or
// a mask, whose bytes are at their columns in `mask`.
enum waiting { WAIT_NOTHING, WAIT_RUN, WAIT_MASK };

struct joiner {
    span_function function;
    void *context;
    uint8_t *mask;
    int32_t y, x0; // the row, and the column of mask[0]
    int32_t from, to;
    enum waiting kind;
    uint8_t coverage; // of a run
};

static bool all_full(const uint8_t *bytes, int32_t count)
{
    for (int32_t i = 0; i < count; i++)
        if (bytes[i] != 255)
            return false;
    return true;
}

static void flush(struct joiner *j)
{
    struct span span = {j->y, j->x0 + j->from, j->to - j->from, j->coverage, NULL};
    if (j->kind == WAIT_MASK) {
        while (j->to > j->from && j->mask[j->to - 1] == 0)
            j->to--;
        span.length = j->to - j->from;
        span.coverage = 255;
        if (span.length > 0 && !(j->mask[j->from] == 255 && j->mask[j->to - 1] == 255 &&
                                 all_full(j->mask + j->from, span.length)))
            span.mask = j->mask + j->from;
    }
    if (j->kind != WAIT_NOTHING && span.length > 0)
        j->function(j->context, &span);
    j->kind = WAIT_NOTHING;
}

// Columns from .. to - 1 have one coverage.
static void join_run(struct joiner *j, int32_t from, int32_t to, uint8_t coverage)
{
    if (coverage == 0) {
        flush(j);
        return;
    }
    if (j->kind == WAIT_MASK && to - from < SOLID_MIN) {
        memset(j->mask + from, coverage, (size_t)(to - from));
        j->to = to;
        return;
    }
    if (j->kind == WAIT_RUN && j->coverage == coverage) {
        j->to = to;
        return;
    }
    if (j->kind == WAIT_MASK) {
        while (j->to > j->from && j->mask[j->to - 1] == coverage)
            j->to--;
        from = j->to;
    }
    flush(j);
    j->kind = WAIT_RUN;
    j->from = from;
    j->to = to;
    j->coverage = coverage;
}

// Columns from .. to - 1 have the bytes in the mask.
static void join_mask(struct joiner *j, int32_t from, int32_t to)
{
    if (j->kind == WAIT_MASK) {
        j->to = to;
        return;
    }
    if (j->kind == WAIT_RUN) {
        while (from < to && j->mask[from] == j->coverage)
            from++;
        j->to = from;
        if (from == to)
            return;
        // A short run that did not get a span of its own joins the mask after it.
        if (j->to - j->from < SOLID_MIN && j->mask[from] != 0) {
            memset(j->mask + j->from, j->coverage, (size_t)(j->to - j->from));
            j->kind = WAIT_MASK;
            j->to = to;
            return;
        }
        flush(j);
    }
    while (from < to && j->mask[from] == 0)
        from++;
    if (from == to)
        return;
    j->kind = WAIT_MASK;
    j->from = from;
    j->to = to;
}

// The first group at or after `from` whose touched bit is `value`; `end` when there is none.
static size_t find_group(const uint64_t *touched, size_t from, size_t end, bool value)
{
    const uint64_t flip = value ? 0 : ~(uint64_t)0;
    size_t w = from / 64;
    if (from >= end)
        return end;
    uint64_t bits = (touched[w] ^ flip) & (~(uint64_t)0 << (from % 64));
    while (bits == 0) {
        if (++w * 64 >= end)
            return end;
        bits = touched[w] ^ flip;
    }
    const size_t found = w * 64 + (size_t)__builtin_ctzll(bits);
    return found < end ? found : end;
}

static void sweep_row(struct joiner *j, uint32_t *cells, uint64_t *touched, size_t words,
                      int32_t width, enum fill_rule rule)
{
    const size_t end = words * 64;
    uint32_t sum = 0;
    size_t done = 0; // groups
    while ((int64_t)done * GROUP < width) {
        const size_t first = find_group(touched, done, end, true);
        if (first > done) {
            const int32_t to = (int64_t)first * GROUP < width ? (int32_t)first * GROUP : width;
            join_run(j, (int32_t)done * GROUP, to, coverage_of(sum, rule));
        }
        if (first == end)
            break;
        done = find_group(touched, first, end, false);
        accumulate(cells + first * GROUP, done - first, &sum, j->mask + first * GROUP, rule);
        if ((int64_t)first * GROUP < width)
            join_mask(j, (int32_t)first * GROUP,
                      (int64_t)done * GROUP < width ? (int32_t)done * GROUP : width);
    }
    flush(j);
    memset(touched, 0, words * sizeof *touched);
}

// ---- rows with more than NARROW_EDGES edges ----

// Moves the cells of a band to 64-bit sums. The touched bits stay.
static void widen(const struct band *b, int64_t *wide)
{
    for (size_t row = 0; row < (size_t)(b->y1 - b->y0); row++) {
        const uint64_t *touched = b->touched + row * b->words;
        const size_t end = b->words * 64;
        for (size_t g = find_group(touched, 0, end, true); g < end;
             g = find_group(touched, g + 1, end, true))
            for (size_t i = row * b->stride + g * GROUP, n = i + GROUP; i < n; i++) {
                wide[i] += (int32_t)b->cells[i];
                b->cells[i] = 0;
            }
    }
}

// Puts back cells whose running sum is that of the wide ones, limited to one full coverage
// either way. That is all the winding rule asks for.
static void narrow(const struct band *b, int64_t *wide)
{
    for (size_t row = 0; row < (size_t)(b->y1 - b->y0); row++) {
        const uint64_t *touched = b->touched + row * b->words;
        const size_t end = b->words * 64;
        int64_t sum = 0, before = 0;
        for (size_t g = find_group(touched, 0, end, true); g < end;
             g = find_group(touched, g + 1, end, true))
            for (size_t i = row * b->stride + g * GROUP, n = i + GROUP; i < n; i++) {
                sum += wide[i];
                wide[i] = 0;
                const int64_t limited = sum > FULL ? FULL : sum < -FULL ? -FULL : sum;
                b->cells[i] = (uint32_t)(int32_t)(limited - before);
                before = limited;
            }
    }
}

// ---- the sweep ----

// Puts the numbers of the edges into `order`, by the band they start in.
static void sort_edges(struct raster *r, int32_t top, size_t bands)
{
    const int32_t size = RASTER_BAND_ROWS * ONE;
    size_t *first = r->band_first;
    memset(first, 0, (bands + 1) * sizeof *first);
    for (size_t i = 0; i < r->edge_count; i++) {
        const int32_t y = r->edges[i].y0 - top;
        first[(y > 0 ? y / size : 0) + 1]++;
    }
    for (size_t i = 0; i < bands; i++)
        first[i + 1] += first[i];
    for (size_t i = 0; i < r->edge_count; i++) {
        const int32_t y = r->edges[i].y0 - top;
        r->order[first[y > 0 ? y / size : 0]++] = (uint32_t)i;
    }
    // Each entry has moved on to the start of the next band.
    memmove(first + 1, first, bands * sizeof *first);
    first[0] = 0;
}

bool raster_sweep(struct raster *raster, enum fill_rule rule, span_function function, void *context)
{
    struct raster *r = raster;
    if (!end_subpath(r) || r->failed)
        return false;
    if (r->edge_count == 0)
        return true;

    struct pixel_box box = {r->extent.x0 >> BITS, r->extent.y0 >> BITS,
                            (r->extent.x1 + ONE - 1) >> BITS, (r->extent.y1 + ONE - 1) >> BITS};
    box = pixel_box_intersect(box, r->clip);
    if (pixel_box_is_empty(box))
        return true;

    // All memory first, so that a failure reports nothing.
    const size_t width = (size_t)(box.x1 - box.x0), rows = (size_t)(box.y1 - box.y0);
    const size_t bands = (rows + RASTER_BAND_ROWS - 1) / RASTER_BAND_ROWS;
    // An edge on the right side of the last column adds to the next two cells.
    const size_t words = (width + 2 + 64 * GROUP - 1) / (64 * GROUP);
    const size_t stride = (width + 2 + GROUP - 1) / GROUP * GROUP;
    const size_t band_rows = rows < RASTER_BAND_ROWS ? rows : RASTER_BAND_ROWS;
    const bool wide = rule == FILL_WINDING && r->edge_count >= NARROW_EDGES;
    if (!RESERVE(r->order, r->order_capacity, r->edge_count) ||
        !RESERVE(r->active, r->active_capacity, r->edge_count) ||
        !RESERVE(r->band_first, r->band_capacity, bands + 1) ||
        !RESERVE(r->cells, r->cell_capacity, stride * band_rows) ||
        !RESERVE(r->touched, r->touched_capacity, words * band_rows) ||
        !RESERVE(r->mask, r->mask_capacity, stride) ||
        (wide && !RESERVE(r->wide, r->wide_capacity, stride * band_rows)))
        return false;

    sort_edges(r, box.y0 * ONE, bands);
    struct joiner joiner = {
        .function = function, .context = context, .mask = r->mask, .x0 = box.x0};
    struct band band = {r->cells, r->touched, stride, words, 0, 0, box.x0, box.x1};
    size_t active = 0;
    for (size_t i = 0; i < bands; i++) {
        band.y0 = box.y0 + (int32_t)i * RASTER_BAND_ROWS;
        band.y1 = min32(box.y1, band.y0 + RASTER_BAND_ROWS);
        for (size_t n = r->band_first[i]; n < r->band_first[i + 1]; n++)
            r->active[active++] = r->order[n];

        const bool band_is_wide = wide && active >= NARROW_EDGES;
        size_t kept = 0;
        for (size_t n = 0; n < active; n++) {
            const struct edge *e = &r->edges[r->active[n]];
            if (r->antialias)
                add_to_band(&band, e);
            else
                add_to_band_aliased(&band, e);
            if (e->y1 > band.y1 * ONE)
                r->active[kept++] = r->active[n];
            if (band_is_wide && (n + 1) % WIDE_CHUNK == 0)
                widen(&band, r->wide);
        }
        if (band_is_wide) {
            widen(&band, r->wide);
            narrow(&band, r->wide);
        }
        active = kept;

        for (int32_t y = band.y0; y < band.y1; y++) {
            const size_t row = (size_t)(y - band.y0);
            joiner.y = y;
            sweep_row(&joiner, band.cells + row * stride, band.touched + row * words, words,
                      (int32_t)width, rule);
        }
    }
    return true;
}

// ---- rectangles ----

// One row of a rectangle: a partly covered column, a run, a partly covered column. Built once
// and sent for every row that looks the same.
struct rect_row {
    struct span spans[3];
    int count;
    uint8_t mask[SOLID_MIN + 2];
};

static void rect_row_add(struct rect_row *row, int32_t x, int32_t length, uint8_t coverage)
{
    struct span *last = row->count > 0 ? &row->spans[row->count - 1] : NULL;
    if (length <= 0 || coverage == 0)
        return;
    if (last != NULL && last->coverage == coverage)
        last->length += length;
    else
        row->spans[row->count++] = (struct span){0, x, length, coverage, NULL};
}

// A narrow row of several coverages is one mask, as raster_sweep would send it.
static void rect_row_finish(struct rect_row *row)
{
    int32_t length = 0;
    for (int i = 0; i < row->count; i++) {
        if (row->spans[i].length >= SOLID_MIN)
            return;
        length += row->spans[i].length;
    }
    if (row->count < 2)
        return;
    int32_t at = 0;
    for (int i = 0; i < row->count; i++) {
        memset(row->mask + at, row->spans[i].coverage, (size_t)row->spans[i].length);
        at += row->spans[i].length;
    }
    row->spans[0].length = length;
    row->spans[0].coverage = 255;
    row->spans[0].mask = row->mask;
    row->count = 1;
}

static void rect_row_send(struct rect_row *row, int32_t from, int32_t to, span_function function,
                          void *context)
{
    for (int32_t y = from; y < to; y++)
        for (int i = 0; i < row->count; i++) {
            row->spans[i].y = y;
            const struct span span = row->spans[i];
            function(context, &span);
        }
}

static int32_t side_to_grid(double v)
{
    return to_grid(fmin(fmax(v, -LIMIT), LIMIT));
}

void raster_rect(struct box box, struct pixel_box clip, bool antialias, span_function function,
                 void *context)
{
    if (isnan(box.x0) || isnan(box.y0) || isnan(box.x1) || isnan(box.y1))
        return;
    const int32_t left = side_to_grid(fmin(box.x0, box.x1));
    const int32_t right = side_to_grid(fmax(box.x0, box.x1));
    const int32_t top = side_to_grid(fmin(box.y0, box.y1));
    const int32_t bottom = side_to_grid(fmax(box.y0, box.y1));
    const struct pixel_box allowed = {-RASTER_MAX_SIZE, -RASTER_MAX_SIZE, RASTER_MAX_SIZE,
                                      RASTER_MAX_SIZE};
    clip = pixel_box_intersect(clip, allowed);

    struct pixel_box b;
    if (antialias)
        b = (struct pixel_box){left >> BITS, top >> BITS, (right + ONE - 1) >> BITS,
                               (bottom + ONE - 1) >> BITS};
    else
        b = (struct pixel_box){first_centre(left), first_centre_row(top), first_centre(right),
                               first_centre_row(bottom)};
    const struct pixel_box seen = pixel_box_intersect(b, clip);
    if (left == right || top == bottom || pixel_box_is_empty(seen))
        return;

    int32_t y = seen.y0;
    while (y < seen.y1) {
        // The rows from y to `next` have the same height inside the rectangle.
        int32_t next = seen.y1, height = ONE;
        if (antialias) {
            height = min32(bottom, (y + 1) * ONE) - max32(top, y * ONE);
            if (height < ONE)
                next = y + 1;
            else
                next = min32(seen.y1, bottom >> BITS);
        }
        struct rect_row row = {.count = 0};
        int32_t x = seen.x0;
        while (x < seen.x1) {
            int32_t end = seen.x1, width = ONE;
            if (antialias) {
                width = min32(right, (x + 1) * ONE) - max32(left, x * ONE);
                end = width < ONE ? x + 1 : min32(seen.x1, right >> BITS);
            }
            rect_row_add(&row, x, end - x, to_byte((uint32_t)(2 * width * height)));
            x = end;
        }
        rect_row_finish(&row);
        rect_row_send(&row, y, next, function, context);
        y = next;
    }
}
