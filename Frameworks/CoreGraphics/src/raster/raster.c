// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// The rasteriser (ADR-894). Lines become edges on a grid of 1/16384 pixel. Each edge adds the
// signed area it leaves to its right to the cells it passes, in integers, and a running sum
// along the row turns that into the coverage of every pixel.
//
// The two numbers of a cell in the design, cover and area, are kept as one: an edge piece of
// height `d` in cell c whose two ends lie `s` (summed) from the cell's left side covers
// d * (2 * ONE - s) of that cell and d * 2 * ONE of every cell after it. So it adds
// d * (2 * ONE - s) to cell c and d * s to cell c + 1, and the plain running sum of the cells
// is the covered area in units of 1 / FULL pixel.
//
// That sum is enough wherever only two neighbouring winding numbers, k and k + 1, occur inside a
// pixel: it is then k plus the area that has k + 1, and the rule gives the covered area from it.
// That is so when all edges in the pixel belong to one chain, a part of the path that runs one way
// in x or one way in y, or to one convex loop: neither crosses itself, so it parts the pixel in
// two. Each cell notes whose edges pass it. The other cells are conflicts, and what is inside them
// is found from the edges in that cell alone, whatever else is in the row or outside the clip.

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
    FULL_BITS = 2 * BITS + 1,
    FULL = 1 << FULL_BITS, // the running sum of a pixel that is covered once
    BYTE_SHIFT = FULL_BITS - 8,

    RECT_BITS = 8, // the grid of a rectangle's sides
    RECT_ONE = 1 << RECT_BITS,

    // Lines are cut to +-LIMIT pixels before they become integers: below 2^(22 + BITS). A
    // difference of two such numbers times ONE fits in 64 bits with room to spare.
    LIMIT = 1 << 22,

    TURNS_MAX = 1 << 15, // the largest |coordinate| of a loop that is looked at: see turns_add

    GROUP_BITS = 2, // one touched bit for each group of 4 cells
    GROUP = 1 << GROUP_BITS,

    // A run of one coverage gets a span of its own from this length on. A shorter one that
    // touches a mask becomes part of the mask, which costs less than one more call.
    SOLID_MIN = 16,

    // What may be spent on a cell to find the area inside. A cell that more edges pass, and every
    // cell of a row that more edges of the shape pass, is sampled at STRIPS heights and SAMPLES
    // places at each. The edges right of the clip count too: what is done must not depend on it.
    CELL_EDGES = 32,
    ROW_EDGES = 2048,
    CELL_HEIGHTS = 3 * CELL_EDGES + 2 + CELL_EDGES * (CELL_EDGES - 1) / 2,
    FEW_EDGES = 8, // that are looked at without going down the heights
    STRIPS = 16,
    SAMPLE_BITS = 5,
    SAMPLES = 1 << SAMPLE_BITS,
};

_Static_assert((double)RASTER_MAX_SIZE <= PATH_REACH, "curves are cut wherever a clip box may be");
_Static_assert(BITS >= 6 && BITS <= 14, "the running sum of a pixel must fit in 31 bits");

// From (x0, y0) down to (x1, y0 + |height|), on the subpixel grid. The height is negative when
// the path ran the other way. An edge is the same whichever way it was drawn, so two shapes that
// share one get exact complements. A level one inside a row adds nothing and is kept because the
// winding number changes across it; it goes from x0 to x1 as the path does. The chains that an
// edge belongs to have numbers from 1 on. |x| is at most 2^36.
struct edge {
    int64_t x0, x1, y0, height;
    uint32_t x_chain, y_chain;
};

// The rows that an edge right of the clip passes. Only their number in each row counts.
struct beside {
    int32_t first, last;
};

// Gives the edges of a subpath the numbers of their chains, as the path runs, also past edges that
// are not kept: which edges share a chain does not depend on the clip.
struct chainer {
    size_t numbered; // edges before this one have their numbers
    uint32_t x_chain, y_chain;
    int32_t way_x, way_y;     // in which they run: 1, -1, or 0 for either
    int32_t last_dx, last_dy; // of the line before
    bool new_x, new_y;        // the next edge begins one
};

// What the edges kept so far span, on the subpixel grid, x inside the clip.
struct extent {
    int64_t x0, y0, x1, y1;
};

// The turns of a subpath, from its points as they came. It is convex when it turns one way only
// and goes down once and up once.
struct turns {
    double first_dx, first_dy, dx, dy; // the first and the last line that has a length
    int32_t sense;                     // of the turns so far: 1, -1, or 0 for none
    int32_t way, changes;              // down 1 or up -1, and how often that changed
    int32_t doubtful;                  // turns too small to have a sense
    bool failed;
};

// An edge on its way down the rows.
struct walk {
    const struct edge *edge;
    int64_t x; // where the next row begins
    // At the boundary above the next row, once it was reached: x is the exact quotient for the
    // whole edge and `rest` its remainder, so it does not matter in which row the walk began.
    int64_t rest, step, step_rest;
    bool started, can_step;
};

// The part of an edge inside one row, y from the row's top.
struct chord {
    int64_t xa, xb;
    int32_t ya, yb;
};

// The cells that a shape of several chains is added up in. The chains are those of the edges that
// pass the cell: 0 for none yet, and MIXED for several.
#define MIXED UINT32_MAX

struct cell {
    int64_t sum;
    uint32_t x_chain, y_chain;
};

// A chord with what else has to be known of it.
struct piece {
    struct chord chord;
    int32_t sign;
    uint32_t edge; // its number
};

// A cell whose edges are of several chains.
struct conflict {
    int32_t column; // from the left side of the row
    uint32_t edges;
    int64_t sum;
};

struct raster {
    struct pixel_box clip;
    bool antialias;
    bool failed; // an edge was lost: no memory, or too many

    struct edge *edges;
    size_t edge_count, edge_capacity;
    struct beside *beside;
    size_t beside_count, beside_capacity;
    struct extent extent;

    // The subpath being received and what to go back to when it turns out not to be finite.
    bool open, finite;
    struct point start, current;
    int64_t current_x, current_y; // on the grid, when current_near
    bool current_near;
    size_t subpath_edges, subpath_beside;
    struct extent subpath_extent;
    struct turns turns;
    struct chainer chainer;
    uint32_t chains;         // how many have a number
    struct point corners[5]; // the first ends of its lines that have a length
    size_t corner_count;     // of all of them

    // The whole shape: how many subpaths have lines, and what the first one is.
    size_t subpaths;
    bool convex, is_rect;
    struct box rect;

    // Working memory of raster_sweep. `sums`, `cells` and `touched` are all zero between calls.
    uint32_t *order, *active;
    size_t order_capacity, active_capacity;
    size_t *row_first;
    size_t row_capacity;
    uint32_t *crowds; // the number of edges of the whole shape in each row
    size_t crowd_capacity;
    int32_t *changes; // of that number, row by row
    size_t change_capacity;
    uint32_t *sums; // the cells of a shape that is one convex loop
    size_t sum_capacity;
    struct cell *cells;
    size_t cell_capacity;
    uint64_t *touched;
    size_t touched_capacity;
    uint8_t *mask;
    size_t mask_capacity;
    struct walk *walks;
    size_t walk_capacity;
    struct piece *pieces;
    size_t piece_capacity;
    struct conflict *conflicts;
    size_t conflict_capacity;
    uint32_t *lists; // CELL_EDGES pieces for each conflict that is looked at
    size_t list_capacity;
    int32_t *sampled; // the columns of cells that are sampled
    size_t sampled_capacity;
    int32_t *samples;
    size_t sample_capacity;
    uint32_t *next; // of those, for each column
    size_t next_capacity;
};

static int32_t min32(int32_t a, int32_t b)
{
    return a < b ? a : b;
}

static int32_t max32(int32_t a, int32_t b)
{
    return a > b ? a : b;
}

static int64_t min64(int64_t a, int64_t b)
{
    return a < b ? a : b;
}

static int64_t max64(int64_t a, int64_t b)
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
    free(raster->row_first);
    free(raster->beside);
    free(raster->crowds);
    free(raster->changes);
    free(raster->sums);
    free(raster->cells);
    free(raster->touched);
    free(raster->mask);
    free(raster->walks);
    free(raster->pieces);
    free(raster->conflicts);
    free(raster->lists);
    free(raster->samples);
    free(raster->sampled);
    free(raster->next);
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

static bool grow_beside(struct raster *r)
{
    const size_t grown = r->beside_capacity == 0 ? 64 : r->beside_capacity * 2;
    if (grown > RASTER_MAX_EDGES)
        return false;
    struct beside *beside = realloc(r->beside, grown * sizeof(struct beside));
    if (beside == NULL)
        return false;
    r->beside = beside;
    r->beside_capacity = grown;
    return true;
}

// ---- from doubles to the grid ----

// The nearest grid line, the larger one in a tie. |v| <= LIMIT.
static int64_t to_grid(double v)
{
    const double scaled = v * (double)ONE;
    int64_t whole = (int64_t)scaled;
    whole -= (double)whole > scaled; // floor
    return whole + (scaled - (double)whole >= 0.5);
}

// Whether turns_add may look at it. What is not a number may not be.
static bool in_turns(struct point p)
{
    return fabs(p.x) <= (double)TURNS_MAX && fabs(p.y) <= (double)TURNS_MAX;
}

static bool is_near(struct point p)
{
    return fabs(p.x) <= (double)LIMIT && fabs(p.y) <= (double)LIMIT;
}

static int32_t sign_of(int64_t v)
{
    return (v > 0) - (v < 0);
}

// Takes note of the next line. A chain ends where the path turns to the other way, and where a line
// turns straight back, also one that is level (or upright), so that no chain lies over itself.
static inline void chain_line(struct chainer *c, int32_t dx, int32_t dy)
{
    if (dx * c->way_x < 0 || (dx == 0 && c->last_dx == 0 && dy * c->last_dy < 0)) {
        c->new_x = true;
        c->way_x = 0;
    }
    if (dy * c->way_y < 0 || (dy == 0 && c->last_dy == 0 && dx * c->last_dx < 0)) {
        c->new_y = true;
        c->way_y = 0;
    }
    c->way_x = dx != 0 ? dx : c->way_x;
    c->way_y = dy != 0 ? dy : c->way_y;
    c->last_dx = dx;
    c->last_dy = dy;
}

// Numbers the edges that have none yet.
static void chain_edges(struct raster *r)
{
    struct chainer c = r->chainer;
    for (; c.numbered < r->edge_count; c.numbered++) {
        struct edge *e = &r->edges[c.numbered];
        const int32_t right = (e->x1 > e->x0) - (e->x1 < e->x0), dy = sign_of(e->height);
        chain_line(&c, dy < 0 ? -right : right, dy);
        if (c.new_x)
            c.x_chain = ++r->chains;
        if (c.new_y)
            c.y_chain = ++r->chains;
        c.new_x = c.new_y = false;
        e->x_chain = c.x_chain;
        e->y_chain = c.y_chain;
    }
    r->chainer = c;
}

// Begins new chains, where the path begins or what it does is not followed.
static void chain_break(struct raster *r)
{
    chain_edges(r);
    r->chainer = (struct chainer){.numbered = r->edge_count, .new_x = true, .new_y = true};
}

// An edge that is not kept.
static bool pass_edge(struct raster *r, int32_t dx, int32_t dy)
{
    if (dx != 0 || dy != 0) {
        chain_edges(r);
        chain_line(&r->chainer, dx, dy);
    }
    return true;
}

// Keeps a line on the grid when it can change a pixel of the clip. One that is left of the clip
// stays where it is: what is done about edges that cross must not depend on the clip.
static bool add_edge(struct raster *r, int64_t x0, int64_t y0, int64_t x1, int64_t y1)
{
    const int32_t dx = sign_of(x1 - x0), dy = sign_of(y1 - y0);
    if (y0 == y1 && ((y0 & (ONE - 1)) == 0 || x0 == x1))
        return pass_edge(r, dx, dy);
    const int64_t top = min64(y0, y1), bottom = max64(y0, y1);
    if (bottom <= (int64_t)r->clip.y0 * ONE || top >= (int64_t)r->clip.y1 * ONE)
        return pass_edge(r, dx, dy);

    const int64_t left = (int64_t)r->clip.x0 * ONE, right = (int64_t)r->clip.x1 * ONE;
    const int64_t low = min64(x0, x1), high = max64(x0, x1);
    if (low >= right) {
        // Nothing to its right is visible, but what lies to its left may be inside the shape.
        r->extent.x1 = right;
        if (r->beside_count == r->beside_capacity && !grow_beside(r)) {
            r->failed = true;
            return false;
        }
        r->beside[r->beside_count++] =
            (struct beside){(int32_t)(top >> BITS), (int32_t)(max64(bottom - 1, top) >> BITS)};
        return pass_edge(r, dx, dy);
    }
    if (r->edge_count == r->edge_capacity && !grow_edges(r)) {
        r->failed = true;
        return false;
    }
    const bool up = y0 > y1;
    r->edges[r->edge_count++] = (struct edge){
        .x0 = up ? x1 : x0,
        .x1 = up ? x0 : x1,
        .y0 = top,
        .height = y1 - y0,
    };
    r->extent.x0 = min64(r->extent.x0, max64(low, left));
    r->extent.x1 = max64(r->extent.x1, max64(left, min64(high, right)));
    r->extent.y0 = min64(r->extent.y0, top);
    r->extent.y1 = max64(r->extent.y1, bottom);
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
    if (a.y == b.y) {
        if (fabs(a.y) > (double)LIMIT)
            return true;
        const int64_t y = to_grid(a.y);
        return add_edge(r, to_grid(fmin(fmax(a.x, -LIMIT), LIMIT)), y,
                        to_grid(fmin(fmax(b.x, -LIMIT), LIMIT)), y);
    }
    if (swap) {
        const struct point t = a;
        a = b;
        b = t;
    }
    // A quarter of each coordinate, so that no difference overflows.
    const double limit = (double)LIMIT / 4;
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

    int64_t x[4], y[4];
    for (int i = 0; i < count; i++) {
        x[i] = to_grid(fmin(fmax(points[i].x, -limit), limit) * 4);
        y[i] = to_grid(points[i].y * 4);
    }
    for (int i = 0; i + 1 < count; i++) { // as the path runs
        const int from = swap ? count - 1 - i : i, to = swap ? from - 1 : i + 1;
        if (!add_edge(r, x[from], y[from], x[to], y[to]))
            return false;
    }
    return true;
}

// The line to or from a far point has parts that are seen nowhere.
static bool add_whole_line(struct raster *r, struct point a, struct point b)
{
    chain_break(r);
    const bool added = add_far_line(r, a, b);
    chain_break(r);
    return added;
}

// ---- what a subpath looks like ----

// Curves that were transformed turn back by a few last digits where they are nearly straight.
// 64 turns of 2^-36 over 2^16 pixels move a line by less than a grid step, so what such a loop
// has of other winding numbers is thinner than the grid and changes no area by more than the
// rounding of the ends does.
static void turns_add(struct turns *t, double dx, double dy)
{
    if (dx == 0 && dy == 0)
        return;
    if (t->dx != 0 || t->dy != 0) {
        const double cross = t->dx * dy - t->dy * dx;
        const double size = (fabs(t->dx) + fabs(t->dy)) * (fabs(dx) + fabs(dy));
        const int32_t sense = (cross > 0) - (cross < 0);
        if (fabs(cross) <= size / 68719476736.0) {
            t->doubtful += sense != 0;
            t->failed = t->failed || t->doubtful > 64 || t->dx * dx + t->dy * dy < 0;
        }
        else if (t->sense == 0) {
            t->sense = sense;
        }
        else {
            t->failed = t->failed || t->sense != sense;
        }
    }
    else {
        t->first_dx = dx;
        t->first_dy = dy;
    }
    t->dx = dx;
    t->dy = dy;
    if (dy != 0) {
        const int32_t way = dy > 0 ? 1 : -1;
        t->changes += t->way != 0 && way != t->way;
        t->way = way;
    }
}

// The subpath has come back to its start.
static bool turns_are_convex(struct turns *t)
{
    turns_add(t, t->first_dx, t->first_dy);
    return !t->failed && t->changes <= 2;
}

// True for a rectangle with sides along the axes, which has its four corners and ends where it
// began.
static bool corners_are_rect(const struct raster *r)
{
    const struct point *p = r->corners;
    if (r->corner_count != 5 || p[4].x != p[0].x || p[4].y != p[0].y)
        return false;
    return (p[0].y == p[1].y && p[1].x == p[2].x && p[2].y == p[3].y && p[3].x == p[0].x) ||
           (p[0].x == p[1].x && p[1].y == p[2].y && p[2].x == p[3].x && p[3].y == p[0].y);
}

static void add_corner(struct raster *r, struct point p)
{
    if (r->corner_count < 5)
        r->corners[r->corner_count] = p;
    r->corner_count++;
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
    r->subpath_beside = r->beside_count;
    chain_break(r);
    r->subpath_extent = r->extent;
    r->turns = (struct turns){.failed = !in_turns(p)};
    r->corner_count = 0;
    add_corner(r, p);
}

static bool line_to(struct raster *r, struct point p)
{
    if (!r->finite)
        return true;
    if (!isfinite(p.x) || !isfinite(p.y)) {
        r->finite = false;
        r->edge_count = r->subpath_edges;
        r->beside_count = r->subpath_beside;
        r->chainer.numbered = r->edge_count;
        r->extent = r->subpath_extent;
        return true;
    }
    if (p.x != r->current.x || p.y != r->current.y)
        add_corner(r, p);
    const bool near = is_near(p);
    bool added;
    if (near) {
        const int64_t x = to_grid(p.x), y = to_grid(p.y);
        if (r->current_near) {
            r->turns.failed = r->turns.failed || !in_turns(p);
            turns_add(&r->turns, p.x - r->current.x, p.y - r->current.y);
            added = add_edge(r, r->current_x, r->current_y, x, y);
        }
        else {
            added = add_whole_line(r, r->current, p);
        }
        r->current_x = x;
        r->current_y = y;
    }
    else {
        r->turns.failed = true;
        added = add_whole_line(r, r->current, p);
    }
    r->current = p;
    r->current_near = near;
    return added;
}

static bool end_subpath(struct raster *r)
{
    if (!r->open)
        return true;
    const bool added = line_to(r, r->start);
    r->open = false;
    if (r->finite && r->corner_count > 1) {
        const bool convex = turns_are_convex(&r->turns);
        // Rounded to the grid a convex loop may bend in by a step, which changes no byte by more
        // than the rounding does, but may paint one more pixel without anti-aliasing.
        if (convex && r->antialias && r->edge_count > r->subpath_edges) {
            r->chains++;
            for (size_t i = r->subpath_edges; i < r->edge_count; i++)
                r->edges[i].x_chain = r->edges[i].y_chain = r->chains;
            r->chainer.numbered = r->edge_count;
        }
        else {
            chain_edges(r);
        }
        r->subpaths++;
        r->convex = r->subpaths == 1 && convex;
        r->is_rect = r->subpaths == 1 && corners_are_rect(r);
        if (r->is_rect)
            r->rect =
                (struct box){r->corners[0].x, r->corners[0].y, r->corners[2].x, r->corners[2].y};
    }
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
    raster->edge_count = raster->beside_count = 0;
    raster->chainer.numbered = 0;
    raster->extent = (struct extent){INT64_MAX, INT64_MAX, INT64_MIN, INT64_MIN};
    raster->open = false;
    raster->finite = false;
    raster->chains = 0;
    raster->subpaths = 0;
    raster->convex = false;
    raster->is_rect = false;
    raster->start = (struct point){NAN, NAN}; // a line before any move draws nothing
    return allowed;
}

// ---- an edge in one row ----

struct band {
    uint32_t *sums;    // `stride` a row
    uint64_t *touched; // `words` a row
    size_t stride, words;
    int32_t y0, y1; // rows
    int32_t x0, x1; // columns; cell 0 of a row is x0
};

// The cells of one row, `sums` for a shape that is one convex loop, else `cells`.
struct row {
    uint32_t *sums;
    struct cell *cells;
    uint64_t *touched;
    int32_t x0, x1;
};

static struct row band_row(const struct band *b, int32_t y)
{
    const size_t at = (size_t)(y - b->y0);
    return (struct row){b->sums + at * b->stride, NULL, b->touched + at * b->words, b->x0, b->x1};
}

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

// What is added to the cells of a row: parts of an edge that has this sign and these chains.
struct pen {
    const struct row *row;
    int32_t sign;
    uint32_t x_chain, y_chain; // both 0 when the row has no cells but sums
};

// Adds a piece of height `d` in column c of the row; `s` is the sum of its ends' distances from
// the column's left side. The edge passes the inside of the cell.
static inline void add_piece(const struct pen *pen, uint32_t c, int32_t d, int32_t s)
{
    d *= pen->sign;
    if (pen->x_chain == 0) {
        pen->row->sums[c] += (uint32_t)(d * (2 * ONE - s));
        pen->row->sums[c + 1] += (uint32_t)(d * s);
        return;
    }
    struct cell *cell = &pen->row->cells[c];
    cell[0].sum += d * (2 * ONE - s);
    cell[1].sum += d * s;
    cell->x_chain = cell->x_chain == 0 || cell->x_chain == pen->x_chain ? pen->x_chain : MIXED;
    cell->y_chain = cell->y_chain == 0 || cell->y_chain == pen->y_chain ? pen->y_chain : MIXED;
}

// Adds a height to the left side of column c and so to all that follow.
static inline void add_side(const struct pen *pen, uint32_t c, int32_t d)
{
    d *= pen->sign * 2 * ONE;
    if (pen->x_chain == 0)
        pen->row->sums[c] += (uint32_t)d;
    else
        pen->row->cells[c].sum += d;
}

// Rounded down, d > 0. Division of doubles is faster than that of 64-bit integers, and its whole
// part is exact when |n| < 2^53.
static inline int64_t floor_div(int64_t n, int64_t d, int64_t *rest)
{
    int64_t q;
    if (llabs(n) < (int64_t)1 << 53)
        q = (int64_t)((double)n / (double)d);
    else
        q = n / d;
    int64_t r = n - q * d;
    if (r < 0) {
        q--;
        r += d;
    }
    *rest = r;
    return q;
}

// Where a chord crosses the sides of cells: y at each boundary between columns, to the nearest
// grid line.
struct crossings {
    const struct chord *chord;
    int64_t width; // |xb - xa|
    int64_t at;    // the boundary that `y` belongs to
    bool ready, can_step;
    // Always the exact quotient and remainder for the whole chord, so that it does not matter
    // where the steps began.
    int64_t y, rest, step, step_rest;
};

// `direction` is the way the chord runs, 1 or -1: the boundaries come in that order.
static inline int32_t y_at_boundary(struct crossings *k, int64_t boundary, int32_t direction)
{
    const struct chord *c = k->chord;
    const int64_t height = c->yb - c->ya;
    if (k->ready && boundary == k->at + direction) {
        if (!k->can_step) {
            k->step = floor_div(height * ONE, k->width, &k->step_rest);
            k->can_step = true;
        }
        k->y += k->step;
        k->rest += k->step_rest;
        if (k->rest >= k->width) {
            k->rest -= k->width;
            k->y++;
        }
    }
    else {
        const int64_t away = llabs(boundary * ONE - c->xa) * height + k->width / 2;
        k->y = c->ya + floor_div(away, k->width, &k->rest);
        k->ready = true;
    }
    k->at = boundary;
    return (int32_t)k->y;
}

static inline int32_t clamp32(int32_t v, int32_t low, int32_t high)
{
    return v < low ? low : v > high ? high : v;
}

// Adds a chord that passes more than one cell or may leave the columns.
static void add_long_chord(const struct pen *pen, const struct chord *chord)
{
    const struct row *b = pen->row;
    const int64_t left = (int64_t)b->x0 * ONE, right = (int64_t)b->x1 * ONE;
    const int64_t xa = chord->xa, xb = chord->xb;
    const int32_t ya = chord->ya, yb = chord->yb;
    const int64_t low = min64(xa, xb), high = max64(xa, xb);
    struct crossings k = {.chord = chord, .width = llabs(xb - xa)};

    if (low >= right)
        return;
    if (high <= left) {
        add_side(pen, 0, yb - ya);
        touch(b->touched, 0, 0);
        return;
    }
    // The last cell of a chord that ends on a boundary is the one before it; the cell after
    // the last one gets a share too.
    touch(b->touched, (uint32_t)((max64(low, left) >> BITS) - b->x0),
          (uint32_t)(((min64(high, right) - 1) >> BITS) - b->x0 + 1));

    int32_t y = ya;
    if (xa <= xb) {
        int64_t column = xa >> BITS;
        int32_t from = (int32_t)(xa - column * ONE);
        if (xa < left) {
            y = clamp32(y_at_boundary(&k, b->x0, 1), ya, yb);
            add_side(pen, 0, y - ya);
            column = b->x0;
            from = 0;
        }
        while ((column + 1) * ONE < xb) {
            const int32_t next = clamp32(y_at_boundary(&k, column + 1, 1), y, yb);
            add_piece(pen, (uint32_t)(column - b->x0), next - y, from + ONE);
            y = next;
            from = 0;
            if (++column >= b->x1)
                return;
        }
        add_piece(pen, (uint32_t)(column - b->x0), yb - y, from + (int32_t)(xb - column * ONE));
    }
    else {
        int64_t column = (xa - 1) >> BITS;
        int32_t from = (int32_t)(xa - column * ONE);
        if (xa > right) {
            y = clamp32(y_at_boundary(&k, b->x1, -1), ya, yb);
            column = b->x1 - 1;
            from = ONE;
        }
        while (column * ONE > xb) {
            const int32_t next = clamp32(y_at_boundary(&k, column, -1), y, yb);
            add_piece(pen, (uint32_t)(column - b->x0), next - y, from);
            y = next;
            from = ONE;
            if (--column < b->x0) {
                add_side(pen, 0, yb - y);
                return;
            }
        }
        add_piece(pen, (uint32_t)(column - b->x0), yb - y, from + (int32_t)(xb - column * ONE));
    }
}

static inline void add_chord(const struct pen *pen, const struct chord *chord)
{
    const struct row *b = pen->row;
    const int64_t xa = chord->xa, xb = chord->xb, column = xa >> BITS;
    if (column == xb >> BITS && column >= b->x0 && column < b->x1) {
        const uint32_t c = (uint32_t)(column - b->x0);
        const int32_t s = (int32_t)(xa & (ONE - 1)) + (int32_t)(xb & (ONE - 1));
        if (s != 0)
            add_piece(pen, c, chord->yb - chord->ya, s);
        else
            add_side(pen, c, chord->yb - chord->ya);
        touch(b->touched, c, c + (s != 0));
    }
    else {
        add_long_chord(pen, chord);
    }
}

// ---- down the rows ----

static int64_t edge_bottom(const struct edge *e)
{
    return e->y0 + llabs(e->height);
}

// x1 - x0. Some compilers compute with a bit-field in its own width, so the two are widened first.
static inline int64_t edge_width(const struct edge *e)
{
    const int64_t x0 = e->x0, x1 = e->x1;
    return x1 - x0;
}

// Goes to the height y inside the edge: x0 + round((y - y0) * width / height), from the whole
// edge, so neither the band nor the clip changes it.
static void walk_to(struct walk *w, int64_t y)
{
    const struct edge *e = w->edge;
    const int64_t width = edge_width(e), height = llabs(e->height), down = y - e->y0;
    w->started = true;
    if (width == 0) {
        w->can_step = true;
        w->rest = w->step = w->step_rest = 0;
        return;
    }
    int64_t whole = 0, rest = 0;
    if (llabs(width) < (int64_t)1 << 25) {
        whole = floor_div(down * width, height, &rest);
    }
    else {
        // The product does not fit: a long division, 13 bits at a time. down < 2^37.
        for (int shift = 26; shift >= 0; shift -= 13) {
            const int64_t digit = (down >> shift) & 0x1fff;
            whole = whole * 0x2000 + floor_div(rest * 0x2000 + digit * width, height, &rest);
        }
    }
    rest += height / 2;
    if (rest >= height) {
        rest -= height;
        whole++;
    }
    const int64_t from = e->x0;
    w->x = from + whole;
    w->rest = rest;
}

// `top` is the top of the first row that is looked at.
static void walk_begin(struct walk *w, const struct edge *e, int64_t top)
{
    w->edge = e;
    w->x = e->x0;
    w->started = w->can_step = false;
    if (top > e->y0)
        walk_to(w, top);
}

// The edge inside the row that begins at `top`, and on to the next row.
static inline struct chord walk_row(struct walk *w, int64_t top)
{
    const struct edge *e = w->edge;
    const int64_t height = llabs(e->height), bottom = e->y0 + height - top;
    struct chord c = {w->x, e->x1, (int32_t)max64(e->y0 - top, 0), (int32_t)min64(bottom, ONE)};
    if (bottom <= ONE)
        return c;
    if (!w->started) {
        walk_to(w, top + ONE);
    }
    else {
        if (!w->can_step) {
            w->step = floor_div(edge_width(e) * ONE, height, &w->step_rest);
            w->can_step = true;
        }
        w->x += w->step;
        w->rest += w->step_rest;
        if (w->rest >= height) {
            w->rest -= height;
            w->x++;
        }
    }
    c.xb = w->x;
    return c;
}

// Adds the part of an edge that lies in the band.
static void add_to_band(const struct band *b, const struct edge *e)
{
    const int32_t first = (int32_t)max64(b->y0, e->y0 >> BITS);
    const int32_t end = (int32_t)min64(b->y1, (edge_bottom(e) + ONE - 1) >> BITS);
    struct walk w;
    walk_begin(&w, e, (int64_t)first * ONE);
    for (int32_t y = first; y < end; y++) {
        const struct row row = band_row(b, y);
        const struct chord c = walk_row(&w, (int64_t)y * ONE);
        add_chord(&(struct pen){&row, e->height < 0 ? -1 : 1, 0, 0}, &c);
    }
}

// ---- cells with edges of several chains ----

static inline int32_t height_of(const struct chord *c)
{
    return c->yb - c->ya;
}

// A chord inside the cell that is looked at.
struct local {
    const struct chord *chord;
    int32_t sign;
    uint32_t edge;
    int32_t top, bottom;     // its heights in the cell
    int32_t x_top, x_bottom; // from the cell's left side
    double slope;
    int32_t looked_at; // twice a height, and about where the chord is there, from the left side
    double x;
    int64_t area;                  // that it adds to the cell
    bool through;                  // from one side of the cell to another
    int32_t side_top, side_bottom; // what it adds to the left side when it meets it at that end
    int32_t flip, next_flip;       // 1 where the inside begins at it, -1 where it ends, else 0
    int32_t from;                  // since which y
};

// Where the path comes in or leaves through the cell's left side, or ends there, the winding
// number of that side changes.
struct side_change {
    int32_t y, by;
};

struct local_cell {
    struct local locals[CELL_EDGES];
    struct side_change changes[CELL_EDGES];
    bool all_through;
    int32_t heights[CELL_HEIGHTS];
    size_t count, change_count, height_count;
    int64_t left; // of the cell, on the grid
    int64_t area; // signed, as the cells count it
};

// Looks at a chord at the height y / 2 of the row, which lies inside the chord.
static inline void look_at(const struct local_cell *k, struct local *p, int32_t y)
{
    p->looked_at = y;
    p->x = (double)(p->chord->xa - k->left) + p->slope * (0.5 * y - p->chord->ya);
}

// The same place exactly: the result and rest / (2 * height).
static int64_t exactly_at(const struct local *p, int64_t *rest)
{
    const struct chord *c = p->chord;
    return c->xa + floor_div((c->xb - c->xa) * (p->looked_at - 2 * (int64_t)c->ya),
                             2 * (int64_t)height_of(c), rest);
}

static int compare_exactly(const struct local *a, const struct local *b)
{
    int64_t a_rest, b_rest;
    const int64_t a_at = exactly_at(a, &a_rest), b_at = exactly_at(b, &b_rest);
    if (a_at != b_at)
        return a_at < b_at ? -1 : 1;
    const int64_t u = a_rest * height_of(b->chord), v = b_rest * height_of(a->chord);
    return (u > v) - (u < v);
}

// Which one is left at the height looked at: below 0 for a, 0 when they meet. |x| is at most 2^38,
// so what the doubles lose is far below the 1/16 of a grid step from which on they decide.
static inline int compare_at(const struct local *a, const struct local *b)
{
    const double apart = a->x - b->x;
    if (fabs(apart) > 1.0 / 16)
        return apart < 0 ? -1 : 1;
    return compare_exactly(a, b);
}

// The slopes, above 0 when a goes further to the right on the way down.
static inline int compare_slopes(const struct local *a, const struct local *b)
{
    const int64_t u = (a->chord->xb - a->chord->xa) * height_of(b->chord);
    const int64_t v = (b->chord->xb - b->chord->xa) * height_of(a->chord);
    return (u > v) - (u < v);
}

// From left to right at the height looked at. Two that meet there are ordered as they are just
// above it, and two that lie on one line by their numbers.
static inline bool comes_before(const struct local *a, const struct local *b)
{
    const int order = compare_at(a, b);
    if (order != 0)
        return order < 0;
    const int slopes = compare_slopes(a, b);
    return slopes != 0 ? slopes > 0 : a->edge < b->edge;
}

static int is_inside(int32_t winding, enum fill_rule rule)
{
    return rule == FILL_EVEN_ODD ? winding & 1 : winding != 0;
}

// The height at which a chord passes x, as add_long_chord has it. x lies between its ends.
static int32_t height_at(const struct chord *c, int64_t x)
{
    const int64_t width = llabs(c->xb - c->xa);
    int64_t rest;
    return c->ya + (int32_t)floor_div(llabs(x - c->xa) * height_of(c) + width / 2, width, &rest);
}

// Takes a chord that passes the cell.
static void local_add(struct local_cell *k, const struct piece *piece)
{
    const struct chord *c = &piece->chord;
    const int64_t left = k->left, right = left + ONE;
    struct local *p = &k->locals[k->count];
    p->chord = c;
    p->sign = piece->sign;
    p->edge = piece->edge;
    p->slope = c->ya < c->yb ? (double)(c->xb - c->xa) / (c->yb - c->ya) : 0;
    p->top = c->ya;
    p->bottom = c->yb;
    p->x_top = (int32_t)(min64(max64(c->xa, left), right) - left);
    p->x_bottom = (int32_t)(min64(max64(c->xb, left), right) - left);
    p->side_top = p->side_bottom = 0;
    p->flip = p->next_flip = 0;
    p->through = (p->x_top == 0 || p->x_top == ONE || p->top == 0) &&
                 (p->x_bottom == 0 || p->x_bottom == ONE || p->bottom == ONE);
    if (c->xa < left || c->xa > right)
        p->top = height_at(c, c->xa < left ? left : right);
    if (c->xb < left || c->xb > right)
        p->bottom = height_at(c, c->xb < left ? left : right);
    if (min64(c->xa, c->xb) <= left) {
        const bool goes_right = c->xa < c->xb;
        const int32_t y = goes_right ? p->top : p->bottom, by = goes_right ? -p->sign : p->sign;
        *(goes_right ? &p->side_top : &p->side_bottom) = by * (ONE - y) * 2 * ONE;
        k->changes[k->change_count++] = (struct side_change){y, by};
    }
    p->area = (int64_t)p->side_top + p->side_bottom;
    if (p->top < p->bottom) {
        p->area += p->sign * (p->bottom - p->top) * (2 * ONE - p->x_top - p->x_bottom);
    }
    else {
        k->all_through = false; // a level one
    }
    k->count++;
    k->all_through = k->all_through && p->through && p->area != 0;
    k->area += p->area;
}

// The height at which two chords that cross in the cell do so.
static int32_t crossing_height(const struct local *a, const struct local *b)
{
    const int32_t from = max32(a->top, b->top), to = min32(a->bottom, b->bottom);
    // From the chords alone, in one order, so that it is the same in every cell.
    const struct chord *c = a->edge < b->edge ? a->chord : b->chord;
    const struct chord *d = a->edge < b->edge ? b->chord : a->chord;
    const double u = a->edge < b->edge ? a->slope : b->slope;
    const double v = a->edge < b->edge ? b->slope : a->slope;
    const double y = floor(((double)(d->xa - c->xa) - v * d->ya + u * c->ya) / (u - v) + 0.5);
    return !(y > from) ? from : y > to ? to : (int32_t)y;
}

// The same, -1 when they do not cross.
static int32_t crossing_of(const struct local_cell *k, struct local *a, struct local *b)
{
    const int32_t from = max32(a->top, b->top), to = min32(a->bottom, b->bottom);
    if (from >= to || max32(a->x_top, a->x_bottom) < min32(b->x_top, b->x_bottom) ||
        max32(b->x_top, b->x_bottom) < min32(a->x_top, a->x_bottom))
        return -1;
    look_at(k, a, 2 * from);
    look_at(k, b, 2 * from);
    const int above = compare_at(a, b);
    if (above == 0)
        return -1;
    look_at(k, a, 2 * to);
    look_at(k, b, 2 * to);
    if (above * compare_at(a, b) >= 0)
        return -1;
    return crossing_height(a, b);
}

static int by_height(const void *a, const void *b)
{
    const int32_t u = *(const int32_t *)a, v = *(const int32_t *)b;
    return (u > v) - (u < v);
}

// Puts the heights of all ends and crossings in order, each once. The chords are in the order of
// their tops.
static void find_heights(struct local_cell *k, struct local *const *order)
{
    int32_t *h = k->heights;
    size_t count = 0;
    h[count++] = 0;
    h[count++] = ONE;
    for (size_t i = 0; i < k->change_count; i++)
        h[count++] = k->changes[i].y;
    for (size_t i = 0; i < k->count; i++) {
        struct local *p = order[i];
        h[count++] = p->top;
        h[count++] = p->bottom;
        for (size_t n = i + 1; n < k->count && order[n]->top < p->bottom; n++) {
            const int32_t y = crossing_of(k, p, order[n]);
            if (y >= 0)
                h[count++] = y;
        }
    }
    if (count > 32) {
        qsort(h, count, sizeof *h, by_height);
    }
    else {
        for (size_t i = 1; i < count; i++) {
            const int32_t y = h[i];
            size_t at = i;
            for (; at > 0 && h[at - 1] > y; at--)
                h[at] = h[at - 1];
            h[at] = y;
        }
    }
    size_t kept = 1;
    for (size_t i = 1; i < count; i++)
        if (h[i] != h[kept - 1])
            h[kept++] = h[i];
    k->height_count = kept;
}

// x at height y from the cell's left side, to the nearest grid line.
static int32_t x_at(const struct local_cell *k, const struct local *p, int32_t y)
{
    const struct chord *c = p->chord;
    int64_t rest;
    if (y <= p->top)
        return p->x_top;
    if (y >= p->bottom)
        return p->x_bottom;
    const int32_t height = height_of(c);
    const int64_t x =
        c->xa + floor_div((c->xb - c->xa) * (y - c->ya) + height / 2, height, &rest) - k->left;
    return (int32_t)min64(max64(x, 0), ONE);
}

// The signed area to the right of the part of a chord where the inside began or ended at it.
static int64_t flip_area(const struct local_cell *k, const struct local *p, int32_t to)
{
    if (p->flip == 0)
        return 0;
    return (int64_t)p->flip * (to - p->from) * (2 * ONE - x_at(k, p, p->from) - x_at(k, p, to));
}

// The area inside. Between two heights next to each other no chords cross. A chord that goes on as
// before is not cut: its part is added once, when that changes. Without anti-aliasing any area is
// as good as all.
static int64_t inside_area(const struct local_cell *k, struct local **order, int32_t winding,
                           bool antialias, enum fill_rule rule)
{
    size_t passing = 0, begun = 0; // those that pass the strip come first, in order
    int64_t area = 0;
    for (size_t h = 0; h + 1 < k->height_count; h++) {
        const int32_t from = k->heights[h], to = k->heights[h + 1];
        int32_t here = winding;
        for (size_t i = 0; i < k->change_count; i++)
            here += k->changes[i].y <= from ? k->changes[i].by : 0;
        if (is_inside(here, rule)) {
            area += (int64_t)(to - from) * 2 * ONE;
            if (!antialias)
                return FULL;
        }

        size_t kept = 0;
        for (size_t i = 0; i < passing; i++) {
            if (order[i]->bottom <= from)
                area += flip_area(k, order[i], from);
            else
                order[kept++] = order[i];
        }
        for (; begun < k->count && order[begun]->top <= from; begun++)
            order[kept++] = order[begun];
        passing = kept;
        for (size_t i = 0; i < passing; i++) {
            struct local *p = order[i];
            look_at(k, p, from + to);
            size_t at = i;
            for (; at > 0 && comes_before(p, order[at - 1]); at--)
                order[at] = order[at - 1];
            order[at] = p;
        }

        struct local *last = NULL;
        for (size_t i = 0; i < passing; i++) {
            struct local *p = order[i];
            const int was = is_inside(here, rule);
            here += p->sign;
            p->next_flip = is_inside(here, rule) - was;
            if (p->next_flip == 0)
                continue;
            if (last != NULL && compare_at(last, p) == 0 && compare_slopes(last, p) == 0) {
                last->next_flip = p->next_flip = 0; // nothing lies between the two
                last = NULL;
            }
            else {
                last = p;
            }
        }
        for (size_t i = 0; i < passing; i++) {
            struct local *p = order[i];
            if (p->next_flip == p->flip)
                continue;
            if (!antialias)
                return FULL;
            area += flip_area(k, p, from);
            p->flip = p->next_flip;
            p->from = from;
        }
    }
    for (size_t i = 0; i < passing; i++)
        area += flip_area(k, order[i], order[i]->bottom);
    return area;
}

// On which side of a chord's line a point of the cell lies: 1 right, -1 left, 0 when it is so close
// that rounding matters.
static inline int32_t side_of(const struct local_cell *k, const struct local *p, int32_t x,
                              int32_t y)
{
    const struct chord *c = p->chord;
    const int64_t height = height_of(c), width = c->xb - c->xa;
    const int64_t v = (k->left + x - c->xa) * height - (y - c->ya) * width;
    const int64_t near = 4 * (height + llabs(width));
    return (v > near) - (v < -near);
}

// Where another chord crosses, and what that does to the winding number on the way down.
struct crossings_of {
    struct side_change list[FEW_EDGES];
    size_t count;
};

static inline void note_crossing(struct crossings_of *c, int32_t y, int32_t by)
{
    size_t at = c->count++;
    for (; at > 0 && c->list[at - 1].y > y; at--)
        c->list[at] = c->list[at - 1];
    c->list[at] = (struct side_change){y, by};
}

// The same area for a few chords that all go from one side of the cell to another. Each parts the
// cell in two. Behind a chord, seen from the top left corner, the winding number is other by the
// sign of the chord's own area. Along a chord the winding number in front of it changes only where
// another one crosses. Gives -1 when two are too close to tell.
static int64_t through_area(const struct local_cell *k, int32_t winding, enum fill_rule rule)
{
    struct crossings_of crossings[FEW_EDGES];
    int32_t fronts[FEW_EDGES], own[FEW_EDGES];
    int64_t area = is_inside(winding, rule) != 0 ? FULL : 0;
    for (size_t i = 0; i < k->count; i++) {
        const struct local *p = &k->locals[i];
        fronts[i] = winding;
        own[i] = p->area > 0 ? 1 : -1;
        crossings[i].count = 0;
        for (size_t n = 0; n < i; n++) {
            const struct local *q = &k->locals[n];
            const int32_t p_top = side_of(k, q, p->x_top, p->top);
            const int32_t p_bottom = side_of(k, q, p->x_bottom, p->bottom);
            const int32_t q_top = side_of(k, p, q->x_top, q->top);
            const int32_t q_bottom = side_of(k, p, q->x_bottom, q->bottom);
            const bool cross = p_top != p_bottom;
            if (p_top * p_bottom * q_top * q_bottom == 0 || cross != (q_top != q_bottom))
                return -1;
            // The right side is behind a chord when its sign is that of its area.
            fronts[i] += p_top == own[n] * q->sign ? own[n] : 0;
            fronts[n] += q_top == own[i] * p->sign ? own[i] : 0;
            if (cross) {
                const int32_t y = crossing_height(p, q);
                note_crossing(&crossings[i], y, p_bottom * q->sign);
                note_crossing(&crossings[n], y, q_bottom * p->sign);
            }
        }
    }
    for (size_t i = 0; i < k->count; i++) {
        const struct local *p = &k->locals[i];
        int32_t from = p->top, front = fronts[i];
        int32_t flip = is_inside(front + own[i], rule) - is_inside(front, rule);
        int64_t sum = (int64_t)flip * p->side_top;
        for (size_t n = 0; n < crossings[i].count;) {
            const int32_t y = crossings[i].list[n].y;
            for (; n < crossings[i].count && crossings[i].list[n].y == y; n++)
                front += crossings[i].list[n].by;
            const int32_t next = is_inside(front + own[i], rule) - is_inside(front, rule);
            if (next == flip)
                continue;
            sum += (int64_t)(flip * p->sign) * (y - from) *
                   (2 * ONE - x_at(k, p, from) - x_at(k, p, y));
            flip = next;
            from = y;
        }
        sum += (int64_t)(flip * p->sign) * (p->bottom - from) *
               (2 * ONE - x_at(k, p, from) - p->x_bottom);
        area += own[i] * (sum + (int64_t)flip * p->side_bottom);
    }
    return area;
}

// Whether the winding number is nowhere 0 in the cell. Seen from its top left corner, where the
// number is `winding`, a part that runs one way in y, or a convex loop, changes it by nothing or by
// the sign of the area it adds. One that runs one way in x may end in the cell and do both.
static bool never_zero(const struct raster *r, const struct local_cell *k, int32_t winding)
{
    uint32_t chains[FEW_EDGES];
    int64_t areas[FEW_EDGES];
    size_t count = 0;
    if (winding == 0 || k->count > FEW_EDGES)
        return false;
    for (size_t i = 0; i < k->count; i++) {
        const uint32_t chain = r->edges[k->locals[i].edge].y_chain;
        size_t at = 0;
        while (at < count && chains[at] != chain)
            at++;
        if (at == count) {
            chains[count] = chain;
            areas[count++] = 0;
        }
        areas[at] += k->locals[i].area;
    }
    int32_t closest = abs(winding);
    for (size_t i = 0; i < count; i++)
        closest -= winding > 0 ? areas[i] < 0 : areas[i] > 0;
    return closest > 0;
}

// The byte of a conflict from the pieces in its list. False when it has to be sampled.
static bool resolve_cell(const struct raster *r, const struct row *row, const struct conflict *c,
                         const uint32_t *list, enum fill_rule rule, uint8_t *byte)
{
    struct local_cell k;
    if (c->edges > CELL_EDGES)
        return false;
    // Two places in the cell differ by at most one for each edge, so a mean as large as that means
    // that the winding number is nowhere 0.
    if (rule == FILL_WINDING && llabs(c->sum) >= (int64_t)c->edges * FULL) {
        *byte = 255;
        return true;
    }
    k.count = k.change_count = k.height_count = 0;
    k.all_through = r->antialias && c->edges <= FEW_EDGES;
    k.left = ((int64_t)row->x0 + c->column) * ONE;
    k.area = 0;
    for (uint32_t i = 0; i < c->edges; i++)
        local_add(&k, &r->pieces[list[i]]);
    // What the edges in the cell do not account for is the winding number of the corner at its
    // top left, in the whole cell.
    const int32_t winding = (int32_t)((c->sum - k.area) >> FULL_BITS);
    if (rule == FILL_WINDING && never_zero(r, &k, winding)) {
        *byte = 255;
        return true;
    }
    int64_t area = k.all_through ? through_area(&k, winding, rule) : -1;
    if (area < 0) {
        struct local *order[CELL_EDGES];
        const size_t taken = k.count;
        k.count = 0;
        for (size_t i = 0; i < taken; i++) {
            if (k.locals[i].top >= k.locals[i].bottom)
                continue;
            size_t at = k.count++;
            for (; at > 0 && order[at - 1]->top > k.locals[i].top; at--)
                order[at] = order[at - 1];
            order[at] = &k.locals[i];
        }
        find_heights(&k, order);
        area = inside_area(&k, order, winding, r->antialias, rule);
    }
    *byte = (uint8_t)min64(r->antialias ? area >> BYTE_SHIFT : area, 255);
    return true;
}

// Runs over the columns whose inside a chord passes. They are numbered from the row's left side.
static inline bool chord_columns(const struct row *row, const struct chord *c, int32_t *first,
                                 int32_t *last)
{
    const int64_t low = min64(c->xa, c->xb), high = max64(c->xa, c->xb);
    const int64_t width = row->x1 - row->x0;
    const int64_t from = max64((low >> BITS) - row->x0, 0);
    const int64_t to = min64((high == low ? low >> BITS : (high - 1) >> BITS) - row->x0, width - 1);
    if (from > to || (high == low && (low & (ONE - 1)) == 0))
        return false;
    *first = (int32_t)from;
    *last = (int32_t)to;
    return true;
}

// The cells that have too much in them: winding numbers at STRIPS by SAMPLES points in each. All
// chords of the row count, also those beside the clip, so the clip changes nothing.
static void sample_cells(struct raster *r, const struct row *row, size_t count,
                         const int32_t *columns, size_t many, enum fill_rule rule)
{
    const int32_t low = columns[0], high = columns[many - 1];
    const int32_t step = ONE / SAMPLES, apart = ONE / STRIPS;
    // `before` has what changes left of a cell and right of the one before it, a strip after the
    // other, and `samples` what changes at each point of a cell.
    int32_t *const before = r->samples, *const samples = before + (many + 1) * STRIPS;
    memset(before, 0, ((many + 1) * STRIPS + many * STRIPS * SAMPLES) * sizeof *before);
    // For each column between them the first of the cells that is not left of it.
    for (int32_t column = low, i = 0; column <= high; column++) {
        i += columns[i] < column;
        r->next[column] = (uint32_t)i;
    }
    for (size_t n = 0; n < count; n++) {
        const struct chord *c = &r->pieces[n].chord;
        const int32_t sign = r->pieces[n].sign;
        const int32_t first = (c->ya + apart / 2 - 1) / apart,
                      end = (c->yb + apart / 2 - 1) / apart;
        if (first >= end || min64(c->xa, c->xb) >= ((int64_t)row->x0 + high + 1) * ONE)
            continue;
        const double slope = (double)(c->xb - c->xa) / height_of(c);
        for (int32_t strip = first; strip < end; strip++) {
            const double right = slope * (strip * apart + apart / 2 - c->ya);
            const int64_t x = c->xa + (int64_t)right - (right < 0);
            const int64_t column = (x >> BITS) - row->x0;
            if (column > high)
                continue;
            size_t i = column < low ? 0 : r->next[column];
            if (columns[i] == column) {
                // The first point that is not left of it, or none.
                const int32_t point = ((int32_t)(x & (ONE - 1)) + step / 2 - 1) / step;
                if (point < SAMPLES)
                    samples[(i * SAMPLES + (size_t)point) * STRIPS + (size_t)strip] += sign;
                i++;
            }
            before[i * STRIPS + (size_t)strip] += sign;
        }
    }
    int32_t left[STRIPS] = {0};
    for (size_t i = 0; i < many; i++) {
        uint32_t found = 0;
        int32_t here[STRIPS];
        for (size_t strip = 0; strip < STRIPS; strip++)
            here[strip] = left[strip] += before[i * STRIPS + strip];
        for (size_t k = 0; k < SAMPLES; k++) {
            const int32_t *change = samples + (i * SAMPLES + k) * STRIPS;
            if (rule == FILL_EVEN_ODD)
                for (size_t strip = 0; strip < STRIPS; strip++) {
                    here[strip] += change[strip];
                    found += (uint32_t)here[strip] & 1;
                }
            else
                for (size_t strip = 0; strip < STRIPS; strip++) {
                    here[strip] += change[strip];
                    found += here[strip] != 0;
                }
        }
        const uint32_t size = found * 256 / (STRIPS * SAMPLES);
        r->mask[columns[i]] =
            (uint8_t)(!r->antialias ? (found > 0 ? 255 : 0) : min32((int32_t)size, 255));
    }
}

// As many conflicts are looked at together as there is room for. The room grows with the edges,
// so that the time does not grow with edges times columns.
static bool reserve_cells(struct raster *r, size_t stride, size_t most)
{
    const size_t together = 256 + most / 8, sampled = 256 + most / 64;
    return RESERVE(r->cells, r->cell_capacity, stride) &&
           RESERVE(r->walks, r->walk_capacity, most) &&
           RESERVE(r->pieces, r->piece_capacity, most) &&
           RESERVE(r->conflicts, r->conflict_capacity, stride) &&
           RESERVE(r->lists, r->list_capacity, together * CELL_EDGES) &&
           RESERVE(r->sampled, r->sampled_capacity, stride) &&
           RESERVE(r->samples, r->sample_capacity,
                   (sampled + 1) * STRIPS + sampled * STRIPS * SAMPLES) &&
           RESERVE(r->next, r->next_capacity, stride);
}

// Puts the bytes of the row's conflicts into the mask. `count` is the number of its pieces. The
// cells are zero, and lend their x_chain to the number of their conflict.
static void resolve_row(struct raster *r, const struct row *row, size_t count, size_t conflicts,
                        bool crowded, enum fill_rule rule)
{
    const size_t together = r->list_capacity / CELL_EDGES;
    size_t sampled = 0;
    for (size_t i = 0; crowded && i < conflicts; i++)
        r->sampled[sampled++] = r->conflicts[i].column;
    for (size_t start = 0; !crowded && start < conflicts; start += together) {
        struct conflict *some = r->conflicts + start;
        const size_t many = conflicts - start < together ? conflicts - start : together;
        const int32_t low = some[0].column, high = some[many - 1].column;
        for (size_t i = 0; i < many; i++)
            row->cells[some[i].column].x_chain = (uint32_t)i + 1;
        for (size_t n = 0; n < count; n++) {
            int32_t first, last;
            if (!chord_columns(row, &r->pieces[n].chord, &first, &last))
                continue;
            last = min32(last, high);
            for (int32_t column = max32(first, low); column <= last; column++) {
                const uint32_t at = row->cells[column].x_chain;
                if (at == 0)
                    continue;
                struct conflict *c = &some[at - 1];
                if (c->edges < CELL_EDGES)
                    r->lists[(at - 1) * CELL_EDGES + c->edges] = (uint32_t)n;
                c->edges += c->edges <= CELL_EDGES;
            }
        }
        for (size_t i = 0; i < many; i++)
            if (!resolve_cell(r, row, &some[i], r->lists + i * CELL_EDGES, rule,
                              &r->mask[some[i].column]))
                r->sampled[sampled++] = some[i].column;
        for (size_t i = 0; i < many; i++)
            row->cells[some[i].column].x_chain = 0;
    }
    const size_t room = (r->sample_capacity - STRIPS) / (STRIPS * (SAMPLES + 1));
    for (size_t start = 0; start < sampled; start += room)
        sample_cells(r, row, count, r->sampled + start,
                     sampled - start < room ? sampled - start : room, rule);
}

// ---- from areas to bytes ----

// The running sum to 0 .. 255: 256ths of the area, rounded down, and 255 for a full pixel.
static inline uint8_t coverage_of(uint32_t sum)
{
    const uint32_t size = (sum >> 31 != 0 ? 0u - sum : sum) >> BYTE_SHIFT;
    return (uint8_t)(size > 255 ? 255 : size);
}

// Adds up `groups` groups of cells from `*sum` on, writes the coverage of each and clears them.
// This form is the definition; the others must give the same bytes.
static void accumulate_scalar(uint32_t *cells, size_t groups, uint32_t *sum, uint8_t *out)
{
    uint32_t running = *sum;
    for (size_t i = 0; i < groups * GROUP; i++) {
        running += cells[i];
        cells[i] = 0;
        out[i] = coverage_of(running);
    }
    *sum = running;
}

#if defined(__SSE2__)

static inline __m128i coverage_4(__m128i sums)
{
    const __m128i negative = _mm_srai_epi32(sums, 31);
    const __m128i size = _mm_sub_epi32(_mm_xor_si128(sums, negative), negative);
    return _mm_srli_epi32(size, BYTE_SHIFT);
}

static inline __m128i sum_4(uint32_t *cells, __m128i running)
{
    __m128i v = _mm_loadu_si128((const __m128i *)(const void *)cells);
    _mm_storeu_si128((__m128i *)(void *)cells, _mm_setzero_si128());
    v = _mm_add_epi32(v, _mm_slli_si128(v, 4));
    v = _mm_add_epi32(v, _mm_slli_si128(v, 8));
    return _mm_add_epi32(v, running);
}

// Both packs saturate, so a full pixel's 256 becomes 255.
static void accumulate_simd(uint32_t *cells, size_t groups, uint32_t *sum, uint8_t *out)
{
    __m128i running = _mm_set1_epi32((int32_t)*sum);
    for (; groups >= 4; groups -= 4, cells += 16, out += 16) {
        __m128i c[4];
        for (int i = 0; i < 4; i++) {
            running = sum_4(cells + 4 * i, running);
            c[i] = coverage_4(running);
            running = _mm_shuffle_epi32(running, 0xff);
        }
        _mm_storeu_si128((__m128i *)(void *)out, _mm_packus_epi16(_mm_packs_epi32(c[0], c[1]),
                                                                  _mm_packs_epi32(c[2], c[3])));
    }
    for (; groups > 0; groups--, cells += 4, out += 4) {
        running = sum_4(cells, running);
        const __m128i words = _mm_packs_epi32(coverage_4(running), _mm_setzero_si128());
        const int32_t bytes = _mm_cvtsi128_si32(_mm_packus_epi16(words, words));
        memcpy(out, &bytes, 4);
        running = _mm_shuffle_epi32(running, 0xff);
    }
    *sum = (uint32_t)_mm_cvtsi128_si32(running);
}

#elif HAVE_SIMD

static inline uint16x4_t coverage_4(uint32x4_t sums)
{
    const uint32x4_t size = vreinterpretq_u32_s32(vabsq_s32(vreinterpretq_s32_u32(sums)));
    return vmovn_u32(vshrq_n_u32(size, BYTE_SHIFT));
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

// The last step to bytes saturates, so a full pixel's 256 becomes 255.
static void accumulate_simd(uint32_t *cells, size_t groups, uint32_t *sum, uint8_t *out)
{
    uint32x4_t running = vdupq_n_u32(*sum);
    for (; groups >= 4; groups -= 4, cells += 16, out += 16) {
        uint16x4_t c[4];
        for (int i = 0; i < 4; i++) {
            running = sum_4(cells + 4 * i, running);
            c[i] = coverage_4(running);
            running = vdupq_laneq_u32(running, 3);
        }
        vst1q_u8(out, vcombine_u8(vqmovn_u16(vcombine_u16(c[0], c[1])),
                                  vqmovn_u16(vcombine_u16(c[2], c[3]))));
    }
    for (; groups > 0; groups--, cells += 4, out += 4) {
        running = sum_4(cells, running);
        const uint16x4_t c = coverage_4(running);
        const uint32_t bytes =
            vget_lane_u32(vreinterpret_u32_u8(vqmovn_u16(vcombine_u16(c, c))), 0);
        memcpy(out, &bytes, 4);
        running = vdupq_laneq_u32(running, 3);
    }
    *sum = vgetq_lane_u32(running, 0);
}

#else

static void accumulate_simd(uint32_t *cells, size_t groups, uint32_t *sum, uint8_t *out)
{
    accumulate_scalar(cells, groups, sum, out);
}

#endif

static void accumulate(uint32_t *cells, size_t groups, uint32_t *sum, uint8_t *out)
{
    if (HAVE_SIMD)
        accumulate_simd(cells, groups, sum, out);
    else
        accumulate_scalar(cells, groups, sum, out);
}

// The byte of a cell that is no conflict, or of cells without edges. The sum is the winding number
// k and the area with k + 1. Without anti-aliasing an edge in the cell means that there is area
// with each of the two, and one of them is inside.
static inline uint8_t byte_of(int64_t sum, bool has_edge, bool antialias, enum fill_rule rule)
{
    int64_t size = llabs(sum);
    if (rule == FILL_EVEN_ODD) {
        size &= 2 * (int64_t)FULL - 1;
        size = size > FULL ? 2 * (int64_t)FULL - size : size;
    }
    if (!antialias)
        return has_edge || size != 0 ? 255 : 0;
    return (uint8_t)min64(size >> BYTE_SHIFT, 255);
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

static void sweep_row(struct joiner *j, const struct row *row, size_t words)
{
    const size_t end = words * 64;
    const int32_t width = row->x1 - row->x0;
    uint64_t *touched = row->touched;
    uint32_t sum = 0;
    size_t done = 0; // groups
    while ((int64_t)done * GROUP < width) {
        const size_t first = find_group(touched, done, end, true);
        if (first > done) {
            const int32_t to = (int64_t)first * GROUP < width ? (int32_t)first * GROUP : width;
            join_run(j, (int32_t)done * GROUP, to, coverage_of(sum));
        }
        if (first == end)
            break;
        done = find_group(touched, first, end, false);
        accumulate(row->sums + first * GROUP, done - first, &sum, j->mask + first * GROUP);
        if ((int64_t)first * GROUP < width)
            join_mask(j, (int32_t)first * GROUP,
                      (int64_t)done * GROUP < width ? (int32_t)done * GROUP : width);
    }
    flush(j);
    memset(touched, 0, words * sizeof *touched);
}

// Adds up cells from .. to - 1 into the mask, clears them and lists the conflicts.
static inline size_t add_up(struct raster *r, struct cell *cells, size_t from, size_t to,
                            int64_t *sum, size_t conflicts, bool antialias, enum fill_rule rule)
{
    int64_t running = *sum;
    for (size_t i = from; i < to; i++) {
        const struct cell cell = cells[i];
        running += cell.sum;
        // The next place is overwritten until a conflict stays there.
        r->conflicts[conflicts] = (struct conflict){(int32_t)i, 0, running};
        conflicts += (cell.x_chain & cell.y_chain) == MIXED;
        r->mask[i] = byte_of(running, cell.x_chain != 0, antialias, rule);
        cells[i] = (struct cell){0};
    }
    *sum = running;
    return conflicts;
}

// The same for a row. A run without edges has its coverage in its first byte.
static size_t add_up_row(struct raster *r, const struct row *row, size_t words, enum fill_rule rule)
{
    const size_t end = words * 64, width = (size_t)(row->x1 - row->x0);
    size_t done = 0, n = 0;
    int64_t sum = 0;
    while (done * GROUP < width) {
        const size_t first = find_group(row->touched, done, end, true);
        if (first > done)
            r->mask[done * GROUP] = byte_of(sum, false, r->antialias, rule);
        if (first == end)
            break;
        done = find_group(row->touched, first, end, false);
        const size_t from = first * GROUP, to = done * GROUP;
        if (!r->antialias)
            n = add_up(r, row->cells, from, to, &sum, n, false, rule);
        else if (rule == FILL_WINDING)
            n = add_up(r, row->cells, from, to, &sum, n, true, FILL_WINDING);
        else
            n = add_up(r, row->cells, from, to, &sum, n, true, FILL_EVEN_ODD);
    }
    return n;
}

// Sends the mask of add_up_row.
static void send_row(struct joiner *j, const struct row *row, size_t words)
{
    const size_t end = words * 64;
    const int64_t width = row->x1 - row->x0;
    size_t done = 0;
    while ((int64_t)done * GROUP < width) {
        const size_t first = find_group(row->touched, done, end, true);
        if (first > done)
            join_run(j, (int32_t)done * GROUP, (int32_t)min64((int64_t)first * GROUP, width),
                     j->mask[done * GROUP]);
        if (first == end)
            break;
        done = find_group(row->touched, first, end, false);
        if ((int64_t)first * GROUP < width)
            join_mask(j, (int32_t)first * GROUP, (int32_t)min64((int64_t)done * GROUP, width));
    }
    flush(j);
    memset(row->touched, 0, words * sizeof *row->touched);
}

// ---- the sweep ----

// Puts the numbers of the edges into `order`, by the row they start in, and gives the largest
// number of edges that any row has.
static size_t sort_edges(struct raster *r, int32_t top, size_t rows)
{
    size_t *first = r->row_first;
    uint32_t *crowds = r->crowds; // at first, edges whose last row it is
    memset(first, 0, (rows + 1) * sizeof *first);
    memset(crowds, 0, rows * sizeof *crowds);
    for (size_t i = 0; i < r->edge_count; i++) {
        const int64_t last = ((edge_bottom(&r->edges[i]) - 1) >> BITS) - top;
        first[(size_t)max64((r->edges[i].y0 >> BITS) - top, 0) + 1]++;
        crowds[(size_t)min64(last, (int64_t)rows - 1)]++;
    }
    size_t here = 0, most = 0;
    for (size_t i = 0; i < rows; i++) {
        here += first[i + 1];
        most = here > most ? here : most;
        const uint32_t ends = crowds[i];
        crowds[i] = (uint32_t)here;
        here -= ends;
        first[i + 1] += first[i];
    }
    for (size_t i = 0; i < r->edge_count; i++)
        r->order[first[(size_t)max64((r->edges[i].y0 >> BITS) - top, 0)]++] = (uint32_t)i;
    // Each entry has moved on to the start of the next row.
    memmove(first + 1, first, rows * sizeof *first);
    first[0] = 0;
    return most;
}

// Adds the edges right of the clip to the numbers for the rows.
static void count_beside(struct raster *r, int32_t top, size_t rows)
{
    memset(r->changes, 0, (rows + 1) * sizeof *r->changes);
    for (size_t i = 0; i < r->beside_count; i++) {
        const int64_t from = max64((int64_t)r->beside[i].first - top, 0);
        const int64_t to = min64((int64_t)r->beside[i].last - top + 1, (int64_t)rows);
        if (from < to) {
            r->changes[from]++;
            r->changes[to]--;
        }
    }
    int32_t here = 0;
    for (size_t i = 0; i < rows; i++) {
        here += r->changes[i];
        r->crowds[i] += (uint32_t)here;
    }
}

// One convex loop: every edge is added as it is, a band at a time.
static void sweep_convex(struct raster *r, struct band band, size_t rows, struct joiner *joiner)
{
    const int32_t top = band.y0;
    size_t active = 0;
    for (size_t i = 0; i < rows; i += RASTER_BAND_ROWS) {
        const size_t end = i + RASTER_BAND_ROWS < rows ? i + RASTER_BAND_ROWS : rows;
        band.y0 = top + (int32_t)i;
        band.y1 = top + (int32_t)end;
        for (size_t n = r->row_first[i]; n < r->row_first[end]; n++)
            r->active[active++] = r->order[n];
        size_t kept = 0;
        for (size_t n = 0; n < active; n++) {
            const struct edge *e = &r->edges[r->active[n]];
            if (e->height != 0)
                add_to_band(&band, e);
            if (edge_bottom(e) > (int64_t)band.y1 * ONE)
                r->active[kept++] = r->active[n];
        }
        active = kept;
        for (int32_t y = band.y0; y < band.y1; y++) {
            const struct row row = band_row(&band, y);
            joiner->y = y;
            sweep_row(joiner, &row, band.words);
        }
    }
}

// Every other shape, a row at a time.
static void sweep_cells(struct raster *r, const struct row *row, size_t words, size_t rows,
                        int32_t top, enum fill_rule rule, struct joiner *joiner)
{
    size_t count = 0;
    for (size_t i = 0; i < rows; i++) {
        const int32_t y = top + (int32_t)i;
        for (size_t n = r->row_first[i]; n < r->row_first[i + 1]; n++)
            walk_begin(&r->walks[count++], &r->edges[r->order[n]], (int64_t)y * ONE);
        size_t kept = 0;
        for (size_t n = 0; n < count; n++) {
            struct walk *w = &r->walks[n];
            const struct edge *e = w->edge;
            struct piece *p = &r->pieces[n];
            p->chord = walk_row(w, (int64_t)y * ONE);
            p->sign = e->height < 0 ? -1 : 1;
            p->edge = (uint32_t)(e - r->edges);
            add_chord(&(struct pen){row, p->sign, e->x_chain, e->y_chain}, &p->chord);
            if (edge_bottom(e) > (int64_t)(y + 1) * ONE) {
                if (kept != n)
                    r->walks[kept] = *w;
                kept++;
            }
        }
        const size_t conflicts = add_up_row(r, row, words, rule);
        if (conflicts > 0)
            resolve_row(r, row, count, conflicts, r->crowds[i] > ROW_EDGES, rule);
        count = kept;
        joiner->y = y;
        send_row(joiner, row, words);
    }
}

bool raster_sweep(struct raster *raster, enum fill_rule rule, span_function function, void *context)
{
    struct raster *r = raster;
    if (!end_subpath(r) || r->failed)
        return false;
    if (r->is_rect) {
        raster_rect(r->rect, r->clip, r->antialias, function, context);
        return true;
    }
    if (r->edge_count == 0)
        return true;

    struct pixel_box box = {(int32_t)(r->extent.x0 >> BITS),
                            (int32_t)max64(r->extent.y0 >> BITS, r->clip.y0),
                            (int32_t)((r->extent.x1 + ONE - 1) >> BITS),
                            (int32_t)min64((r->extent.y1 + ONE - 1) >> BITS, r->clip.y1)};
    box = pixel_box_intersect(box, r->clip);
    if (pixel_box_is_empty(box))
        return true;

    // All memory first, so that a failure reports nothing.
    const bool plain = r->convex && r->antialias;
    const size_t width = (size_t)(box.x1 - box.x0), rows = (size_t)(box.y1 - box.y0);
    // An edge on the right side of the last column adds to the next two cells.
    const size_t words = (width + 2 + 64 * GROUP - 1) / (64 * GROUP);
    const size_t stride = (width + 2 + GROUP - 1) / GROUP * GROUP;
    // Without so many edges no row is crowded.
    const bool beside =
        !plain && r->beside_count > 0 && r->edge_count + r->beside_count > ROW_EDGES;
    const size_t band_rows = rows < RASTER_BAND_ROWS ? rows : RASTER_BAND_ROWS;
    if (!RESERVE(r->order, r->order_capacity, r->edge_count) ||
        !RESERVE(r->row_first, r->row_capacity, rows + 1) ||
        !RESERVE(r->crowds, r->crowd_capacity, rows) ||
        (beside && !RESERVE(r->changes, r->change_capacity, rows + 1)) ||
        !RESERVE(r->touched, r->touched_capacity, words * (plain ? band_rows : 1)) ||
        !RESERVE(r->mask, r->mask_capacity, stride))
        return false;
    const size_t most = sort_edges(r, box.y0, rows);
    if (beside)
        count_beside(r, box.y0, rows);
    if (plain ? !RESERVE(r->active, r->active_capacity, r->edge_count) ||
                    !RESERVE(r->sums, r->sum_capacity, stride * band_rows)
              : !reserve_cells(r, stride, most))
        return false;

    struct joiner joiner = {
        .function = function, .context = context, .mask = r->mask, .x0 = box.x0};
    const struct band band = {r->sums, r->touched, stride, words, box.y0, box.y1, box.x0, box.x1};
    if (plain)
        sweep_convex(r, band, rows, &joiner);
    else
        sweep_cells(r, &(struct row){NULL, r->cells, r->touched, box.x0, box.x1}, words, rows,
                    box.y0, rule, &joiner);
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

// A side goes to the nearest 1/256 of a pixel, the larger one in a tie.
static int32_t side_to_grid(double v)
{
    return (int32_t)floor(fmin(fmax(v, -LIMIT), LIMIT) * (double)RECT_ONE + 0.5);
}

struct pixel_box raster_rect_pixels(struct box box)
{
    if (isnan(box.x0) || isnan(box.y0) || isnan(box.x1) || isnan(box.y1))
        return (struct pixel_box){0, 0, 0, 0};
    const int32_t left = side_to_grid(fmin(box.x0, box.x1));
    const int32_t right = side_to_grid(fmax(box.x0, box.x1));
    const int32_t top = side_to_grid(fmin(box.y0, box.y1));
    const int32_t bottom = side_to_grid(fmax(box.y0, box.y1));
    if (left == right || top == bottom)
        return (struct pixel_box){0, 0, 0, 0};
    return (struct pixel_box){left >> RECT_BITS, top >> RECT_BITS,
                              (right + RECT_ONE - 1) >> RECT_BITS,
                              (bottom + RECT_ONE - 1) >> RECT_BITS};
}

// A rectangle's bytes are 255ths of the area, rounded down, where every other shape has 256ths.
// Without anti-aliasing every pixel that it reaches into is painted.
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
    const struct pixel_box b = {left >> RECT_BITS, top >> RECT_BITS,
                                (right + RECT_ONE - 1) >> RECT_BITS,
                                (bottom + RECT_ONE - 1) >> RECT_BITS};
    const struct pixel_box seen = pixel_box_intersect(b, pixel_box_intersect(clip, allowed));
    if (left == right || top == bottom || pixel_box_is_empty(seen))
        return;

    int32_t y = seen.y0;
    while (y < seen.y1) {
        // The rows from y to `next` have the same height inside the rectangle.
        int32_t next = seen.y1, height = RECT_ONE;
        if (antialias) {
            height = min32(bottom, (y + 1) * RECT_ONE) - max32(top, y * RECT_ONE);
            next = height < RECT_ONE ? y + 1 : min32(seen.y1, bottom >> RECT_BITS);
        }
        struct rect_row row = {.count = 0};
        int32_t x = seen.x0;
        while (x < seen.x1) {
            int32_t end = seen.x1, width = RECT_ONE;
            if (antialias) {
                width = min32(right, (x + 1) * RECT_ONE) - max32(left, x * RECT_ONE);
                end = width < RECT_ONE ? x + 1 : min32(seen.x1, right >> RECT_BITS);
            }
            rect_row_add(&row, x, end - x, (uint8_t)(255 * width * height >> (2 * RECT_BITS)));
            x = end;
        }
        rect_row_finish(&row);
        rect_row_send(&row, y, next, function, context);
        y = next;
    }
}
