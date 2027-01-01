// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// Host test for the rasteriser and the clip. Three slow references stand beside them: the exact
// area of a polygon inside a pixel in doubles, winding numbers counted on 64 by 64 points in a
// pixel, and a clip that is one byte for each pixel. Then the properties the headers promise:
// shared edges, independence of the clip box, no allocation once warm, failed allocations.

#include <math.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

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

static void draw(struct canvas *c, struct pixel_box box, bool antialias, enum fill_rule rule,
                 const struct point *p, int count)
{
    REQUIRE(raster_begin(raster, box, antialias));
    send(p, count);
    canvas_init(c, box);
    REQUIRE(raster_sweep(raster, rule, canvas_span, c));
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

#define POLYGON_MAX 64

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

// What the two rules make of an area that was added up (ADR-894).
static double ruled(double area, enum fill_rule rule)
{
    area = fabs(area);
    if (rule == FILL_WINDING)
        return fmin(area, 1);
    area = fmod(area, 2);
    return area > 1 ? 2 - area : area;
}

// The largest difference between the canvas and the area, in 255ths.
static double worst_against_area(const struct canvas *c, enum fill_rule rule, const struct point *p,
                                 int count)
{
    double worst = 0;
    for (int32_t y = c->box.y0; y < c->box.y1; y++)
        for (int32_t x = c->box.x0; x < c->box.x1; x++)
            worst =
                fmax(worst, fabs(pixel(c, x, y) - 255 * ruled(signed_area(p, count, x, y), rule)));
    return worst;
}

static double byte_of(double area)
{
    return floor(area * 255 + 0.5);
}

// Shapes whose sides all run along the axes, on the grid: every byte is the exact area rounded.
// The areas have 16 fractional bits, so the doubles are exact here.
static void test_exact(void)
{
    static const struct pixel_box box = {-5, -3, 40, 30};
    rng_state = 1;
    for (int round = 0; round < 150; round++) {
        struct point p[24];
        int n = 0;
        // A staircase up and a flat bottom.
        const int steps = between(1, 10);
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
                    wrong += pixel(&c, xx, yy) != byte_of(fabs(signed_area(p, n, xx, yy)));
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

// Simple polygons. Where an edge crosses a side of a pixel is rounded to 1/256, so one edge with
// its corners on the grid is wrong by at most half of that, and the two edges that most pixels
// have at most by 1/256 together: the byte is then at most one step from the rounded area. Every
// other polygon has its corners off the grid, which adds their rounding; the same limit is asked
// of them, and of pixels with more edges, for these fixed polygons.
static void test_polygons(void)
{
    static const struct pixel_box box = {0, 0, 40, 30};
    static struct canvas c;
    struct point p[16];
    rng_state = 2;
    for (int round = 0; round < 600; round++) {
        const int count = around(p, round % 4 == 0 ? 3 : round % 4 == 1 ? 60 : 20, round % 2 == 0);
        draw(&c, box, true, (round & 2) != 0 ? FILL_WINDING : FILL_EVEN_ODD, p, count);
        int wrong = 0;
        for (int32_t y = box.y0; y < box.y1; y++)
            for (int32_t x = box.x0; x < box.x1; x++)
                wrong += fabs(pixel(&c, x, y) - byte_of(fabs(signed_area(p, count, x, y)))) > 1;
        CHECK(wrong == 0);
    }
}

// ---- winding numbers ----

#define FINE 64

// The winding numbers at FINE by FINE points of a pixel: their least and largest value, and the
// share of points that are inside.
static double sampled(const struct point *p, int count, int32_t px, int32_t py, enum fill_rule rule,
                      int *low, int *high)
{
    int inside = 0;
    *low = INT32_MAX;
    *high = INT32_MIN;
    for (int j = 0; j < FINE; j++) {
        const double y = py + (j + 0.5) / FINE;
        int change[FINE + 1] = {0};
        for (int i = 0; i < count; i++) {
            const struct point a = p[i], b = p[(i + 1) % count];
            if ((a.y <= y) == (b.y <= y))
                continue;
            const double x = a.x + (y - a.y) / (b.y - a.y) * (b.x - a.x);
            const double first = ceil((x - px) * FINE - 0.5);
            if (first < FINE)
                change[first < 0 ? 0 : (int)first] += b.y > a.y ? 1 : -1;
        }
        for (int i = 0, w = 0; i < FINE; i++) {
            w += change[i];
            *low = w < *low ? w : *low;
            *high = w > *high ? w : *high;
            inside += rule == FILL_WINDING ? w != 0 : w & 1;
        }
    }
    return inside / (double)(FINE * FINE);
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

// Shapes that cross themselves. Two things hold for every pixel:
//  1. The byte is the rule applied to the summed area (ADR-894), to within one step for each two
//     edges that meet the pixel, by the bound of test_polygons.
//  2. Where the rule is linear over all winding numbers that occur in the pixel (non-zero: all
//     in 0..1, or all in -1..0, or none of them 0 and one sign; even-odd: two neighbours), that
//     is the true coverage. So there it must agree with the counted one. An edge passes at most
//     2 * FINE - 1 of the FINE * FINE squares around the points, and only those count wrong.
// In the other pixels edges overlap, and the difference between 1 and the truth is the one the
// design documents.
static void test_winding(void)
{
    static const struct pixel_box box = {0, 0, 24, 18};
    static struct canvas c;
    struct point p[12];
    rng_state = 3;
    unsigned long linear = 0, edge_pixels = 0;
    for (int round = 0; round < 120; round++) {
        const int count = between(4, 9);
        const double reach = round % 3 == 0 ? 4 : 0;
        for (int i = 0; i < count; i++)
            p[i] = (struct point){on_grid(reach, 24 - 3 * reach), on_grid(reach, 18 - 2 * reach)};
        for (int which = 0; which < 2; which++) {
            const enum fill_rule rule = (enum fill_rule)which;
            draw(&c, box, true, rule, p, count);
            int wrong_area = 0, wrong_count = 0;
            for (int32_t y = box.y0; y < box.y1; y++)
                for (int32_t x = box.x0; x < box.x1; x++) {
                    int edges = 0, low, high;
                    for (int i = 0; i < count; i++)
                        edges += meets_pixel(p[i], p[(i + 1) % count], x, y);
                    const double got = pixel(&c, x, y);
                    const double area = 255 * ruled(signed_area(p, count, x, y), rule);
                    wrong_area += fabs(got - area) > 0.5 + 1e-6 + edges * 0.5 * 255 / 256;
                    if (edges == 0) {
                        wrong_count += got != 0 && got != 255;
                        continue;
                    }
                    edge_pixels++;
                    const double share = sampled(p, count, x, y, rule, &low, &high);
                    const bool is_linear = rule == FILL_EVEN_ODD ? high - low <= 1
                                                                 : (low >= 0 && high <= 1) ||
                                                                       (low >= -1 && high <= 0) ||
                                                                       low > 0 || high < 0;
                    if (!is_linear)
                        continue;
                    linear++;
                    const double bound = edges * (2.0 * FINE - 1) / (FINE * FINE);
                    wrong_count += fabs(got / 255 - share) > bound + 1 / 255.0;
                }
            CHECK(wrong_area == 0);
            CHECK(wrong_count == 0);
        }
    }
    // The second rule was looked at in most pixels that an edge meets.
    CHECK(linear * 2 > edge_pixels);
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
                        wrong += pixel(&c, x, y) != byte_of(w * h);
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
        const double y = RASTER_BAND_ROWS + i / 256.0;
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
// itself, and the shared edge runs the other way in the second. Together the bytes must be 255;
// only at exactly one half both round up to 128.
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
                    wrong += u + v != 255 && !(u == 128 && v == 128);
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

// The winding number around a pixel's centre moved by a little to larger x and by far less to
// larger y, all in integers: a centre on an edge then lies on the side that raster.h names. The
// move is smaller than the distance between any centre and any line that misses it.
static int centre_winding(const int32_t (*p)[2], int count, int32_t px, int32_t py)
{
    const wide_int scale = (wide_int)1 << 50; // for a grid step; the moves are 2^30 and 1
    const wide_int x = (px * 256 + 128) * scale + (1 << 30);
    const wide_int y = (py * 256 + 128) * scale + 1;
    int winding = 0;
    for (int i = 0; i < count; i++) {
        const int32_t *a = p[i], *b = p[(i + 1) % count];
        const wide_int ay = a[1] * scale, by = b[1] * scale;
        if ((ay <= y) == (by <= y))
            continue;
        // The sign of (b - a) x (centre - a) says on which side of the edge the centre is.
        const wide_int cross = (b[0] - a[0]) * (y - ay) - (b[1] - a[1]) * (x - a[0] * scale);
        const bool down = by > ay;
        if (down ? cross < 0 : cross > 0)
            winding += down ? 1 : -1;
    }
    return winding;
}

static void test_aliased(void)
{
    static const struct pixel_box box = {0, 0, 24, 20};
    static struct canvas c;
    rng_state = 7;
    for (int round = 0; round < 2000; round++) {
        int32_t grid[10][2];
        struct point p[10];
        const int count = between(3, 10);
        // Half-pixel corners put many centres on corners and edges.
        const int32_t step = round % 4 == 0 ? 1 : round % 4 == 1 ? 64 : 128;
        for (int i = 0; i < count; i++) {
            grid[i][0] = between(-2 * 256 / step, 26 * 256 / step) * step;
            grid[i][1] = between(-2 * 256 / step, 22 * 256 / step) * step;
            p[i] = (struct point){grid[i][0] / 256.0, grid[i][1] / 256.0};
        }
        const enum fill_rule rule = (round & 8) != 0 ? FILL_WINDING : FILL_EVEN_ODD;
        draw(&c, box, false, rule, p, count);
        int wrong = 0;
        for (int32_t y = box.y0; y < box.y1; y++)
            for (int32_t x = box.x0; x < box.x1; x++) {
                const int w = centre_winding((const int32_t(*)[2])grid, count, x, y);
                wrong += pixel(&c, x, y) != ((rule == FILL_WINDING ? w != 0 : w & 1) ? 255 : 0);
            }
        CHECK(wrong == 0);
    }
    // The rule in one picture: sides through centres. The smaller ones are in, the larger out.
    canvas_init(&c, box);
    raster_rect((struct box){2.5, 3.5, 6.5, 5.5}, box, false, canvas_span, &c);
    CHECK(pixel(&c, 2, 3) == 255 && pixel(&c, 5, 4) == 255);
    CHECK(pixel(&c, 6, 3) == 0 && pixel(&c, 2, 5) == 0);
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
    CHECK(pixel(&c, 2, 0) == 0 && pixel(&c, 3, -15) == 128 && pixel(&c, 19, 14) == 255);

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
        CHECK(worst_against_area(&c, FILL_WINDING, q, 3) < (size < 4194304 ? 1.5 : 2.5));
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
            const wide_int n = ((wide_int)near[i].y - ay) * dx;
            near[i].x = (double)(ax + n / dy) + (double)(n % dy) / (double)dy;
        }
        const struct point p[4] = {a, b, {4e18, b.y}, {4e18, a.y}};
        draw(&c, box, true, FILL_WINDING, p, 4);
        CHECK(worst_against_area(&c, FILL_WINDING, near, 4) < 2.5);
    }
}

// More edges in one row than 32-bit sums can hold.
static void test_many(void)
{
    static const struct pixel_box box = {0, 0, 40, 30};
    static const struct point square[4] = {{3, 3}, {20.5, 3}, {20.5, 20}, {3, 20}};
    static struct canvas c, d;
    static const int counts[5] = {8192, 16384, 32768, 49153, 65536};
    draw(&d, box, true, FILL_WINDING, square, 4);
    for (int i = 0; i < 5; i++)
        for (int antialias = 0; antialias < 2; antialias++) {
            CHECK(raster_begin(raster, box, antialias != 0));
            for (int k = 0; k < counts[i]; k++)
                send(square, 4);
            canvas_init(&c, box);
            CHECK(raster_sweep(raster, FILL_WINDING, canvas_span, &c));
            // At x = 20 half a pixel, thousands of times over, is a full one.
            CHECK(pixel(&c, 20, 10) == 255 || antialias == 0);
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

// ---- the two forms of the running sum ----

static void test_kernel(void)
{
    static uint32_t a[256], b[256];
    static uint8_t x[256], y[256];
    static const uint32_t edge[12] = {0,        1,         FULL / 2 - 1, FULL / 2,     FULL / 2 + 1,
                                      FULL - 1, FULL,      FULL + 1,     2 * FULL - 1, 2 * FULL,
                                      3 * FULL, 0x7ffe0000};
    rng_state = 9;
    for (int round = 0; round < 4000; round++) {
        const size_t groups = (size_t)between(0, 64);
        const enum fill_rule rule = (round & 1) != 0 ? FILL_WINDING : FILL_EVEN_ODD;
        uint32_t first = edge[next_u32() % 12], sum = first;
        for (size_t i = 0; i < groups * 4; i++) {
            // Chosen by the sum they lead to, so that the boundary values come often.
            uint32_t want = edge[next_u32() % 12];
            if (round % 3 == 0)
                want = next_u32() % (4 * FULL);
            if ((next_u32() & 1) != 0)
                want = 0u - want;
            a[i] = b[i] = want - sum;
            sum = want;
        }
        uint32_t sum_a = first, sum_b = first;
        accumulate_scalar(a, groups, &sum_a, x, rule);
        accumulate_simd(b, groups, &sum_b, y, rule);
        CHECK(sum_a == sum_b && memcmp(x, y, groups * 4) == 0);
        uint32_t left = 0;
        for (size_t i = 0; i < groups * 4; i++)
            left |= a[i] | b[i];
        CHECK(left == 0);
    }
    // The definition itself, for every area: the nearest byte.
    int wrong = 0;
    for (uint32_t v = 0; v <= 2 * FULL; v++) {
        const double area = v / (double)FULL;
        wrong += coverage_of(v, FILL_WINDING) != byte_of(fmin(area, 1));
        wrong += coverage_of(v, FILL_EVEN_ODD) != byte_of(area > 1 ? 2 - area : area);
        wrong += coverage_of(0u - v, FILL_WINDING) != coverage_of(v, FILL_WINDING);
        wrong += coverage_of(0u - v, FILL_EVEN_ODD) != coverage_of(v, FILL_EVEN_ODD);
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
    random_shape(box, 300);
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
        for (int step = 0; step < 4; step++) {
            const bool antialias = next_u32() % 4 != 0;
            const int kind = between(0, 3);
            struct clip *next = NULL;
            canvas_init(&shape, whole);
            if (kind <= 1) {
                struct box b = {anywhere(-15, 30), anywhere(-12, 15), anywhere(20, 90),
                                anywhere(10, 45)};
                if (kind == 0)
                    b = (struct box){floor(b.x0), floor(b.y0), floor(b.x1), floor(b.y1)};
                raster_rect(b, whole, antialias, canvas_span, &shape);
                next = clip_intersect_rect(clip, b, antialias);
            }
            else if (kind == 2) {
                struct point p[9];
                const int count = between(3, 9);
                for (int i = 0; i < count; i++)
                    p[i] = (struct point){anywhere(-25, 95), anywhere(-20, 55)};
                draw(&shape, whole, antialias, FILL_EVEN_ODD, p, count);
                REQUIRE(raster_begin(raster, clip_box(clip), antialias));
                send(p, count);
                next = clip_intersect_raster(clip, raster, FILL_EVEN_ODD);
            }
            else {
                // The union, as summed areas on the grid, at most 1.
                static int32_t area[SIDE][SIDE];
                struct box boxes[12];
                const int count = between(0, 12);
                memset(area, 0, sizeof area);
                for (int i = 0; i < count; i++) {
                    const double x = on_grid(-15, 70), y = on_grid(-10, 35);
                    boxes[i] = (struct box){x, y, x + on_grid(-25, 25), y + on_grid(-20, 20)};
                    const struct box *b = &boxes[i];
                    for (int32_t py = whole.y0; py < whole.y1; py++)
                        for (int32_t px = whole.x0; px < whole.x1; px++) {
                            const double x0 = fmin(b->x0, b->x1), x1 = fmax(b->x0, b->x1);
                            const double y0 = fmin(b->y0, b->y1), y1 = fmax(b->y0, b->y1);
                            const double w = fmax(0, fmin(px + 1, x1) - fmax(px, x0));
                            const double h = fmax(0, fmin(py + 1, y1) - fmax(py, y0));
                            const bool centre =
                                x0 <= px + 0.5 && px + 0.5 < x1 && y0 <= py + 0.5 && py + 0.5 < y1;
                            area[py - whole.y0][px - whole.x0] += antialias
                                                                      ? (int32_t)(w * h * 65536)
                                                                  : centre ? 65536
                                                                           : 0;
                        }
                }
                for (int py = 0; py < SIDE; py++)
                    for (int px = 0; px < SIDE; px++)
                        shape.bytes[py][px] = (uint8_t)byte_of(fmin(1, area[py][px] / 65536.0));
                next = clip_intersect_rects(clip, boxes, (size_t)count, antialias);
            }
            REQUIRE(next != NULL);
            clip_release(clip);
            clip = next;
            for (int py = 0; py < SIDE; py++)
                for (int px = 0; px < SIDE; px++)
                    want.bytes[py][px] = nearest_product(want.bytes[py][px], shape.bytes[py][px]);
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
    struct clip *clip = clip_intersect_raster(box, raster, FILL_WINDING);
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
        again = clip_intersect_raster(empty[i], raster, FILL_WINDING);
        CHECK(again != NULL && pixel_box_is_empty(clip_box(again)));
        clip_release(again);
        clip_release(empty[i]);
    }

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
    struct clip *stripes = clip_intersect_raster(box, raster, FILL_WINDING);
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
        canvas_init(pass == 0 ? &all : &part, pass == 0 ? box : inner);
        REQUIRE(raster_sweep(raster, rule, canvas_span, pass == 0 ? &all : &part));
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
    struct clip *second = clip_intersect_raster(first, raster, rule);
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
    test_polygons();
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
