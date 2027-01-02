// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// Host test for the rasteriser and the clip. They stand against what macOS stored (measured.h),
// the area inside a shape under its rule computed in doubles from the lines alone, and a clip that
// is one byte for each pixel. Then the properties the headers promise: shared edges, independence
// of the clip box, no allocation once warm, failed allocations.

#include <math.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

// The allocator counts, and can fail from a chosen call on.
static unsigned long alloc_calls;
static unsigned long alloc_fail_at; // 0: never

static bool alloc_allowed(void)
{
    alloc_calls++;
    return alloc_fail_at == 0 || alloc_calls < alloc_fail_at;
}

static void *test_malloc(size_t size)
{
    return alloc_allowed() ? malloc(size) : NULL;
}

static void *test_calloc(size_t count, size_t size)
{
    return alloc_allowed() ? calloc(count, size) : NULL;
}

static void *test_realloc(void *ptr, size_t size)
{
    return alloc_allowed() ? realloc(ptr, size) : NULL;
}

#define malloc test_malloc
#define calloc test_calloc
#define realloc test_realloc
#include "raster/clip.c"
#include "raster/raster.c"
#undef malloc
#undef calloc
#undef realloc

#include "measured.h"

static const double PI = 3.14159265358979323846;

static void fail(const char *file, int line, const char *what)
{
    fprintf(stderr, "FAIL %s:%d: %s\n", file, line, what);
    abort();
}

static unsigned long checks;

#define CHECK(cond)                                                                                \
    do {                                                                                           \
        checks++;                                                                                  \
        if (!(cond))                                                                               \
            fail(__FILE__, __LINE__, #cond);                                                       \
    } while (0)

// For conditions that are looked at a number of times that says nothing.
#define REQUIRE(cond)                                                                              \
    do {                                                                                           \
        if (!(cond))                                                                               \
            fail(__FILE__, __LINE__, #cond);                                                       \
    } while (0)

// ---- random numbers ----

static uint64_t rng_state;

static uint32_t next_u32(void)
{
    rng_state += 0x9E3779B97F4A7C15ULL;
    uint64_t z = rng_state;
    z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ULL;
    z = (z ^ (z >> 27)) * 0x94D049BB133111EBULL;
    z ^= z >> 31;
    return (uint32_t)(z >> 32);
}

static int32_t between(int32_t low, int32_t high) // both included
{
    return low + (int32_t)(next_u32() % (uint32_t)(high - low + 1));
}

// A position on the grid of 1/256, given in pixels.
static double on_grid(double low, double high)
{
    return between((int32_t)(low * 256), (int32_t)(high * 256)) / 256.0;
}

static double anywhere(double low, double high)
{
    return low + (high - low) * (next_u32() / 4294967296.0);
}

// ---- a canvas that checks what it is sent ----

#define SIDE 96
#define POLYGON_MAX 64

struct canvas {
    struct pixel_box box; // at most SIDE by SIDE
    uint8_t bytes[SIDE][SIDE];
    int32_t last_y, last_x; // the end of the last span
    unsigned long spans, masks;
};

static void canvas_init(struct canvas *c, struct pixel_box box)
{
    memset(c, 0, sizeof *c);
    c->box = box;
    c->last_y = INT32_MIN;
}

static void canvas_span(void *context, const struct span *s)
{
    struct canvas *c = context;
    REQUIRE(s->length > 0);
    REQUIRE(s->y >= c->box.y0 && s->y < c->box.y1);
    REQUIRE(s->x >= c->box.x0 && s->x + s->length <= c->box.x1);
    REQUIRE(s->y > c->last_y || (s->y == c->last_y && s->x >= c->last_x));
    REQUIRE(s->mask != NULL ? s->coverage == 255 : s->coverage != 0);
    c->last_y = s->y;
    c->last_x = s->x + s->length;
    c->spans++;
    c->masks += s->mask != NULL;
    for (int32_t i = 0; i < s->length; i++)
        c->bytes[s->y - c->box.y0][s->x - c->box.x0 + i] =
            s->mask != NULL ? s->mask[i] : s->coverage;
}

static uint8_t pixel(const struct canvas *c, int32_t x, int32_t y)
{
    return c->bytes[y - c->box.y0][x - c->box.x0];
}

static struct raster *raster;
static struct path_sink sink;

static void send(const struct point *p, int count)
{
    REQUIRE(sink.move(sink.context, p[0]));
    for (int i = 1; i < count; i++)
        REQUIRE(sink.line(sink.context, p[i]));
    REQUIRE(sink.close(sink.context));
}

static unsigned long convex_shapes;

static unsigned long resolved_shapes;

// The same shape with every edge as a chain of its own, so that each pixel with two edges is taken
// for one with several winding numbers. It must give the same bytes. More edges than these may be
// sampled then, which is not exact. Without anti-aliasing long edges are left out: two may lie
// closer than the grid to each other in a row, with an area between them that only the plain sum's
// edge tells of.
static void sweep_resolved(const struct canvas *c, struct pixel_box box, enum fill_rule rule)
{
    enum { MOST = CELL_EDGES };
    static struct canvas resolved;
    struct edge kept[MOST];
    if (raster->edge_count > MOST || raster->edge_count == 0 || raster->is_rect)
        return;
    for (size_t i = 0; i < raster->edge_count && !raster->antialias; i++)
        if (llabs(raster->edges[i].height) > 1024 * ONE ||
            llabs(edge_width(&raster->edges[i])) > 1024 * ONE)
            return;
    memcpy(kept, raster->edges, raster->edge_count * sizeof *kept);
    for (size_t i = 0; i < raster->edge_count; i++)
        raster->edges[i].x_chain = raster->edges[i].y_chain = (uint32_t)i + 1;
    const bool convex = raster->convex;
    raster->convex = false;
    canvas_init(&resolved, box);
    REQUIRE(raster_sweep(raster, rule, canvas_span, &resolved));
    raster->convex = convex;
    memcpy(raster->edges, kept, raster->edge_count * sizeof *kept);
    REQUIRE(memcmp(resolved.bytes, c->bytes, sizeof c->bytes) == 0);
    resolved_shapes++;
}

// Sweeps what was sent. A shape that the rasteriser takes for a convex loop is added up without a
// look at its winding numbers; sent through the general way it must give the same bytes.
static void sweep(struct canvas *c, struct pixel_box box, enum fill_rule rule)
{
    canvas_init(c, box);
    REQUIRE(raster_sweep(raster, rule, canvas_span, c));
    if (raster->convex && raster->antialias && !raster->is_rect) {
        static struct canvas general;
        canvas_init(&general, box);
        raster->convex = false;
        REQUIRE(raster_sweep(raster, rule, canvas_span, &general));
        raster->convex = true;
        REQUIRE(memcmp(general.bytes, c->bytes, sizeof c->bytes) == 0);
        convex_shapes++;
    }
    sweep_resolved(c, box, rule);
}

static void draw(struct canvas *c, struct pixel_box box, bool antialias, enum fill_rule rule,
                 const struct point *p, int count)
{
    REQUIRE(raster_begin(raster, box, antialias));
    send(p, count);
    sweep(c, box, rule);
}

// ---- the exact area ----

// Cuts a polygon at a line across axis 0 (x) or 1 (y) and keeps one side.
static int cut(const struct point *in, int count, struct point *out, int axis, double at,
               bool keep_larger)
{
    int kept = 0;
    for (int i = 0; i < count; i++) {
        const struct point a = in[i], b = in[(i + 1) % count];
        const double da = (axis == 0 ? a.x : a.y) - at, db = (axis == 0 ? b.x : b.y) - at;
        const bool ia = keep_larger ? da >= 0 : da <= 0, ib = keep_larger ? db >= 0 : db <= 0;
        if (ia)
            out[kept++] = a;
        if (ia != ib) {
            const double t = da / (da - db);
            struct point m = {a.x + t * (b.x - a.x), a.y + t * (b.y - a.y)};
            if (axis == 0)
                m.x = at;
            else
                m.y = at;
            out[kept++] = m;
        }
    }
    return kept;
}

// The signed area of the polygon inside a pixel: each part counted as often as it is wound
// around. Positive is the sense in which the corners (0,0), (1,0), (1,1) turn.
static double signed_area(const struct point *p, int count, int32_t x, int32_t y)
{
    struct point a[4 * POLYGON_MAX], b[4 * POLYGON_MAX];
    int n = cut(p, count, a, 0, x, true);
    n = cut(a, n, b, 0, x + 1, false);
    n = cut(b, n, a, 1, y, true);
    n = cut(a, n, b, 1, y + 1, false);
    double twice = 0;
    for (int i = 0; i < n; i++) {
        const struct point u = b[i], v = b[(i + 1) % n];
        twice += (u.x - x) * (v.y - y) - (v.x - x) * (u.y - y);
    }
    return twice / 2;
}

// ---- the area inside a shape ----

// The lines of a shape, and the heights at which two of them cross or one ends.
struct reference {
    struct point a[256], b[256];
    double heights[20000];
    int count, height_count;
};

static struct reference reference;

static void reference_add(const struct point *p, int count)
{
    struct reference *r = &reference;
    for (int i = 0; i < count; i++) {
        const struct point a = p[i], b = p[(i + 1) % count];
        REQUIRE(r->count < 256);
        r->a[r->count] = a;
        r->b[r->count++] = b;
    }
}

static int by_value(const void *a, const void *b)
{
    const double u = *(const double *)a, v = *(const double *)b;
    return (u > v) - (u < v);
}

static void reference_finish(void)
{
    struct reference *r = &reference;
    r->height_count = 0;
    for (int i = 0; i < r->count; i++) {
        const struct point a = r->a[i], b = r->b[i];
        REQUIRE(r->height_count + 1 + i < 20000);
        r->heights[r->height_count++] = a.y;
        for (int k = 0; k < i; k++) {
            const struct point c = r->a[k], d = r->b[k];
            const double turn = (b.x - a.x) * (d.y - c.y) - (b.y - a.y) * (d.x - c.x);
            // A level line has its height in the list already.
            if (turn == 0 || a.y == b.y || c.y == d.y)
                continue;
            const double t = ((c.x - a.x) * (d.y - c.y) - (c.y - a.y) * (d.x - c.x)) / turn;
            if (t > 0 && t < 1)
                r->heights[r->height_count++] = a.y + t * (b.y - a.y);
        }
    }
    qsort(r->heights, (size_t)r->height_count, sizeof r->heights[0], by_value);
}

static void reference_polygon(const struct point *p, int count)
{
    reference.count = 0;
    reference_add(p, count);
    reference_finish();
}

// The integral of v limited to 0 .. 1.
static double limited(double v)
{
    return v <= 0 ? 0 : v >= 1 ? v - 0.5 : v * v / 2;
}

// The share of column x to the right of a line that runs from u to v over the height looked at.
static double right_share(double u, double v, int32_t x)
{
    const double a = x + 1 - u, b = x + 1 - v;
    if (fabs(a - b) < 1e-5)
        return fmin(1, fmax(0, (a + b) / 2));
    return (limited(b) - limited(a)) / (b - a);
}

struct crossing_line {
    double middle, top, bottom;
    int sign;
};

static int by_middle(const void *a, const void *b)
{
    return by_value(&((const struct crossing_line *)a)->middle,
                    &((const struct crossing_line *)b)->middle);
}

// The area inside each pixel of row y from column x0 on. Between two heights no lines cross, so
// the inside is made of trapezoids there.
static void reference_row(int32_t y, int32_t x0, int32_t columns, enum fill_rule rule, double *area)
{
    const struct reference *r = &reference;
    for (int32_t i = 0; i < columns; i++)
        area[i] = 0;
    double top = y;
    for (int h = 0; h <= r->height_count && top < y + 1; h++) {
        const double bottom = h < r->height_count ? fmin(r->heights[h], y + 1) : y + 1;
        if (bottom <= top)
            continue;
        struct crossing_line lines[256];
        int count = 0;
        const double middle = (top + bottom) / 2;
        for (int i = 0; i < r->count; i++) {
            const struct point a = r->a[i], b = r->b[i];
            if ((a.y <= middle) == (b.y <= middle))
                continue;
            const double slope = (b.x - a.x) / (b.y - a.y);
            lines[count++] =
                (struct crossing_line){a.x + (middle - a.y) * slope, a.x + (top - a.y) * slope,
                                       a.x + (bottom - a.y) * slope, b.y > a.y ? 1 : -1};
        }
        qsort(lines, (size_t)count, sizeof lines[0], by_middle);
        for (int i = 0, winding = 0; i < count; i++) {
            const bool was = rule == FILL_EVEN_ODD ? (winding & 1) != 0 : winding != 0;
            winding += lines[i].sign;
            const bool is = rule == FILL_EVEN_ODD ? (winding & 1) != 0 : winding != 0;
            if (was == is)
                continue;
            for (int32_t k = 0; k < columns; k++)
                area[k] += (is ? 1 : -1) * (bottom - top) *
                           right_share(lines[i].top, lines[i].bottom, x0 + k);
        }
        top = bottom;
    }
}

static bool meets_pixel(struct point a, struct point b, int32_t x, int32_t y)
{
    const struct point line[2] = {a, b};
    struct point one[8], two[8];
    int n = cut(line, 2, one, 0, x, true);
    n = cut(one, n, two, 0, x + 1, false);
    n = cut(two, n, one, 1, y, true);
    return cut(one, n, two, 1, y + 1, false) > 0;
}

// 256ths of an area, rounded down, 255 for a full pixel; and 255ths for a lone rectangle. The
// areas given are exact.
static int shape_byte(double area)
{
    return (int)fmin(255, floor(256 * area));
}

static int rect_byte(double area)
{
    return (int)floor(255 * area);
}

// The pixels that are not what the area makes of them. Ends of lines, and where they pass from
// row to row and from column to column, are rounded to 1/16384 pixel: each line may change the
// area by `each`. Without anti-aliasing a pixel may miss less than that, and has none without
// area.
static int differing_from_reference(const struct canvas *c, enum fill_rule rule, bool antialias,
                                    double each)
{
    int wrong = 0;
    for (int32_t y = c->box.y0; y < c->box.y1; y++) {
        double area[SIDE];
        reference_row(y, c->box.x0, c->box.x1 - c->box.x0, rule, area);
        for (int32_t x = c->box.x0; x < c->box.x1; x++) {
            const double a = area[x - c->box.x0];
            const int got = pixel(c, x, y);
            int lines = 1;
            for (int i = 0; i < reference.count; i++)
                lines += meets_pixel(reference.a[i], reference.b[i], x, y);
            const double slack = lines * each;
            if (antialias)
                wrong += got < shape_byte(fmax(0, a - slack)) || got > shape_byte(a + slack);
            else
                wrong += (got != 0 && got != 255) || (got == 0 && a > slack) ||
                         (got == 255 && a < 1e-12);
        }
    }
    return wrong;
}

static const double line_error = 1 / 16384.0;

// Shapes whose sides all run along the axes, on the grid: every byte is the exact area, rounded
// down. The areas have 16 fractional bits, so the doubles are exact here. A staircase has at least
// two steps, so it is never a rectangle.
static void test_exact(void)
{
    static const struct pixel_box box = {-5, -3, 40, 30};
    rng_state = 1;
    for (int round = 0; round < 150; round++) {
        struct point p[24];
        int n = 0;
        // A staircase up and a flat bottom.
        const int steps = between(2, 10);
        double x = on_grid(-7, 3);
        const double bottom = on_grid(20, 32);
        p[n++] = (struct point){x, bottom};
        for (int i = 0; i < steps; i++) {
            const double y = on_grid(-5, 19);
            p[n++] = (struct point){x, y};
            x += on_grid(0, round % 3 == 0 ? 1 : 6);
            p[n++] = (struct point){x, y};
        }
        p[n++] = (struct point){x, bottom};

        static struct canvas c;
        for (int rule = 0; rule < 2; rule++) {
            draw(&c, box, true, (enum fill_rule)rule, p, n);
            int wrong = 0;
            for (int32_t yy = box.y0; yy < box.y1; yy++)
                for (int32_t xx = box.x0; xx < box.x1; xx++)
                    wrong += pixel(&c, xx, yy) != shape_byte(fabs(signed_area(p, n, xx, yy)));
            CHECK(wrong == 0);
        }
    }
}

// Corners around a centre by rising angle, without the library's sine: a simple polygon.
static int around(struct point *p, double radius, bool grid)
{
    const int count = between(3, 11);
    const double cx = anywhere(5, 35), cy = anywhere(5, 25);
    for (int i = 0; i < count; i++) {
        // A direction on the unit square's edge; an even step of it never turns back.
        const double t = 8 * (i + 0.9 * anywhere(0, 1)) / count;
        const double u = fmod(t, 2) - 1;
        const double dx = t < 2 ? 1 : t < 4 ? -u : t < 6 ? -1 : u;
        const double dy = t < 2 ? u : t < 4 ? 1 : t < 6 ? -u : -1;
        const double far = anywhere(0.2, 1) * radius;
        p[i] = (struct point){cx + dx * far, cy + dy * far};
        if (grid)
            p[i] = (struct point){floor(p[i].x * 256 + 0.5) / 256, floor(p[i].y * 256 + 0.5) / 256};
    }
    return count;
}

// Simple polygons. Their winding numbers are all 0 and 1, or 0 and -1, so adding up their signed
// areas is right as it is, and must give the bytes that the general way gives.
static void test_polygons(void)
{
    static const struct pixel_box box = {0, 0, 40, 30};
    static struct canvas c, plain;
    struct point p[16];
    rng_state = 2;
    for (int round = 0; round < 600; round++) {
        const int count = around(p, round % 4 == 0 ? 3 : round % 4 == 1 ? 60 : 20, round % 2 == 0);
        const enum fill_rule rule = (round & 2) != 0 ? FILL_WINDING : FILL_EVEN_ODD;
        draw(&c, box, true, rule, p, count);
        reference_polygon(p, count);
        CHECK(differing_from_reference(&c, rule, true, line_error) == 0);
        canvas_init(&plain, box);
        raster->convex = true;
        REQUIRE(raster_sweep(raster, rule, canvas_span, &plain));
        CHECK(memcmp(plain.bytes, c.bytes, sizeof c.bytes) == 0);
    }
}

// Convex loops of up to 60 lines, some with lines nearly or exactly in one direction: draw()
// compares the two ways. The corners lie on a circle, then are stretched and turned.
static void test_convex(void)
{
    static const struct pixel_box box = {0, 0, 90, 90};
    static struct canvas c;
    rng_state = 14;
    const unsigned long before = convex_shapes;
    for (int round = 0; round < 400; round++) {
        struct point p[POLYGON_MAX];
        const int count = between(3, 60);
        const double radius = round % 3 == 0 ? 3 : 40, tilt = anywhere(0, 7), flat = anywhere(0, 1);
        const double cx = anywhere(20, 70), cy = anywhere(20, 70);
        for (int i = 0; i < count; i++) {
            const double turn = 2 * PI * (round % 2 == 0 ? i : count - i) / count;
            const double u = radius * cos(turn), v = radius * flat * sin(turn);
            p[i] = (struct point){cx + cos(tilt) * u - sin(tilt) * v,
                                  cy + sin(tilt) * u + cos(tilt) * v};
        }
        draw(&c, box, true, FILL_WINDING, p, count);
        reference_polygon(p, count);
        CHECK(differing_from_reference(&c, FILL_WINDING, true, line_error) == 0);
    }
    CHECK(convex_shapes - before > 350);
}

// Shapes that cross themselves, lie over themselves and touch themselves, under both rules, with
// and without anti-aliasing.
static void test_winding(void)
{
    static const struct pixel_box box = {0, 0, 24, 18};
    static struct canvas c;
    struct point p[12];
    rng_state = 3;
    for (int round = 0; round < 400; round++) {
        const int count = between(4, 12);
        const double reach = round % 3 == 0 ? 4 : 0;
        for (int i = 0; i < count; i++) {
            p[i] = (struct point){on_grid(reach, 24 - 3 * reach), on_grid(reach, 18 - 2 * reach)};
            if (round % 4 == 1) // many lines along the axes and along each other
                p[i] = (struct point){floor(p[i].x / 4) * 2 + 0.5, floor(p[i].y / 4) * 2 + 0.25};
            if (round % 4 == 2 && i >= 3) // over its own first lines
                p[i] = p[i % 3];
        }
        reference_polygon(p, count);
        for (int which = 0; which < 4; which++) {
            const enum fill_rule rule = (enum fill_rule)(which & 1);
            draw(&c, box, which < 2, rule, p, count);
            CHECK(raster->is_rect ||
                  differing_from_reference(&c, rule, which < 2, line_error) == 0);
        }
    }
}

// ---- rectangles ----

static void rect_lines(struct canvas *c, struct pixel_box clip, bool antialias, struct box b)
{
    const struct point p[4] = {{b.x0, b.y0}, {b.x1, b.y0}, {b.x1, b.y1}, {b.x0, b.y1}};
    draw(c, clip, antialias, FILL_WINDING, p, 4);
}

static bool rect_is_same(struct pixel_box clip, bool antialias, struct box b)
{
    static struct canvas one, two;
    rect_lines(&one, clip, antialias, b);
    canvas_init(&two, clip);
    raster_rect(b, clip, antialias, canvas_span, &two);
    return memcmp(one.bytes, two.bytes, sizeof one.bytes) == 0;
}

static void test_rects(void)
{
    // Every position of both edges of one side over two pixels, through the lines and directly,
    // and against w * h. The other side covers one pixel in full or in part.
    for (int way = 0; way < 2; way++)
        for (int other = 0; other < 2; other++)
            for (int a = 0; a <= 512; a++) {
                const struct pixel_box clip = {0, 0, 2, 2};
                const double high = other == 0 ? 1 : 77 / 256.0;
                int wrong = 0;
                for (int b = a; b <= 512; b++) {
                    struct box r = {a / 256.0, 0, b / 256.0, high};
                    if (way == 1)
                        r = (struct box){0, a / 256.0, high, b / 256.0};
                    struct canvas c = {.box = clip, .last_y = INT32_MIN};
                    struct canvas lines = c;
                    raster_rect(r, clip, true, canvas_span, &c);
                    REQUIRE(raster_begin(raster, clip, true));
                    const struct point p[4] = {
                        {r.x0, r.y0}, {r.x1, r.y0}, {r.x1, r.y1}, {r.x0, r.y1}};
                    send(p, 4);
                    REQUIRE(raster_sweep(raster, FILL_WINDING, canvas_span, &lines));
                    for (int i = 0; i < 4; i++) {
                        const int x = i & 1, y = i >> 1;
                        const double w = fmax(0, fmin(r.x1, x + 1) - fmax(r.x0, x));
                        const double h = fmax(0, fmin(r.y1, y + 1) - fmax(r.y0, y));
                        wrong += pixel(&c, x, y) != rect_byte(w * h);
                        wrong += pixel(&lines, x, y) != pixel(&c, x, y);
                    }
                }
                CHECK(wrong == 0);
            }

    rng_state = 4;
    for (int round = 0; round < 3000; round++) {
        struct pixel_box clip = {between(-20, 10), between(-20, 10), 0, 0};
        clip.x1 = clip.x0 + between(1, 90);
        clip.y1 = clip.y0 + between(1, 40);
        struct box b = {anywhere(-40, 90), anywhere(-40, 50), 0, 0};
        const double size = round % 3 == 0 ? 2 : 60;
        b.x1 = b.x0 + anywhere(-size, size);
        b.y1 = b.y0 + anywhere(-size, size);
        if (round % 5 == 0)
            b = (struct box){floor(b.x0), floor(b.y0) + 0.5, floor(b.x1) + 0.5, floor(b.y1)};
        if (round % 7 == 0)
            b.x1 *= 1e9;
        if (round % 11 == 0)
            b.y0 = -1e300;
        CHECK(rect_is_same(clip, round % 4 != 0, b));
    }

    // Ends at every position around the boundary between two bands.
    for (int i = -300; i <= 300; i++) {
        const struct pixel_box tall = {0, 0, 20, 40};
        const double y = (double)RASTER_BAND_ROWS + i / 256.0;
        CHECK(rect_is_same(tall, true, (struct box){2.25, 0.5, 7.5, y}) &&
              rect_is_same(tall, true, (struct box){2.25, y, 7.5, 2 * RASTER_BAND_ROWS + 0.5}));
    }

    // Infinite sides reach the clip; NaN draws nothing; a side of no width draws nothing.
    static const struct pixel_box clip = {-3, 2, 30, 20};
    static struct canvas c, d;
    for (int antialias = 0; antialias < 2; antialias++) {
        canvas_init(&c, clip);
        raster_rect((struct box){-INFINITY, 5.25, INFINITY, INFINITY}, clip, antialias != 0,
                    canvas_span, &c);
        canvas_init(&d, clip);
        raster_rect((struct box){-3, 5.25, 30, 20}, clip, antialias != 0, canvas_span, &d);
        CHECK(memcmp(c.bytes, d.bytes, sizeof c.bytes) == 0);
        CHECK(pixel(&c, -3, 19) == 255 && pixel(&c, 29, 19) == 255 && pixel(&c, 0, 4) == 0);
        CHECK(pixel(&c, 0, 5) == (antialias != 0 ? 191 : 255)); // 0.75 * 255 = 191.25
        for (int i = 0; i < 4; i++) {
            double v[4] = {1, 3, 10, 10};
            v[i] = NAN;
            canvas_init(&c, clip);
            raster_rect((struct box){v[0], v[1], v[2], v[3]}, clip, antialias != 0, canvas_span,
                        &c);
            CHECK(c.spans == 0);
        }
        canvas_init(&c, clip);
        raster_rect((struct box){4, 3, 4, 10}, clip, antialias != 0, canvas_span, &c);
        raster_rect((struct box){INFINITY, 3, INFINITY, 10}, clip, antialias != 0, canvas_span, &c);
        raster_rect((struct box){40, 3, 50, 10}, clip, antialias != 0, canvas_span, &c);
        raster_rect((struct box){4, 3, 10, 10}, (struct pixel_box){5, 5, 5, 9}, antialias != 0,
                    canvas_span, &c);
        CHECK(c.spans == 0);
    }
}

// ---- what macOS stored ----

static int hex_digit(char c)
{
    return c <= '9' ? c - '0' : c - 'a' + 10;
}

static int hex_byte(const char *text, size_t at)
{
    return hex_digit(text[2 * at]) * 16 + hex_digit(text[2 * at + 1]);
}

static uint8_t one_pixel(struct box b, int32_t x, int32_t y)
{
    static struct canvas c;
    const struct pixel_box clip = {0, 0, 8, 8};
    canvas_init(&c, clip);
    raster_rect(b, clip, true, canvas_span, &c);
    return pixel(&c, x, y);
}

// The rectangles of sweep-x, sweep-y, sweep-fine and sweep-width, y down as in memory.
static void test_measured_rects(void)
{
    for (int k = 0; k <= 256; k++) {
        const double at = k / 256.0;
        const size_t n = 2 * (size_t)k;
        const struct box x = {2 + at, 1, 5 + at, 2}, y = {1, 4 - at, 2, 7 - at};
        CHECK(one_pixel(x, 2, 1) == hex_byte(measured_sweep_x, n));
        CHECK(one_pixel(x, 5, 1) == hex_byte(measured_sweep_x, n + 1));
        CHECK(one_pixel(y, 1, 6) == hex_byte(measured_sweep_y, n));
        CHECK(one_pixel(y, 1, 3) == hex_byte(measured_sweep_y, n + 1));
    }
    static const char *const fine[3] = {measured_fine_half, measured_fine_quarter,
                                        measured_fine_one255th};
    static const double base[3] = {0.5, 0.25, 1.0 / 255.0};
    for (int i = 0; i < 3; i++)
        for (int j = -16; j <= 16; j++) {
            const double at = base[i] + j / 4096.0;
            const struct box b = {2 + at, 1, 2 + at + 3, 2};
            CHECK(one_pixel(b, 2, 1) == hex_byte(fine[i], 2 * (size_t)(j + 16)));
            CHECK(one_pixel(b, 5, 1) == hex_byte(fine[i], 2 * (size_t)(j + 16) + 1));
        }
    for (int k = 0; k <= 128; k++)
        for (int column = 0; column < 3; column++)
            CHECK(one_pixel((struct box){2.25, 1, 2.25 + k / 64.0, 2}, 2 + column, 1) ==
                  hex_byte(measured_width, 3 * (size_t)k + (size_t)column));
    for (int k = 0; k <= 16; k++)
        for (int j = 0; j <= 16; j++)
            CHECK(one_pixel((struct box){2, 2 - j / 16.0, 2 + k / 16.0, 2}, 2, 1) ==
                  hex_byte(measured_corner, 17 * (size_t)k + (size_t)j));
}

static void send_rect_path(double x, double y, double w, double h, bool reversed)
{
    const struct point there[4] = {{x, y}, {x + w, y}, {x + w, y + h}, {x, y + h}};
    const struct point back[4] = {there[0], there[3], there[2], there[1]};
    send(reversed ? back : there, 4);
}

static void test_measured_overlap(void)
{
    static const struct pixel_box box = {0, 0, 8, 3};
    static struct canvas c;
    for (int i = 0; i < 5; i++)
        for (int rule = 0; rule < 2; rule++) {
            REQUIRE(raster_begin(raster, box, true));
            send_rect_path(2, 1, i == 4 ? 0.3 : 0.5, 1, false);
            if (i == 1 || i == 2)
                send_rect_path(2, 1, 0.5, 1, i == 2);
            if (i == 3)
                send_rect_path(2.5, 1, 0.5, 1, false);
            if (i == 4)
                send_rect_path(2.3, 1, 0.7, 1, false);
            sweep(&c, box, rule == 0 ? FILL_WINDING : FILL_EVEN_ODD);
            CHECK(pixel(&c, 2, 1) == measured_overlap[i].bytes[rule]);
        }
    REQUIRE(raster_begin(raster, box, true));
    for (int i = 0; i < 64; i++)
        send_rect_path(2 + i / 64.0, 1, 1 / 64.0, 1, false);
    sweep(&c, box, FILL_WINDING);
    CHECK(pixel(&c, 2, 1) == measured_columns);
}

// Rows in which some of our bytes are not those of macOS. We store the exact area; macOS is off
// by one there, by a rule that is not known. Each row must differ in exactly `count` pixels and
// by `most` at the largest, so an entry that is no longer true fails too.
static const struct known_difference {
    const char *check, *name;
    int row, count, most;
} known_differences[] = {
    {"diagonal", "fractional-counterclockwise", 4, 1, 1},
    {"diagonal", "fractional-counterclockwise", 6, 2, 1},
    {"diagonal", "fractional-clockwise", 4, 1, 1},
    {"diagonal", "fractional-clockwise", 6, 2, 1},
    {"rule", "star-winding", 2, 2, 1},
    {"rule", "star-winding", 3, 2, 1},
    {"rule", "star-winding", 4, 2, 1},
    {"rule", "star-winding", 6, 2, 1},
    {"rule", "star-winding", 7, 2, 1},
    {"rule", "star-winding", 8, 2, 1},
    {"rule", "star-winding", 9, 2, 1},
    {"rule", "star-winding", 10, 2, 1},
    {"rule", "star-winding", 12, 2, 1},
    {"rule", "star-winding", 13, 1, 1},
    {"rule", "star-winding", 14, 2, 1},
    {"rule", "star-winding", 15, 2, 1},
    {"rule", "star-winding", 17, 2, 1},
    {"rule", "star-even-odd", 2, 2, 1},
    {"rule", "star-even-odd", 3, 2, 1},
    {"rule", "star-even-odd", 4, 2, 1},
    {"rule", "star-even-odd", 6, 2, 1},
    {"rule", "star-even-odd", 7, 2, 1},
    {"rule", "star-even-odd", 8, 1, 1},
    {"rule", "star-even-odd", 9, 4, 1},
    {"rule", "star-even-odd", 10, 2, 1},
    {"rule", "star-even-odd", 12, 4, 1},
    {"rule", "star-even-odd", 14, 2, 1},
    {"rule", "star-even-odd", 15, 2, 1},
    {"rule", "star-even-odd", 17, 2, 1},
    {"ctm", "unit-rect-centre-6,6-rotate-pi/4", 6, 1, 1},
};

static void measured_case(const struct measured_shape *m, struct canvas *c)
{
    static const struct point lower[3] = {{0, 0}, {8, 0}, {0, 8}};
    static const struct point right[3] = {{0, 0}, {8, 0}, {8, 8}};
    static const struct point sliver[3] = {{0, 0}, {8, 7.5}, {8, 8}};
    static const struct point one_way[3] = {{0.3, 0.7}, {7.6, 1.9}, {3.2, 7.4}};
    static const struct point other_way[3] = {{0.3, 0.7}, {3.2, 7.4}, {7.6, 1.9}};
    static const struct point upright[3] = {{3, 3}, {9, 3}, {6, 9}};
    const struct {
        const char *name;
        const struct point *p;
    } triangles[] = {{"lower-left", lower},
                     {"lower-right", right},
                     {"sliver", sliver},
                     {"fractional-counterclockwise", one_way},
                     {"fractional-clockwise", other_way},
                     {"fill", upright},
                     {"eo-fill", upright},
                     {"triangle-lower-left", lower},
                     {"triangle-fractional", one_way}};
    const int side = (int)strlen(m->rows[0]) / 2;
    const struct pixel_box box = {0, 0, side, side};
    const enum fill_rule rule =
        strncmp(m->name, "eo-", 3) == 0 || strstr(m->name, "even-odd") != NULL ? FILL_EVEN_ODD
                                                                               : FILL_WINDING;
    struct point p[5];
    int count = 0;
    canvas_init(c, box);
    REQUIRE(raster_begin(raster, box, strcmp(m->check, "aliased") != 0));
    for (size_t i = 0; i < sizeof triangles / sizeof triangles[0]; i++)
        if (strcmp(m->name, triangles[i].name) == 0)
            for (; count < 3; count++)
                p[count] = triangles[i].p[count];
    if (strncmp(m->name, "star", 4) == 0)
        for (; count < 5; count++) {
            const double angle = PI / 2 + count * 4 * PI / 5;
            p[count] = (struct point){12 + 10 * cos(angle), 12 + 10 * sin(angle)};
        }
    if (strstr(m->name, "rotate") != NULL) {
        const double half = strncmp(m->name, "unit", 4) == 0 ? 0.5 : 2;
        const double co = cos(PI / 4), si = sin(PI / 4);
        static const int corner[4][2] = {{-1, -1}, {1, -1}, {1, 1}, {-1, 1}};
        for (; count < 4; count++) {
            const double x = corner[count][0] * half, y = corner[count][1] * half;
            p[count] = (struct point){6 + co * x - si * y, 6 + si * x + co * y};
        }
    }
    if (count > 0) {
        for (int i = 0; i < count; i++)
            p[i].y = side - p[i].y; // the context's y axis points up
        send(p, count);
        sweep(c, box, rule);
    }
    else if (strncmp(m->name, "squares", 7) == 0) {
        send_rect_path(3, 3, 18, 18, false);
        send_rect_path(8, 8, 8, 8, strstr(m->name, "opposite") != NULL);
        sweep(c, box, rule);
    }
    else if (strstr(m->name, "scale") != NULL) {
        raster_rect((struct box){2.5, 7, 5, 9.5}, box, true, canvas_span, c);
    }
    else if (strstr(m->name, "translate") != NULL) {
        raster_rect((struct box){1.5, 9.5, 2.5, 10.5}, box, true, canvas_span, c);
    }
    else {
        REQUIRE(strncmp(m->name, "flip-rect", 9) == 0);
        raster_rect((struct box){1, 1, 4, 3}, box, true, canvas_span, c);
        raster_rect((struct box){6.25, 4.25, 7.25, 5.25}, box, true, canvas_span, c);
    }
}

static void test_measured_shapes(void)
{
    static struct canvas c;
    const size_t listed = sizeof known_differences / sizeof known_differences[0];
    size_t met = 0;
    bool right = true;
    for (size_t i = 0; i < sizeof measured_shapes / sizeof measured_shapes[0]; i++) {
        const struct measured_shape *m = &measured_shapes[i];
        measured_case(m, &c);
        for (int row = 0; row < c.box.y1; row++) {
            int count = 0, most = 0, want_count = 0, want_most = 0;
            for (int32_t x = 0; x < c.box.x1; x++) {
                const int away = abs(pixel(&c, x, row) - hex_byte(m->rows[row], (size_t)x));
                count += away != 0;
                most = max32(most, away);
            }
            for (size_t k = 0; k < listed; k++) {
                const struct known_difference *d = &known_differences[k];
                if (d->row == row && strcmp(d->check, m->check) == 0 &&
                    strcmp(d->name, m->name) == 0) {
                    want_count = d->count;
                    want_most = d->most;
                    met++;
                }
            }
            checks++;
            if (count != want_count || most != want_most) {
                fprintf(stderr, "%s case=%s row=%d: %d bytes differ by up to %d, known %d, %d\n",
                        m->check, m->name, row, count, most, want_count, want_most);
                right = false;
            }
        }
    }
    CHECK(right);
    CHECK(met == listed);
}

// ---- how spans are cut ----

static void test_spans(void)
{
    static const struct pixel_box clip = {0, 0, 90, 12};
    static struct canvas c;
    // On pixel sides: one span a row without a mask, both ways.
    rect_lines(&c, clip, true, (struct box){3, 2, 83, 9});
    CHECK(c.spans == 7 && c.masks == 0);
    canvas_init(&c, clip);
    raster_rect((struct box){3, 2, 83, 9}, clip, true, canvas_span, &c);
    CHECK(c.spans == 7 && c.masks == 0);
    // Sides inside pixels: the inner part of a row is one solid span.
    rect_lines(&c, clip, true, (struct box){3.5, 2, 82.25, 9});
    CHECK(c.spans == 21);
    canvas_init(&c, clip);
    raster_rect((struct box){3.5, 2, 82.25, 9}, clip, true, canvas_span, &c);
    CHECK(c.spans == 21);
    // A small one is one mask a row.
    rect_lines(&c, clip, true, (struct box){3.5, 2, 9.25, 9});
    CHECK(c.spans == 7 && c.masks == 7);
    canvas_init(&c, clip);
    raster_rect((struct box){3.5, 2, 9.25, 9}, clip, true, canvas_span, &c);
    CHECK(c.spans == 7 && c.masks == 7);
    // Too thin for one step of a byte: nothing at all.
    rect_lines(&c, clip, true, (struct box){3, 2, 83, 2 + 1 / 1024.0});
    CHECK(c.spans == 0);

    // The sweep may be repeated, also with the other rule.
    const struct point p[8] = {{2, 1}, {60, 1}, {60, 10}, {2, 10},
                               {2, 1}, {60, 1}, {60, 10}, {2, 10}};
    draw(&c, clip, true, FILL_WINDING, p, 8);
    CHECK(c.spans == 9 && pixel(&c, 30, 5) == 255);
    canvas_init(&c, clip);
    CHECK(raster_sweep(raster, FILL_EVEN_ODD, canvas_span, &c) && c.spans == 0);
    canvas_init(&c, clip);
    CHECK(raster_sweep(raster, FILL_WINDING, canvas_span, &c) && c.spans == 9);
}

// ---- shared edges, clip boxes, whole-pixel moves ----

static struct point outside_point(int side, double far)
{
    const double along = anywhere(-far, far);
    switch (side) {
    case 0:
        return (struct point){-far, along};
    case 1:
        return (struct point){along, -far};
    case 2:
        return (struct point){far, along};
    default:
        return (struct point){along, far};
    }
}

// A line cuts the whole plane, seen as a square of 2 * far, in two. Each half is drawn by
// itself, and the shared edge runs the other way in the second. Together they cover each pixel: the
// bytes add up to 255, or to 256 where the line cuts off a whole number of 256ths. Without
// anti-aliasing the pixels that the line passes belong to both.
static void test_shared_edge(void)
{
    static const struct pixel_box box = {0, 0, 40, 30};
    static const double sizes[6] = {64, 1000, 4e6, 3e7, 1e15, 1e300};
    static struct canvas one, two;
    rng_state = 5;
    for (int round = 0; round < 600; round++) {
        const double far = sizes[round % 6];
        const struct point corners[4] = {{-far, -far}, {far, -far}, {far, far}, {-far, far}};
        const int from = between(0, 3), to = (from + between(1, 3)) % 4;
        struct point a = outside_point(from, far), b = outside_point(to, far);
        if (round % 2 == 0) // a line that surely passes the box
            b = (struct point){-a.x, -a.y};
        struct point p[8];
        // Corner i lies between side i and side i + 1, in the order of outside_point.
        int n = 0, m = 0;
        struct point q[8];
        const int end = round % 2 == 0 ? (from + 2) % 4 : to;
        p[n++] = a;
        for (int s = from; s != end; s = (s + 1) % 4)
            p[n++] = corners[s];
        p[n++] = b;
        q[m++] = b;
        for (int s = end; s != from; s = (s + 1) % 4)
            q[m++] = corners[s];
        q[m++] = a;
        for (int antialias = 0; antialias < 2; antialias++) {
            draw(&one, box, antialias != 0, FILL_WINDING, p, n);
            draw(&two, box, antialias != 0, FILL_WINDING, q, m);
            int wrong = 0;
            for (int32_t y = box.y0; y < box.y1; y++)
                for (int32_t x = box.x0; x < box.x1; x++) {
                    const int u = pixel(&one, x, y), v = pixel(&two, x, y);
                    if (antialias != 0)
                        wrong += u + v != 255 && !(u + v == 256 && u > 0 && v > 0);
                    else
                        wrong += u != 255 && v != 255;
                }
            CHECK(wrong == 0);
        }
    }
}

static double wild(void)
{
    static const double sizes[8] = {30, 30, 30, 200, 5000, 4194304, 1e8, 1e200};
    const double size = sizes[next_u32() % 8];
    return next_u32() % 4 == 0 ? on_grid(-30, 60) : anywhere(-size, size);
}

static void test_clip_box(void)
{
    static const struct pixel_box whole = {-20, -20, 70, 60};
    static struct canvas all, part;
    struct point p[10];
    rng_state = 6;
    for (int round = 0; round < 1500; round++) {
        const int count = between(3, 10);
        for (int i = 0; i < count; i++)
            p[i] = (struct point){wild(), wild()};
        const bool antialias = round % 4 != 0;
        const enum fill_rule rule = (round & 1) != 0 ? FILL_WINDING : FILL_EVEN_ODD;
        draw(&all, whole, antialias, rule, p, count);
        struct pixel_box box = {between(-20, 69), between(-20, 59), 0, 0};
        box.x1 = between(box.x0 + 1, 70);
        box.y1 = between(box.y0 + 1, 60);
        draw(&part, box, antialias, rule, p, count);
        int wrong = 0;
        for (int32_t y = box.y0; y < box.y1; y++)
            for (int32_t x = box.x0; x < box.x1; x++)
                wrong += pixel(&all, x, y) != pixel(&part, x, y);
        CHECK(wrong == 0);
    }

    // So many lines that what is spent on a row reaches its limit: still the same for every cut
    // of the box by rows, and for another left side.
    for (int round = 0; round < 6; round++) {
        static struct point many[3000];
        const int count = round % 2 == 0 ? 300 : 3000;
        for (int i = 0; i < count; i++)
            many[i] =
                (struct point){anywhere(-40, 90), round < 3 ? anywhere(20, 24) : anywhere(-25, 65)};
        draw(&all, whole, round % 3 != 0, FILL_EVEN_ODD, many, count);
        int wrong = 0;
        for (int32_t y = whole.y0; y < whole.y1;) {
            const struct pixel_box box = {between(-20, 60), y, 70, min32(60, y + between(1, 30))};
            draw(&part, box, round % 3 != 0, FILL_EVEN_ODD, many, count);
            for (; y < box.y1; y++)
                for (int32_t x = box.x0; x < box.x1; x++)
                    wrong += pixel(&all, x, y) != pixel(&part, x, y);
        }
        CHECK(wrong == 0);
    }

    // Moved by whole pixels, a shape looks the same.
    for (int round = 0; round < 300; round++) {
        static const int32_t moves[4] = {-17, 1000, -900000, RASTER_MAX_SIZE - 90};
        const int count = between(3, 10);
        const int32_t dx = moves[round % 4], dy = moves[round / 4 % 4];
        for (int i = 0; i < count; i++)
            p[i] = (struct point){on_grid(-40, 130), on_grid(-40, 130)};
        draw(&all, (struct pixel_box){0, 0, 90, 90}, round % 3 != 0, FILL_WINDING, p, count);
        for (int i = 0; i < count; i++)
            p[i] = (struct point){p[i].x + dx, p[i].y + dy};
        draw(&part, (struct pixel_box){dx, dy, dx + 90, dy + 90}, round % 3 != 0, FILL_WINDING, p,
             count);
        CHECK(memcmp(all.bytes, part.bytes, sizeof all.bytes) == 0);
    }
}

// ---- without anti-aliasing ----

__extension__ typedef __int128 wide_int;
__extension__ typedef unsigned __int128 unsigned_wide_int;

// A pixel is painted when any of its area is inside.
static void test_aliased(void)
{
    static const struct pixel_box box = {0, 0, 24, 20};
    static struct canvas c;
    rng_state = 7;
    for (int round = 0; round < 2000; round++) {
        struct point p[10];
        const int count = between(3, 10);
        // Coarse steps put corners and lines on pixel sides and corners.
        const int32_t step = round % 4 == 0 ? 1 : round % 4 == 1 ? 64 : 256;
        for (int i = 0; i < count; i++)
            p[i] = (struct point){between(-2 * 256 / step, 26 * 256 / step) * step / 256.0,
                                  between(-2 * 256 / step, 22 * 256 / step) * step / 256.0};
        const enum fill_rule rule = (round & 8) != 0 ? FILL_WINDING : FILL_EVEN_ODD;
        draw(&c, box, false, rule, p, count);
        reference_polygon(p, count);
        CHECK(differing_from_reference(&c, rule, false, line_error) == 0);
    }
    // The rule in one picture.
    canvas_init(&c, box);
    raster_rect((struct box){2.5, 3.5, 6.5, 5.5}, box, false, canvas_span, &c);
    CHECK(pixel(&c, 2, 3) == 255 && pixel(&c, 6, 5) == 255);
    CHECK(pixel(&c, 1, 3) == 0 && pixel(&c, 7, 3) == 0);
    CHECK(pixel(&c, 2, 2) == 0 && pixel(&c, 2, 6) == 0);
}

// ---- subpaths, numbers of every size ----

static void test_subpaths(void)
{
    static const struct pixel_box box = {0, 0, 40, 30};
    static struct canvas c, d;
    static const struct point square[4] = {{3, 3}, {20.5, 3}, {20.5, 20}, {3, 20}};
    draw(&d, box, true, FILL_WINDING, square, 4);

    // Open subpaths are closed, by the next move and by the sweep.
    for (int last = 0; last < 2; last++) {
        CHECK(raster_begin(raster, box, true));
        sink.move(sink.context, square[0]);
        for (int i = 1; i < 4; i++)
            sink.line(sink.context, square[i]);
        if (last == 0)
            sink.move(sink.context, (struct point){1, 1});
        canvas_init(&c, box);
        CHECK(raster_sweep(raster, FILL_WINDING, canvas_span, &c));
        CHECK(memcmp(c.bytes, d.bytes, sizeof c.bytes) == 0);
    }

    // A subpath with a number that is not finite goes as a whole, wherever that number is, and
    // the others stay.
    static const double bad[3] = {NAN, INFINITY, -INFINITY};
    for (int which = 0; which < 3; which++)
        for (int at = 0; at < 4; at++)
            for (int axis = 0; axis < 2; axis++) {
                struct point other[4] = {{1, 1}, {39, 2}, {30, 28}, {2, 25}};
                if (axis == 0)
                    other[at].x = bad[which];
                else
                    other[at].y = bad[which];
                CHECK(raster_begin(raster, box, true));
                send(other, 4);
                send(square, 4);
                send(other, 4);
                canvas_init(&c, box);
                CHECK(raster_sweep(raster, FILL_WINDING, canvas_span, &c));
                CHECK(memcmp(c.bytes, d.bytes, sizeof c.bytes) == 0);
            }

    // After a close the next line starts where the closed subpath did.
    const struct point twice[7] = {{3, 3}, {20, 3}, {20, 20}, {3, 3}, {3, 20}, {10, 28}, {3, 3}};
    draw(&d, box, true, FILL_WINDING, twice, 7);
    CHECK(raster_begin(raster, box, true));
    send(twice, 3);
    sink.line(sink.context, twice[4]);
    sink.line(sink.context, twice[5]);
    canvas_init(&c, box);
    CHECK(raster_sweep(raster, FILL_WINDING, canvas_span, &c));
    CHECK(memcmp(c.bytes, d.bytes, sizeof c.bytes) == 0);

    // Lines without a move, nothing at all, and a box that is too large draw nothing.
    CHECK(raster_begin(raster, box, true));
    CHECK(sink.line(sink.context, (struct point){20, 20}) && sink.close(sink.context));
    CHECK(sink.line(sink.context, (struct point){2, 20}) && sink.cubic == NULL);
    canvas_init(&c, box);
    CHECK(raster_sweep(raster, FILL_WINDING, canvas_span, &c) && c.spans == 0);
    CHECK(raster_begin(raster, box, true));
    CHECK(raster_sweep(raster, FILL_WINDING, canvas_span, &c) && c.spans == 0);
    CHECK(!raster_begin(raster, (struct pixel_box){0, 0, RASTER_MAX_SIZE + 1, 1}, true));
    CHECK(!raster_begin(raster, (struct pixel_box){0, -RASTER_MAX_SIZE - 1, 1, 1}, true));
    send(square, 4);
    CHECK(raster_sweep(raster, FILL_WINDING, canvas_span, &c) && c.spans == 0);
    CHECK(raster_begin(raster, (struct pixel_box){5, 5, 5, 9}, true));
    send(square, 4);
    CHECK(raster_sweep(raster, FILL_WINDING, canvas_span, &c) && c.spans == 0);
}

// The same for one simple polygon of any size, whose area in a pixel is cut out directly.
static int differing_from_signed_area(const struct canvas *c, const struct point *p, int count,
                                      double slack)
{
    int wrong = 0;
    for (int32_t y = c->box.y0; y < c->box.y1; y++)
        for (int32_t x = c->box.x0; x < c->box.x1; x++) {
            const double a = fabs(signed_area(p, count, x, y));
            const int got = pixel(c, x, y);
            wrong += got < shape_byte(fmax(0, a - slack)) || got > shape_byte(a + slack);
        }
    return wrong;
}

static void test_far(void)
{
    static const struct pixel_box box = {-20, -15, 20, 15};
    static struct canvas c, d;
    // The half plane right of the line y = x, drawn by triangles of every size.
    const struct point small[3] = {{-1000, -1000}, {1000, -1000}, {1000, 1000}};
    draw(&d, box, true, FILL_WINDING, small, 3);
    CHECK(pixel(&d, 5, 5) == 128 && pixel(&d, 6, 5) == 255 && pixel(&d, 5, 6) == 0);
    for (double far = 1e4; far < 1e308; far *= 1e4) {
        const struct point p[3] = {{-far, -far}, {far, -far}, {far, far}};
        draw(&c, box, true, FILL_WINDING, p, 3);
        CHECK(memcmp(c.bytes, d.bytes, sizeof c.bytes) == 0);
    }
    // A box that reaches as far as numbers do.
    const double most = 1.7976931348623157e308;
    const struct point p[4] = {{3.5, -most}, {most, -most}, {most, most}, {3.5, most}};
    draw(&c, box, true, FILL_WINDING, p, 4);
    CHECK(pixel(&c, 2, 0) == 0 && pixel(&c, 3, -15) == 127 && pixel(&c, 19, 14) == 255);

    // Long edges through the box against the exact area. Beyond 2^22 the cut points are rounded
    // too, which moves the edge by up to half a grid step more.
    rng_state = 8;
    for (int round = 0; round < 400; round++) {
        const double size = round % 4 == 0   ? 1e5
                            : round % 4 == 1 ? 4e6
                            : round % 4 == 2 ? 1e7
                                             : 1e9;
        struct point q[3] = {{anywhere(-18, 18), anywhere(-13, 13)},
                             {anywhere(-size, size), anywhere(-size, size)},
                             {anywhere(-size, size), anywhere(-size, size)}};
        draw(&c, box, true, FILL_WINDING, q, 3);
        CHECK(differing_from_signed_area(&c, q, 3, line_error * (size < 4194304 ? 2 : 4)) == 0);
    }
}

// Lines whose ends are both far away and that pass near the origin. The ends are whole numbers,
// so the line near the origin is known exactly from integers; the polygon that it makes there is
// measured with the exact area.
static void test_far_lines(void)
{
    static const struct pixel_box box = {-20, -15, 20, 15};
    static struct canvas c;
    rng_state = 13;
    for (int round = 0; round < 400; round++) {
        const int bits = 24 + round % 37;
        const int64_t size = (int64_t)1 << bits;
        const int64_t up = -(size / 2 + (int64_t)(next_u32() / 4294967296.0 * (double)size / 2));
        const int64_t aside = (int64_t)(anywhere(-0.9, 0.9) * (double)-up);
        // Doubles, and the whole numbers that they are.
        const struct point a = {(double)aside, (double)up};
        const struct point b = {(double)(-aside + between(-20, 20)),
                                (double)(-up + between(-9, 9))};
        const wide_int ax = (int64_t)a.x, ay = (int64_t)a.y;
        const wide_int dx = (int64_t)b.x - ax, dy = (int64_t)b.y - ay;
        struct point near[4] = {{0, -100}, {0, 100}, {1000, 100}, {1000, -100}};
        for (int i = 0; i < 2; i++) {
            // Below 2^127. Without a sign, as the check of a signed product needs a function that
            // not every clang has a library for.
            const unsigned_wide_int up_to = (unsigned_wide_int)((wide_int)near[i].y - ay);
            const wide_int n = (wide_int)(up_to * (unsigned_wide_int)dx);
            near[i].x = (double)(ax + n / dy) + (double)(n % dy) / (double)dy;
        }
        const struct point p[4] = {a, b, {4e18, b.y}, {4e18, a.y}};
        draw(&c, box, true, FILL_WINDING, p, 4);
        CHECK(differing_from_signed_area(&c, near, 4, line_error * 4) == 0);
    }
}

// More edges in one row than 32-bit sums can hold.
static void test_many(void)
{
    static const struct pixel_box box = {0, 0, 40, 30};
    static const struct point square[4] = {{3, 3}, {20.5, 3}, {20.5, 20}, {3, 20}};
    static struct canvas c, d;
    static const int counts[5] = {8192, 16384, 32768, 49153, 65536};
    // The square once, with a point too many to be a lone rectangle.
    const struct point five[5] = {square[0], {10, 3}, square[1], square[2], square[3]};
    draw(&d, box, true, FILL_WINDING, five, 5);
    CHECK(pixel(&d, 20, 10) == 128);
    for (int i = 0; i < 5; i++)
        for (int antialias = 0; antialias < 2; antialias++) {
            CHECK(raster_begin(raster, box, antialias != 0));
            for (int k = 0; k < counts[i]; k++)
                send(square, 4);
            canvas_init(&c, box);
            CHECK(raster_sweep(raster, FILL_WINDING, canvas_span, &c));
            // At x = 20 half a pixel, thousands of times over, is half a pixel.
            CHECK(pixel(&c, 20, 10) == (antialias != 0 ? 128 : 255));
            CHECK(pixel(&c, 3, 3) == 255 && pixel(&c, 19, 19) == 255 && pixel(&c, 21, 10) == 0);
            CHECK(pixel(&c, 2, 10) == 0 && pixel(&c, 10, 20) == 0 && pixel(&c, 10, 2) == 0);
            canvas_init(&c, box);
            CHECK(raster_sweep(raster, FILL_EVEN_ODD, canvas_span, &c));
            CHECK(pixel(&c, 10, 10) == ((counts[i] & 1) != 0 ? 255 : 0));
        }
    // The other sides are right of the box: 32768 edges, and a sum of 2^32 inside.
    const struct point wide[4] = {{3, 3}, {100, 3}, {100, 20}, {3, 20}};
    CHECK(raster_begin(raster, box, true));
    for (int k = 0; k < 32768; k++)
        send(wide, 4);
    canvas_init(&c, box);
    CHECK(raster_sweep(raster, FILL_WINDING, canvas_span, &c));
    CHECK(pixel(&c, 3, 3) == 255 && pixel(&c, 39, 19) == 255 && pixel(&c, 2, 10) == 0);

    // As many in the other sense leave the one that is over.
    CHECK(raster_begin(raster, box, true));
    for (int k = 0; k < 20001; k++)
        send(square, 4);
    const struct point back[4] = {square[3], square[2], square[1], square[0]};
    for (int k = 0; k < 20000; k++)
        send(back, 4);
    canvas_init(&c, box);
    CHECK(raster_sweep(raster, FILL_WINDING, canvas_span, &c));
    CHECK(memcmp(c.bytes, d.bytes, sizeof c.bytes) == 0);
}

// Pixels that so many edges pass that they are sampled. Whatever the clip leaves out, on any side,
// the bytes of the others stay.
static void test_hostile_clips(void)
{
    static const struct pixel_box box = {0, 0, 60, 40};
    static struct canvas all, part;
    static struct point p[600];
    rng_state = 15;
    for (int round = 0; round < 24; round++) {
        const int count = between(300, 600);
        const double cx = anywhere(20, 40), cy = anywhere(12, 28);
        for (int i = 0; i < count; i++) {
            const double turn = anywhere(0, 2 * PI);
            if (round % 3 == 0) // all through one place
                p[i] = (struct point){cx + (i % 2 == 0 ? 60 : -60) * cos(turn) + anywhere(0, 1),
                                      cy + (i % 2 == 0 ? 60 : -60) * sin(turn) + anywhere(0, 1)};
            else if (round % 3 == 1) // all in a few pixels
                p[i] = (struct point){cx + anywhere(-3, 3), cy + anywhere(-2, 2)};
            else // nearly level, from side to side
                p[i] = (struct point){i % 2 == 0 ? -9 : 99, cy + anywhere(-1, 1)};
        }
        const enum fill_rule rule = (enum fill_rule)((round >> 1) & 1);
        const bool antialias = round % 8 != 7;
        draw(&all, box, antialias, rule, p, count);
        int wrong = 0;
        for (int i = 0; i < 40; i++) {
            struct pixel_box clip = {between(0, 50), between(0, 30), 0, 0};
            clip.x1 = i % 4 == 0 ? clip.x0 + 1 : between(clip.x0 + 1, 60);
            clip.y1 = i % 3 == 0 ? clip.y0 + 1 : between(clip.y0 + 1, 40);
            if (i % 4 == 1) // around the crowded place
                clip = (struct pixel_box){(int32_t)cx - i % 3, (int32_t)cy, (int32_t)cx + 1,
                                          (int32_t)cy + 1 + i % 2};
            draw(&part, clip, antialias, rule, p, count);
            for (int32_t y = clip.y0; y < clip.y1; y++)
                for (int32_t x = clip.x0; x < clip.x1; x++)
                    wrong += pixel(&all, x, y) != pixel(&part, x, y);
        }
        CHECK(wrong == 0);
    }
}

// Many edges in the rows, as many in each cell as there are to have all cells of a row sampled.
// Some clips leave most of the edges beside them, and a path that goes out of the clip and comes
// back must have the same chains as the whole.
static void test_crowded_rows(void)
{
    static const struct pixel_box box = {0, 0, 90, 12};
    static struct canvas all, part;
    static struct point p[2400];
    rng_state = 16;
    for (int round = 0; round < 6; round++) {
        // Just below and just above the limit, and far above it in some rows only.
        const int count = round < 2 ? ROW_EDGES - 1 + 2 * round : 2400;
        for (int i = 0; i < count; i++) {
            const double y = i % 2 == 0 ? -1 : round < 4 ? 13 : between(1, 12);
            p[i] = (struct point){anywhere(-3, 93), y};
        }
        REQUIRE(raster_begin(raster, box, true));
        send(p, count);
        const enum fill_rule rule = (enum fill_rule)(round & 1);
        sweep(&all, box, rule);
        int wrong = 0;
        for (int i = 0; i < 16; i++) {
            struct pixel_box clip = {between(0, 80), between(0, 9), 0, 0};
            clip.x1 = between(clip.x0 + 1, i % 2 == 0 ? clip.x0 + 2 : 90);
            clip.y1 = between(clip.y0 + 1, 12);
            draw(&part, clip, true, rule, p, count);
            for (int32_t y = clip.y0; y < clip.y1; y++)
                for (int32_t x = clip.x0; x < clip.x1; x++)
                    wrong += pixel(&all, x, y) != pixel(&part, x, y);
        }
        CHECK(wrong == 0);
    }
}

static void no_spans(void *context, const struct span *span)
{
    (void)context;
    (void)span;
}

static double sweep_seconds(void)
{
    double best = 0;
    for (int i = 0; i < 3; i++) {
        const clock_t start = clock();
        REQUIRE(raster_sweep(raster, FILL_EVEN_ODD, no_spans, NULL));
        const double seconds = (double)(clock() - start) / CLOCKS_PER_SEC;
        best = i == 0 || seconds < best ? seconds : best;
    }
    return best;
}

// Shapes that have edges of several chains in nearly every pixel. The same edges as one chain are
// only added up, in the same run, and that is what the time is measured by. It is 1.5 to 5 times
// as long with the limits for a cell and a row, and 14 to 50 times without either of them.
static void test_hostile_time(void)
{
    enum { LINES = 10000, LEVEL = 100, MOST = 12 };
    for (int which = 0; which < 2; which++) {
        const struct pixel_box box = {0, 0, which == 0 ? 1000 : 50000, which == 0 ? 30 : 1};
        rng_state = 17;
        REQUIRE(raster_begin(raster, box, true));
        for (int i = 0; i < (which == 0 ? LINES : LEVEL); i++) {
            const struct point p =
                which == 0 ? (struct point){anywhere(0, 1000), i % 2 == 0 ? -500 : 500}
                           : (struct point){i % 2 == 0 ? 0 : 50000, anywhere(0.01, 0.99)};
            REQUIRE(i == 0 ? sink.move(sink.context, p) : sink.line(sink.context, p));
        }
        const double hostile = sweep_seconds();
        for (size_t i = 0; i < raster->edge_count; i++)
            raster->edges[i].x_chain = raster->edges[i].y_chain = 1;
        const double plain = sweep_seconds();
        CHECK(hostile < (double)MOST * plain);
        if (getenv("RASTER_TIMES") != NULL)
            printf("hostile shape %d: %.1f ms, added up only %.1f ms\n", which, hostile * 1e3,
                   plain * 1e3);
    }
}

// ---- the two forms of the running sum ----

static void test_kernel(void)
{
    static uint32_t a[256], b[256];
    static uint8_t x[256], y[256];
    static const uint32_t edge[12] = {0,        1,         FULL / 2 - 1, FULL / 2,     FULL / 2 + 1,
                                      FULL - 1, FULL,      FULL + 1,     2 * FULL - 1, 2 * FULL,
                                      3 * FULL, 0x7fffffff};
    rng_state = 9;
    for (int round = 0; round < 4000; round++) {
        const size_t groups = (size_t)between(0, 64);
        uint32_t first = edge[next_u32() % 12], sum = first;
        for (size_t i = 0; i < groups * 4; i++) {
            // Chosen by the sum they lead to, so that the boundary values come often.
            uint32_t want = edge[next_u32() % 12];
            if (round % 3 == 0)
                want = next_u32() >> 1;
            if ((next_u32() & 1) != 0)
                want = 0u - want;
            a[i] = b[i] = want - sum;
            sum = want;
        }
        uint32_t sum_a = first, sum_b = first;
        accumulate_scalar(a, groups, &sum_a, x);
        accumulate_simd(b, groups, &sum_b, y);
        CHECK(sum_a == sum_b && memcmp(x, y, groups * 4) == 0);
        uint32_t left = 0;
        for (size_t i = 0; i < groups * 4; i++)
            left |= a[i] | b[i];
        CHECK(left == 0);
    }
    // The definition itself, around every step of a byte.
    int wrong = 0;
    for (uint32_t k = 0; k <= 512; k++)
        for (uint32_t d = 0; d < 3; d++) {
            const uint32_t v = k * (FULL / 256) + d - (k > 0);
            wrong += coverage_of(v) != shape_byte(v / (double)FULL);
            wrong += coverage_of(0u - v) != coverage_of(v);
        }
    CHECK(wrong == 0);
}

// ---- memory ----

static void random_shape(struct pixel_box box, int lines)
{
    for (int i = 0; i < lines; i++) {
        const struct point p = {anywhere(box.x0 - 5, box.x1 + 5), anywhere(box.y0 - 5, box.y1 + 5)};
        // A failed line is found again at the sweep.
        if (i == 0)
            (void)sink.move(sink.context, p);
        else
            (void)sink.line(sink.context, p);
    }
}

static void count_only(void *context, const struct span *span)
{
    *(unsigned long *)context += (unsigned long)span->length;
}

static void test_memory(void)
{
    static const struct pixel_box box = {0, 0, 90, 80};
    unsigned long sent = 0;
    rng_state = 10;
    CHECK(raster_begin(raster, box, true));
    random_shape(box, 600);
    CHECK(raster_sweep(raster, FILL_WINDING, count_only, &sent));
    // The list that only a convex loop needs.
    CHECK(raster_begin(raster, box, true));
    CHECK(sink.move(sink.context, (struct point){1, 1}));
    for (int i = 1; i < 40; i++)
        CHECK(sink.line(sink.context, (struct point){1 + i, 1 + i * i / 40.0}));
    CHECK(raster_sweep(raster, FILL_WINDING, count_only, &sent));
    const unsigned long warm = alloc_calls;
    for (int round = 0; round < 200; round++) {
        CHECK(raster_begin(raster, box, round % 2 == 0));
        random_shape(box, between(3, 300));
        CHECK(raster_sweep(raster, FILL_WINDING, count_only, &sent));
        raster_rect((struct box){1.5, 2.5, 70, 60}, box, true, count_only, &sent);
    }
    CHECK(alloc_calls == warm);

    // Every allocation in turn fails, and all after it. Then the object still works.
    struct raster *const shared = raster;
    static struct canvas good, c;
    for (int many = 0; many < 2; many++) {
        bool worked = false;
        int failures = 0;
        for (unsigned long n = 2; !worked; n++) {
            alloc_calls = 0;
            alloc_fail_at = n;
            raster = raster_create();
            REQUIRE(raster != NULL);
            sink = raster_sink(raster);
            rng_state = 11;
            REQUIRE(raster_begin(raster, box, true));
            random_shape(box, many == 0 ? 200 : 17000);
            canvas_init(&c, box);
            worked = raster_sweep(raster, FILL_WINDING, canvas_span, &c);
            REQUIRE(worked || c.spans == 0);
            failures += !worked;
            alloc_fail_at = 0;
            rng_state = 11;
            REQUIRE(raster_begin(raster, box, true));
            random_shape(box, many == 0 ? 200 : 17000);
            canvas_init(&good, box);
            REQUIRE(raster_sweep(raster, FILL_WINDING, canvas_span, &good) && good.spans > 0);
            REQUIRE(!worked || memcmp(good.bytes, c.bytes, sizeof c.bytes) == 0);
            raster_destroy(raster);
        }
        CHECK(failures >= 7); // the edges, and the six or seven working arrays
    }
    alloc_calls = 0;
    alloc_fail_at = 1;
    CHECK(raster_create() == NULL);
    alloc_fail_at = 0;
    raster_destroy(NULL);
    raster = shared;
    sink = raster_sink(raster);
}

// ---- the clip against one byte for each pixel ----

static uint8_t nearest_product(int a, int b)
{
    return (uint8_t)((2 * a * b + 255) / 510);
}

static void clip_fill(const struct clip *clip, struct canvas *c, struct pixel_box whole)
{
    static uint8_t scratch[SIDE];
    const struct pixel_box box = clip_box(clip);
    canvas_init(c, whole);
    for (int32_t y = box.y0; y < box.y1; y++) {
        const struct span row = {y, box.x0, box.x1 - box.x0, 255, NULL};
        clip_span(clip, &row, scratch, canvas_span, c);
    }
}

// The clip has exactly these bytes, the smallest box around them, and is a box when it is one.
static void clip_matches(const struct clip *clip, const struct canvas *want)
{
    static struct canvas got;
    clip_fill(clip, &got, want->box);
    CHECK(memcmp(got.bytes, want->bytes, sizeof got.bytes) == 0);
    struct pixel_box box = {INT32_MAX, INT32_MAX, INT32_MIN, INT32_MIN};
    bool full = true;
    for (int32_t y = want->box.y0; y < want->box.y1; y++)
        for (int32_t x = want->box.x0; x < want->box.x1; x++)
            if (pixel(want, x, y) != 0) {
                box.x0 = min32(box.x0, x);
                box.y0 = min32(box.y0, y);
                box.x1 = max32(box.x1, x + 1);
                box.y1 = y + 1;
            }
    for (int32_t y = box.y0; y < box.y1; y++)
        for (int32_t x = box.x0; x < box.x1; x++)
            full = full && pixel(want, x, y) == 255;
    const struct pixel_box has = clip_box(clip);
    if (pixel_box_is_empty(box))
        CHECK(pixel_box_is_empty(has));
    else
        CHECK(memcmp(&box, &has, sizeof box) == 0);
    CHECK(clip_is_box(clip) == full);
}

static const struct box everywhere = {-INFINITY, -INFINITY, INFINITY, INFINITY};

// What a rectangle leaves of another; without an area when that is nothing.
static struct box rect_left(struct box rect, struct box b, bool antialias)
{
    if (!antialias) {
        const struct pixel_box p = raster_rect_pixels(b);
        b = (struct box){p.x0, p.y0, p.x1, p.y1};
    }
    rect = (struct box){fmax(rect.x0, fmin(b.x0, b.x1)), fmax(rect.y0, fmin(b.y0, b.y1)),
                        fmin(rect.x1, fmax(b.x0, b.x1)), fmin(rect.y1, fmax(b.y0, b.y1))};
    return rect.x0 < rect.x1 && rect.y0 < rect.y1 ? rect : (struct box){0, 0, 0, 0};
}

static void test_clip(void)
{
    static const struct pixel_box whole = {-10, -7, 80, 40};
    static struct canvas want, shape;
    rng_state = 12;
    for (int round = 0; round < 250; round++) {
        struct clip *clip = clip_create(whole);
        REQUIRE(clip != NULL);
        canvas_init(&want, whole);
        memset(want.bytes, 0, sizeof want.bytes);
        for (int32_t y = whole.y0; y < whole.y1; y++)
            memset(want.bytes[y - whole.y0], 255, (size_t)(whole.x1 - whole.x0));
        // What the shapes leave, and the rectangle that the rectangles leave.
        static struct canvas shapes;
        struct box rect = {whole.x0, whole.y0, whole.x1, whole.y1};
        shapes = want;
        for (int step = 0; step < 4; step++) {
            const bool antialias = next_u32() % 4 != 0;
            bool is_rect = false;
            const int kind = between(0, 3);
            struct clip *next = NULL;
            canvas_init(&shape, whole);
            if (kind <= 1) {
                struct box b = {anywhere(-15, 30), anywhere(-12, 15), anywhere(20, 90),
                                anywhere(10, 45)};
                if (kind == 0)
                    b = (struct box){floor(b.x0), floor(b.y0), floor(b.x1), floor(b.y1)};
                next = clip_intersect_rect(clip, b, antialias);
                is_rect = true;
                rect = rect_left(rect, b, antialias);
            }
            else if (kind == 2) {
                struct point p[9];
                const int count = between(3, 9);
                for (int i = 0; i < count; i++)
                    p[i] = (struct point){anywhere(-25, 95), anywhere(-20, 55)};
                draw(&shape, whole, antialias, FILL_EVEN_ODD, p, count);
                REQUIRE(raster_begin(raster, clip_box(clip), antialias));
                send(p, count);
                next = clip_intersect_raster(clip, raster, FILL_EVEN_ODD, everywhere);
            }
            else {
                // The union on the grid, where the areas are exact in doubles.
                struct box boxes[12];
                const int count = between(0, 12);
                int whole_ones = 0;
                reference.count = 0;
                for (int i = 0; i < count; i++) {
                    const double x = on_grid(-15, 70), y = on_grid(-10, 35);
                    boxes[i] = (struct box){x, y, x + on_grid(-25, 25), y + on_grid(-20, 20)};
                    const struct box b = {
                        fmin(boxes[i].x0, boxes[i].x1), fmin(boxes[i].y0, boxes[i].y1),
                        fmax(boxes[i].x0, boxes[i].x1), fmax(boxes[i].y0, boxes[i].y1)};
                    if (b.x0 == b.x1 || b.y0 == b.y1)
                        continue;
                    whole_ones++;
                    reference_add(
                        (const struct point[4]){
                            {b.x0, b.y0}, {b.x1, b.y0}, {b.x1, b.y1}, {b.x0, b.y1}},
                        4);
                }
                reference_finish();
                for (int32_t py = whole.y0; py < whole.y1; py++) {
                    double area[SIDE];
                    reference_row(py, whole.x0, whole.x1 - whole.x0, FILL_WINDING, area);
                    for (int32_t k = 0; k < whole.x1 - whole.x0; k++)
                        shape.bytes[py - whole.y0][k] =
                            (uint8_t)(!antialias        ? (area[k] > 0 ? 255 : 0)
                                      : whole_ones == 1 ? rect_byte(area[k])
                                                        : shape_byte(area[k]));
                }
                next = clip_intersect_rects(clip, boxes, (size_t)count, antialias);
                if (count == 1) {
                    is_rect = true;
                    rect = rect_left(rect, boxes[0], antialias);
                }
            }
            REQUIRE(next != NULL);
            clip_release(clip);
            clip = next;
            for (int py = 0; py < SIDE && !is_rect; py++)
                for (int px = 0; px < SIDE; px++)
                    shapes.bytes[py][px] =
                        nearest_product(shapes.bytes[py][px], shape.bytes[py][px]);
            canvas_init(&shape, whole);
            if (rect.x0 < rect.x1 && rect.y0 < rect.y1)
                raster_rect(rect, whole, true, canvas_span, &shape);
            for (int py = 0; py < SIDE; py++)
                for (int px = 0; px < SIDE; px++)
                    want.bytes[py][px] = nearest_product(shapes.bytes[py][px], shape.bytes[py][px]);
            clip_matches(clip, &want);

            // Spans of every kind through it.
            const struct pixel_box box = clip_box(clip);
            int wrong = 0;
            for (int i = 0; i < 20 && !pixel_box_is_empty(box); i++) {
                static struct canvas out;
                uint8_t mask[SIDE], scratch[SIDE], before[SIDE];
                struct span s = {between(box.y0, box.y1 - 1), between(box.x0, box.x1 - 1), 0,
                                 (uint8_t)between(1, 255), NULL};
                s.length = between(1, box.x1 - s.x);
                for (int k = 0; k < SIDE; k++)
                    mask[k] = (uint8_t)between(0, 255);
                memcpy(before, mask, sizeof mask);
                if (i % 2 == 0) {
                    s.mask = mask;
                    s.coverage = 255;
                }
                canvas_init(&out, whole);
                clip_span(clip, &s, scratch, canvas_span, &out);
                for (int32_t x = whole.x0; x < whole.x1; x++) {
                    int value = 0;
                    if (x >= s.x && x < s.x + s.length)
                        value = nearest_product(s.mask != NULL ? mask[x - s.x] : s.coverage,
                                                pixel(&want, x, s.y));
                    wrong += pixel(&out, x, s.y) != value;
                }
                wrong += memcmp(before, mask, sizeof mask) != 0;
            }
            CHECK(wrong == 0);
        }
        clip_release(clip);
    }

    int wrong = 0;
    for (uint32_t a = 0; a < 256; a++)
        for (uint32_t b = 0; b < 256; b++)
            wrong += product(a, b) != nearest_product((int)a, (int)b);
    CHECK(wrong == 0);
}

static void test_clip_shapes(void)
{
    // A tall shape with slanted ends and straight sides: the rows in between are one.
    static const struct pixel_box window = {0, 0, 1000, 800};
    const struct point p[6] = {{50, 100}, {500, 10}, {949, 100}, {949, 700}, {500, 790}, {50, 700}};
    struct clip *box = clip_create(window);
    REQUIRE(box != NULL && clip_is_box(box));
    REQUIRE(raster_begin(raster, window, true));
    send(p, 6);
    struct clip *clip = clip_intersect_raster(box, raster, FILL_WINDING, everywhere);
    REQUIRE(clip != NULL && !clip_is_box(clip));
    const struct pixel_box seen = clip_box(clip);
    CHECK(seen.x0 == 50 && seen.y0 == 10 && seen.x1 == 949 && seen.y1 == 790);
    int same = 0;
    for (int32_t y = 101; y < 700; y++)
        same += clip->rows[y - seen.y0] == clip->rows[100 - seen.y0];
    CHECK(same == 599);
    CHECK(clip->runs[clip->rows[300 - seen.y0]] == 3); // empty, full, empty

    // A count, and the clip it is made from lives on.
    CHECK(clip_retain(clip) == clip);
    clip_release(clip);
    CHECK(clip_box(clip).x0 == 50 && clip_is_box(box));

    // Everything cut away but full pixels: a box again.
    struct clip *inner = clip_intersect_rect(clip, (struct box){60, 120, 900, 600}, true);
    CHECK(inner != NULL && clip_is_box(inner));
    const struct pixel_box left = clip_box(inner);
    CHECK(left.x0 == 60 && left.y0 == 120 && left.x1 == 900 && left.y1 == 600);
    clip_release(inner);

    // Nothing left, in every way, and nothing of nothing.
    const struct box outside = {2000, 0, 2001, 5}, nan_box = {NAN, 0, 5, 5};
    struct clip *empty[6] = {
        clip_intersect_rect(clip, outside, true),
        clip_intersect_rect(box, outside, false),
        clip_intersect_rect(box, nan_box, true),
        clip_intersect_rects(clip, NULL, 0, true),
        clip_intersect_rects(clip, (const struct box[2]){outside, nan_box}, 2, true),
        clip_create((struct pixel_box){5, 5, 5, 9}),
    };
    for (int i = 0; i < 6; i++) {
        CHECK(empty[i] != NULL && clip_is_box(empty[i]) && pixel_box_is_empty(clip_box(empty[i])));
        struct clip *again = clip_intersect_rect(empty[i], (struct box){0, 0, 9, 9}, true);
        CHECK(again != NULL && pixel_box_is_empty(clip_box(again)));
        clip_release(again);
        REQUIRE(raster_begin(raster, clip_box(empty[i]), true));
        again = clip_intersect_raster(empty[i], raster, FILL_WINDING, everywhere);
        CHECK(again != NULL && pixel_box_is_empty(clip_box(again)));
        clip_release(again);
        clip_release(empty[i]);
    }

    // Rectangles cut each other, and a painted one, as rectangles (coregraphics/clip:product).
    struct clip *half = clip_intersect_rect(box, (struct box){0, 0, 2.5, 3}, true);
    REQUIRE(half != NULL);
    struct clip *twice = clip_intersect_rect(half, (struct box){0, 0, 2.5, 3}, true);
    struct clip *none = clip_intersect_rect(half, (struct box){2.5, 0, 8, 3}, true);
    REQUIRE(twice != NULL && none != NULL);
    CHECK(clip_box(twice).x1 == 3 && pixel_box_is_empty(clip_box(none)));
    struct box cut = {2, 1, 2.5, 2}, outline;
    CHECK(clip_cut_rect(half, &cut) && cut.x0 == 2 && cut.x1 == 2.5);
    cut = (struct box){2.5, 1, 3, 2};
    CHECK(!clip_cut_rect(half, &cut));
    cut = (struct box){9, 9, -9, -9};
    CHECK(clip_cut_rect(half, &cut) && cut.x0 == 0 && cut.x1 == 3 && cut.y1 == 3);
    CHECK(clip_outline(twice, &outline) && outline.x1 == 2.5 && outline.y1 == 3);
    CHECK(clip_outline(none, &outline) && outline.x0 == 2.5 && outline.x1 == 2.5);
    clip_release(twice);
    twice = clip_intersect_rect(none, (struct box){4, 0, 8, 3}, true);
    CHECK(twice != NULL && !clip_outline(twice, &outline) && !clip_cut_rect(twice, &cut));
    clip_release(twice);
    clip_release(none);
    clip_release(half);

    // Infinite rectangles, alone and among others.
    struct clip *all =
        clip_intersect_rect(box, (struct box){-INFINITY, -INFINITY, INFINITY, INFINITY}, true);
    CHECK(all != NULL && clip_is_box(all) && clip_box(all).x1 == 1000 && clip_box(all).y1 == 800);
    clip_release(all);
    const struct box two[2] = {{-INFINITY, 100, INFINITY, 200}, {10, 150, 20, INFINITY}};
    all = clip_intersect_rects(box, two, 2, true);
    CHECK(all != NULL && !clip_is_box(all));
    CHECK(clip_box(all).x0 == 0 && clip_box(all).x1 == 1000 && clip_box(all).y1 == 800);
    clip_release(all);

    // A row of many runs is searched, not walked: spans near its end are right.
    REQUIRE(raster_begin(raster, window, true));
    for (int i = 0; i < 400; i++) { // stripes of width 1 or 1/2 every 2 pixels
        const double x = 2 * i, w = i % 2 == 0 ? 1 : 0.5;
        const struct point stripe[4] = {{x, 0}, {x + w, 0}, {x + w, 50}, {x, 50}};
        send(stripe, 4);
    }
    struct clip *stripes = clip_intersect_raster(box, raster, FILL_WINDING, everywhere);
    REQUIRE(stripes != NULL);
    int wrong = 0;
    for (int32_t x = 0; x < 790; x++) {
        struct canvas c = {.box = {x, 0, x + 4, 50}, .last_y = INT32_MIN};
        uint8_t scratch[4];
        const struct span s = {49, x, 4, 255, NULL};
        clip_span(stripes, &s, scratch, canvas_span, &c);
        for (int32_t k = x; k < x + 4; k++)
            wrong += pixel(&c, k, 49) != (k % 4 == 0 ? 255 : k % 4 == 2 ? 128 : 0);
    }
    CHECK(wrong == 0);
    clip_release(stripes);

    // Without memory: NULL, and the old clip is as it was.
    int failures = 0;
    for (unsigned long n = 1;; n++) {
        alloc_calls = 0;
        alloc_fail_at = n;
        struct clip *made = clip_intersect_rects(
            clip, (const struct box[2]){{60.5, 20, 800, 400}, {100, 300, 700, 780.5}}, 2, true);
        alloc_fail_at = 0;
        if (made != NULL) {
            clip_release(made);
            break;
        }
        failures++;
    }
    CHECK(failures >= 10);
    CHECK(clip_box(clip).y1 == 790);
    alloc_calls = 0;
    alloc_fail_at = 1;
    CHECK(clip_create(window) == NULL);
    CHECK(clip_intersect_rect(box, (struct box){1, 1, 5, 5}, true) == NULL);
    alloc_fail_at = 0;
    clip_release(clip);
    clip_release(box);
    clip_release(NULL);
}

// ---- the fuzzer ----

#if defined(RASTER_FUZZ) || defined(RASTER_FUZZ_STANDALONE)

struct input {
    const uint8_t *data;
    size_t size;
};

static uint8_t take(struct input *in)
{
    if (in->size == 0)
        return 0;
    in->size--;
    return *in->data++;
}

static double take_number(struct input *in)
{
    static const double chosen[16] = {
        0,        0.5,          1e308,  -1e308,  NAN,      INFINITY,    -INFINITY, 4194304,
        -4194304, 4194304.0039, 1e-320, 1048576, -1048576, 4194303.998, 1e18,      -3e9};
    const uint8_t kind = take(in);
    if (kind < 16)
        return chosen[kind];
    if (kind < 32) {
        uint64_t bits = 0;
        double v;
        for (int i = 0; i < 8; i++)
            bits = bits << 8 | take(in);
        memcpy(&v, &bits, sizeof v);
        return v;
    }
    return (kind * 256 + take(in) - 20000) / 512.0;
}

static int fuzz_one(const uint8_t *data, size_t size)
{
    struct input in = {data, size};
    static struct canvas all, part;
    const uint8_t mode = take(&in);
    const bool antialias = (mode & 1) != 0;
    const enum fill_rule rule = (mode & 2) != 0 ? FILL_WINDING : FILL_EVEN_ODD;
    struct pixel_box box = {take(&in) - 128, take(&in) - 128, 0, 0};
    box.x1 = box.x0 + 1 + take(&in) % SIDE;
    box.y1 = box.y0 + 1 + take(&in) % SIDE;
    const struct pixel_box inner = {box.x0 + (box.x1 - box.x0) / 3, box.y0 + (box.y1 - box.y0) / 4,
                                    box.x1 - (box.x1 - box.x0) / 5, box.y1};
    if (raster == NULL) {
        raster = raster_create();
        REQUIRE(raster != NULL);
        sink = raster_sink(raster);
    }
    // The same path in two boxes, which must agree, and then as a clip.
    const struct input path = in;
    for (int pass = 0; pass < 2; pass++) {
        in = path;
        REQUIRE(raster_begin(raster, pass == 0 ? box : inner, antialias));
        while (in.size > 0) {
            const uint8_t op = take(&in) % 16;
            if (op == 0) {
                REQUIRE(sink.close(sink.context));
                continue;
            }
            const struct point p = {take_number(&in), take_number(&in)};
            REQUIRE(op == 1 ? sink.move(sink.context, p) : sink.line(sink.context, p));
        }
        sweep(pass == 0 ? &all : &part, pass == 0 ? box : inner, rule);
    }
    for (int32_t y = inner.y0; y < inner.y1; y++)
        for (int32_t x = inner.x0; x < inner.x1; x++)
            REQUIRE(pixel(&all, x, y) == pixel(&part, x, y));

    in = path;
    struct box boxes[3];
    for (int i = 0; i < 3; i++)
        boxes[i] =
            (struct box){take_number(&in), take_number(&in), take_number(&in), take_number(&in)};
    struct clip *first = clip_create(inner);
    struct clip *second = clip_intersect_raster(first, raster, rule, everywhere);
    struct clip *third = clip_intersect_rects(second, boxes, 1 + mode % 3, antialias);
    struct clip *fourth = clip_intersect_rect(third, boxes[2], (mode & 4) != 0);
    REQUIRE(first != NULL && second != NULL && third != NULL && fourth != NULL);
    clip_fill(second, &part, box);
    for (int32_t y = inner.y0; y < inner.y1; y++)
        for (int32_t x = inner.x0; x < inner.x1; x++)
            REQUIRE(pixel(&all, x, y) == pixel(&part, x, y));
    clip_fill(fourth, &part, box);
    clip_release(first);
    clip_release(second);
    clip_release(third);
    clip_release(fourth);

    // A strip as long as a clip may be.
    if ((mode & 0xf8) == 0xf8) {
        unsigned long pixels = 0;
        const struct pixel_box strip = {-RASTER_MAX_SIZE, -2, RASTER_MAX_SIZE, 3};
        REQUIRE(raster_begin(raster, strip, antialias));
        for (int i = 0; i < 3; i++) {
            const struct point p = {boxes[i].x0, boxes[i].y0}, q = {boxes[i].x1, boxes[i].y1};
            REQUIRE(sink.line(sink.context, p) && sink.move(sink.context, q));
            REQUIRE(sink.line(sink.context, p) && sink.line(sink.context, q));
        }
        REQUIRE(raster_sweep(raster, rule, count_only, &pixels));
        REQUIRE(pixels <= 5ul * 2 * RASTER_MAX_SIZE);
    }
    return 0;
}
#endif

#if defined(RASTER_FUZZ)
int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size);

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
    return fuzz_one(data, size);
}
#else
static void count_span(void *context, const struct span *span)
{
    (void)span;
    ++*(unsigned long *)context;
}

// One line more than the limit: an error, nothing reported, and the object still works.
static void test_limit(void)
{
    struct pixel_box clip = {0, 0, 4, 4};
    unsigned long calls = 0;

    CHECK(raster_begin(raster, clip, true));
    CHECK(sink.move(sink.context, (struct point){1, 0}));
    bool taken = true;
    for (int i = 0; i < RASTER_MAX_EDGES && taken; i++)
        taken = sink.line(sink.context, (struct point){1, i % 2 == 0 ? 4 : 0});
    CHECK(taken);
    CHECK(!sink.line(sink.context, (struct point){2, 4}));
    CHECK(!raster_sweep(raster, FILL_WINDING, count_span, &calls) && calls == 0);

    CHECK(raster_begin(raster, clip, true));
    CHECK(sink.move(sink.context, (struct point){0, 0}) &&
          sink.line(sink.context, (struct point){0, 4}) &&
          sink.line(sink.context, (struct point){4, 4}) &&
          sink.line(sink.context, (struct point){4, 0}) && sink.close(sink.context));
    CHECK(raster_sweep(raster, FILL_WINDING, count_span, &calls) && calls == 4);
}

int main(void)
{
#if defined(RASTER_FUZZ_STANDALONE)
    rng_state = 99;
    for (int round = 0; round < 20000; round++) {
        uint8_t data[256];
        const size_t size = next_u32() % sizeof data;
        for (size_t i = 0; i < size; i++)
            data[i] = (uint8_t)next_u32();
        fuzz_one(data, size);
    }
    raster_destroy(raster);
#else
    raster = raster_create();
    REQUIRE(raster != NULL);
    sink = raster_sink(raster);
    test_exact();
    test_measured_rects();
    test_measured_overlap();
    test_measured_shapes();
    test_polygons();
    test_convex();
    test_winding();
    test_rects();
    test_spans();
    test_shared_edge();
    test_clip_box();
    test_aliased();
    test_subpaths();
    test_far();
    test_far_lines();
    test_many();
    CHECK(resolved_shapes > 5000);
    test_hostile_clips();
    test_crowded_rows();
    test_hostile_time();
    test_kernel();
    test_memory();
    test_clip();
    test_clip_shapes();
    test_limit();
    raster_destroy(raster);
    printf("coregraphics_raster: %lu checks, 0 failed\n", checks);
#endif
    return 0;
}
#endif
