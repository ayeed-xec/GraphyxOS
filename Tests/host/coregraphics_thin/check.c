// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// Host test for the painter of thin strokes. It stands against what macOS stored (measured.h), and
// against the rule of thin.h done slowly: each piece cut out of its parallelogram as a polygon, on
// a canvas of one number for each pixel. Then what raster.h promises: independence of the clip box,
// no allocation once warm, failed allocations, coordinates of any size.

#include <float.h>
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

static void *test_calloc(size_t count, size_t size)
{
    return alloc_allowed() ? calloc(count, size) : NULL;
}

static void *test_realloc(void *ptr, size_t size)
{
    return alloc_allowed() ? realloc(ptr, size) : NULL;
}

#define calloc test_calloc
#define realloc test_realloc
#include "raster/thin.c"
#undef calloc
#undef realloc

#include "measured.h"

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

static double anywhere(double low, double high)
{
    return low + (high - low) * (next_u32() / 4294967296.0);
}

// ---- a canvas that checks what it is sent ----

#define SIDE 64

struct canvas {
    struct pixel_box box; // at most SIDE by SIDE
    uint8_t bytes[SIDE][SIDE];
    int32_t last_y, last_x; // the end of the last span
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
    for (int32_t i = 0; i < s->length; i++)
        c->bytes[s->y - c->box.y0][s->x - c->box.x0 + i] =
            s->mask != NULL ? s->mask[i] : s->coverage;
}

static void count_span(void *context, const struct span *s)
{
    *(unsigned long *)context += (unsigned long)s->length;
}

static struct thin *thin;
static struct path_sink sink;

// Subpaths one after the other: a point whose x is BREAK starts a new one, CLOSE ends one.
#define BREAK 1e300
#define CLOSE 2e300

static void send(const struct point *p, int count)
{
    bool starts = true;
    for (int i = 0; i < count; i++) {
        if (p[i].x == CLOSE)
            REQUIRE(sink.close(sink.context));
        else if (p[i].x != BREAK)
            REQUIRE((starts ? sink.move : sink.line)(sink.context, p[i]));
        starts = p[i].x == BREAK;
    }
}

static void draw(struct canvas *c, struct pixel_box box, const struct affine *m, double width,
                 bool antialias, const struct point *p, int count)
{
    REQUIRE(thin_applies(m, width));
    REQUIRE(thin_begin(thin, m, width, box, antialias));
    send(p, count);
    canvas_init(c, box);
    REQUIRE(thin_sweep(thin, canvas_span, c));
}

// ---- the rule, slowly ----

// Cuts a polygon at the height `at` and keeps what is above it, or below.
static int cut(const struct point *in, int count, struct point *out, double at, bool above)
{
    int n = 0;
    for (int i = 0; i < count; i++) {
        struct point a = in[i], b = in[(i + 1) % count];
        double da = above ? a.y - at : at - a.y, db = above ? b.y - at : at - b.y;
        if (da >= 0)
            out[n++] = a;
        if ((da > 0 && db < 0) || (da < 0 && db > 0))
            out[n++] = (struct point){a.x + (b.x - a.x) * da / (da - db), at};
    }
    return n;
}

static double area(const struct point *p, int count)
{
    double sum = 0;
    for (int i = 0; i < count; i++) {
        struct point a = p[i], b = p[(i + 1) % count];
        sum += a.x * b.y - b.x * a.y;
    }
    return fabs(sum) / 2;
}

// 256ths, without the fraction but for what rounding took.
static int whole(double v)
{
    return (int)floor(v + 1e-6);
}

// Adds a line to `sums`. Everything is turned so that the line runs more along x.
static void slow_line(int sums[SIDE][SIDE], struct pixel_box box, struct point p, struct point q,
                      double across, bool antialias)
{
    bool along_x = fabs(q.x - p.x) > fabs(q.y - p.y);
    if (!along_x) {
        p = (struct point){p.y, p.x};
        q = (struct point){q.y, q.x};
    }
    if (p.x > q.x) {
        struct point swap = p;
        p = q;
        q = swap;
    }
    double slope = (q.y - p.y) / (q.x - p.x), height = hypot(1, slope);
    // The nearest 255th of the width, the lower one of two.
    int strength = across > 0.999999 ? 256 : (int)floor(across * 255 + 0.5);
    if (strength < 256 && strength - across * 255 > 0.5 - 1e-6)
        strength--;
    for (int column = (int)floor(p.x); column < q.x; column++) {
        // The middle pixel, and the corners' reach beyond it in whole 256ths.
        double left = p.y + slope * (column - p.x), right = left + slope;
        int middle = (int)floor((left + right) / 2 + 1e-9), part[9] = {0};
        struct point up[] = {{0, middle},
                             {0, middle - whole((middle - left + height / 2) * 256) / 256.0},
                             {1, middle - whole((middle - right + height / 2) * 256) / 256.0},
                             {1, middle}};
        struct point down[] = {
            {0, middle + 1},
            {0, middle + 1 + whole((left + height / 2 - middle - 1) * 256) / 256.0},
            {1, middle + 1 + whole((right + height / 2 - middle - 1) * 256) / 256.0},
            {1, middle + 1}};
        int rest = whole(height * 256);
        for (int k = 1; k <= 4; k++) {
            struct point one[8], two[8];
            int n = cut(up, 4, one, middle - k, true);
            n = cut(one, n, two, middle - k + 1, false);
            part[4 - k] = whole(area(two, n) * 256);
            n = cut(down, 4, one, middle + k, true);
            n = cut(one, n, two, middle + k + 1, false);
            part[4 + k] = whole(area(two, n) * 256);
            rest -= part[4 - k] + part[4 + k];
        }
        part[4] = rest < 256 ? rest : 256;
        int weight = whole((fmin(q.x, column + 1) - fmax(p.x, column)) * 256);
        for (int k = 0; k < 9; k++) {
            int value = part[k] * weight / 256 * strength / 256, b = middle + k - 4;
            if (!antialias) {
                double at = p.y + slope * (column + 0.5 - p.x);
                bool inside = along_x ? at - 1e-9 > b && at - 1e-9 <= b + 1
                                      : at + 1e-9 >= b && at + 1e-9 < b + 1;
                value = inside && p.x <= column + 0.5 && column + 0.5 < q.x ? 255 : 0;
            }
            int x = (along_x ? column : b) - box.x0, y = (along_x ? b : column) - box.y0;
            if (x >= 0 && y >= 0 && x < box.x1 - box.x0 && y < box.y1 - box.y0)
                sums[y][x] += value;
        }
    }
}

static void slow_draw(struct canvas *c, struct pixel_box box, const struct affine *m, double width,
                      bool antialias, const struct point *p, int count)
{
    double determinant = m->a * m->d - m->b * m->c;
    struct point start = {0, 0}, at = {0, 0};
    int sums[SIDE][SIDE] = {{0}};
    bool starts = true;
    canvas_init(c, box);
    for (int i = 0; i <= count; i++) {
        bool ends = i == count || p[i].x == BREAK;
        if (!ends && starts)
            start = at = p[i];
        else if (!ends) {
            struct point to = p[i].x == CLOSE ? start : p[i];
            struct point d = {to.x - at.x, to.y - at.y};
            // The area of the parallelogram on a unit of the line, which the matrix multiplies.
            struct point u = {(m->d * d.x - m->c * d.y) / determinant,
                              (m->a * d.y - m->b * d.x) / determinant};
            if (d.x != 0 || d.y != 0)
                slow_line(sums, box, at, to,
                          fabs(determinant) * width * hypot(u.x, u.y) / hypot(d.x, d.y), antialias);
            at = to;
        }
        starts = ends;
        for (int y = 0; ends && y < SIDE; y++)
            for (int x = 0; x < SIDE; x++) {
                int v = sums[y][x] < 255 ? sums[y][x] : 255;
                c->bytes[y][x] = (uint8_t)(v + c->bytes[y][x] * (255 - v) / 255);
                sums[y][x] = 0;
            }
    }
}

// ---- macOS ----

static const struct affine unit = {1, 0, 0, 1, 0, 0};

static int hex_at(const char *text, int i)
{
    unsigned value = 0;
    REQUIRE(sscanf(text + 2 * i, "%2x", &value) == 1);
    return (int)value;
}

static void test_measured_lines(void)
{
    struct pixel_box box = {0, 0, 24, 24};
    struct canvas c;
    for (size_t i = 0; i < sizeof measured_lines / sizeof *measured_lines; i++) {
        double at = measured_lines[i].position, width = measured_lines[i].width;
        bool antialias = measured_lines[i].antialias;
        struct point level[] = {{2, 24 - at}, {10, 24 - at}}, upright[] = {{at, 22}, {at, 14}};
        bool same = true;
        draw(&c, box, &unit, width, antialias, level, 2);
        for (int y = 0; y < 24; y++)
            for (int x = 0; x < 24; x++) {
                bool in = x >= 2 && x < 10 && y >= 18 && y < 22;
                same &= c.bytes[y][x] == (in ? hex_at(measured_lines[i].across_y, y - 18) : 0);
            }
        CHECK(same);
        draw(&c, box, &unit, width, antialias, upright, 2);
        for (int y = 0; y < 24; y++)
            for (int x = 0; x < 24; x++) {
                bool in = y >= 14 && y < 22 && x >= 2 && x < 6;
                same &= c.bytes[y][x] == (in ? hex_at(measured_lines[i].across_x, x - 2) : 0);
            }
        CHECK(same);
    }
}

// How many bytes differ by 1, and by more.
static void compare(const struct canvas *c, const char *rows, int side, int *by_one, int *by_more)
{
    *by_one = *by_more = 0;
    for (int i = 0; i < side * side; i++) {
        int off = abs(c->bytes[i / side][i % side] - hex_at(rows, i));
        *by_one += off == 1;
        *by_more += off > 1;
    }
}

static void test_measured_shapes(void)
{
    struct canvas c;
    struct pixel_box box = {0, 0, 24, 24}, small = {0, 0, 16, 16}, least = {0, 0, 8, 8};
    struct point diagonal[] = {{2, 22}, {20, 10}}, corner[] = {{3, 13}, {8, 3}, {13, 13}};
    int by_one, by_more;
    // macOS's bytes move by 1 along the line, and why is not known.
    draw(&c, box, &unit, 1, true, diagonal, 2);
    compare(&c, measured_diagonal, 24, &by_one, &by_more);
    CHECK(by_one <= 16 && by_more == 0);
    draw(&c, small, &unit, 1, true, corner, 3);
    compare(&c, measured_corner, 16, &by_one, &by_more);
    CHECK(by_one <= 6 && by_more == 0);

    // The circle as 32 lines, equal steps of four cubics. Where a line along x meets one along y
    // macOS adds something that is not known: 20 bytes, by up to 39.
    static const struct point quarter[4] = {{8, 0}, {8, 4.4182779984}, {4.4182779984, 8}, {0, 8}};
    struct point circle[32];
    for (int i = 0; i < 32; i++) {
        double t = i % 8 / 8.0, u = 1 - t, x = 0, y = 0;
        double w[4] = {u * u * u, 3 * u * u * t, 3 * u * t * t, t * t * t};
        for (int k = 0; k < 4; k++) {
            x += w[k] * quarter[k].x;
            y += w[k] * quarter[k].y;
        }
        for (int turn = 0; turn < i / 8; turn++) {
            double old = x;
            x = -y;
            y = old;
        }
        circle[i] = (struct point){12 + x, 12 - y};
    }
    REQUIRE(thin_begin(thin, &unit, 1, box, true));
    send(circle, 32);
    REQUIRE(sink.close(sink.context));
    canvas_init(&c, box);
    REQUIRE(thin_sweep(thin, canvas_span, &c));
    compare(&c, measured_circle, 24, &by_one, &by_more);
    CHECK(by_one <= 18 && by_more <= 20);

    struct point triangle[] = {{2, 6}, {6, 6}, {4, 2}};
    struct point square[] = {{7, 4}, {4, 1}, {1, 4}, {4, 7}, {CLOSE, 0}};
    long sum = 0;
    draw(&c, least, &unit, 1, true, triangle, 3);
    for (int i = 0; i < 64; i++)
        sum += c.bytes[i / 8][i % 8];
    CHECK(labs(sum - MEASURED_TRIANGLE) <= 1);
    draw(&c, least, &unit, 1, true, square, 5);
    sum = 0;
    for (int i = 0; i < 64; i++)
        sum += c.bytes[i / 8][i % 8];
    CHECK(sum == MEASURED_SQUARE);
}

// The scene stroke-lines of Tests/probes/coregraphics/speed: 2000 subpaths of one line.
static uint32_t scene_state;

static double scene_spread(double limit)
{
    scene_state = scene_state * 1664525u + 1013904223u;
    return ((scene_state >> 8) & 0xffff) * limit / 65536;
}

struct total {
    long pixels, sum;
};

static void total_span(void *context, const struct span *s)
{
    struct total *t = context;
    for (int32_t i = 0; i < s->length; i++) {
        int v = s->mask != NULL ? s->mask[i] : s->coverage;
        t->pixels += v != 0;
        t->sum += v;
    }
}

static void test_measured_scene(void)
{
    struct pixel_box box = {0, 0, 1024, 1024};
    struct total total = {0, 0};
    scene_state = 12345;
    REQUIRE(thin_begin(thin, &unit, 1, box, true));
    for (int i = 0; i < 2000; i++) {
        double x = 100 + scene_spread(824), y = 100 + scene_spread(824);
        double dx = scene_spread(200) - 100, dy = scene_spread(200) - 100;
        struct point line[] = {{x, 1024 - y}, {x + dx, 1024 - (y + dy)}};
        send(line, 2);
    }
    REQUIRE(thin_sweep(thin, total_span, &total));
    CHECK(labs(total.pixels - MEASURED_PIXELS) <= 1);
    // 0.25 % more than macOS: how subpaths are united is not measured pixel by pixel.
    CHECK(labs(total.sum - MEASURED_SUM) < MEASURED_SUM / 300);
}

// ---- the slow rule ----

static struct affine random_matrix(void)
{
    struct affine m = {1, 0, 0, 1, 0, 0};
    if (next_u32() % 2 == 0)
        m = (struct affine){
            anywhere(-2, 2), anywhere(-2, 2), anywhere(-2, 2), anywhere(-2, 2), 0, 0};
    return m;
}

// The widest pen that is still thin, by turning a unit vector: independent of thin_applies.
static double widest(const struct affine *m)
{
    double longest = 0;
    for (int i = 0; i < 2000; i++) {
        double angle = i * 3.14159265358979323846 / 2000;
        double x = cos(angle), y = sin(angle);
        longest = fmax(longest, hypot(m->a * x + m->c * y, m->b * x + m->d * y));
    }
    return 1 / longest;
}

static int random_points(struct point *p, int most, double low, double high)
{
    int count = between(2, most);
    bool grid = next_u32() % 3 == 0;
    for (int i = 0; i < count; i++) {
        p[i] = (struct point){anywhere(low, high), anywhere(low, high)};
        if (grid)
            p[i] = (struct point){floor(p[i].x * 4) / 4, floor(p[i].y * 4) / 4};
        if (i > 1 && i + 1 < count && next_u32() % 6 == 0)
            p[i].x = BREAK;
        if (i > 0 && p[i - 1].x < BREAK && next_u32() % 6 == 0)
            p[i].y = p[i - 1].y;
    }
    if (p[count - 2].x < BREAK && next_u32() % 4 == 0)
        p[count - 1].x = CLOSE;
    return count;
}

static bool one_rectangle(const struct point *p, int count)
{
    return count == 2 && (p[0].x == p[1].x || p[0].y == p[1].y);
}

static bool canvas_same(const struct canvas *a, const struct canvas *b)
{
    return memcmp(a->bytes, b->bytes, sizeof a->bytes) == 0;
}

static void test_rule(void)
{
    static struct canvas fast, slow;
    for (int round = 0; round < 3000; round++) {
        struct point p[12];
        struct affine m = random_matrix();
        double most = widest(&m);
        int count = random_points(p, 12, -4, SIDE + 4);
        if (fabs(m.a * m.d - m.b * m.c) < 1e-3 || one_rectangle(p, count) || p[1].x >= BREAK)
            continue;
        double width = most * anywhere(0.01, 0.9999);
        struct pixel_box box = {between(0, 20), between(0, 20), between(30, SIDE),
                                between(30, SIDE)};
        bool antialias = next_u32() % 4 != 0;
        CHECK(!thin_applies(&m, most * 1.001));
        draw(&fast, box, &m, width, antialias, p, count);
        slow_draw(&slow, box, &m, width, antialias, p, count);
        CHECK(canvas_same(&fast, &slow));
    }
}

// The bytes of a part of the box are those of the whole, and a second sweep gives them again.
static void test_clip_box(void)
{
    static struct canvas whole_box, part, again;
    struct pixel_box box = {0, 0, SIDE, SIDE};
    for (int round = 0; round < 1000; round++) {
        struct point p[40];
        int count = random_points(p, 40, -30, SIDE + 30);
        double width = anywhere(0.01, 1);
        bool antialias = next_u32() % 4 != 0;
        draw(&whole_box, box, &unit, width, antialias, p, count);
        canvas_init(&again, box);
        REQUIRE(thin_sweep(thin, canvas_span, &again));
        CHECK(canvas_same(&whole_box, &again));
        struct pixel_box inner = {between(0, 40), between(0, 40), 0, 0};
        inner.x1 = between(inner.x0 + 1, SIDE);
        inner.y1 = between(inner.y0 + 1, SIDE);
        draw(&part, inner, &unit, width, antialias, p, count);
        bool same = true;
        for (int y = inner.y0; y < inner.y1; y++)
            same &= memcmp(part.bytes[y - inner.y0], whole_box.bytes[y] + inner.x0,
                           (size_t)(inner.x1 - inner.x0)) == 0;
        CHECK(same);
    }
}

enum { WIDE = 300, TALL = 200 };

struct wide {
    uint8_t bytes[TALL][WIDE];
    int32_t y, x; // the end of the last span
};

static void wide_span(void *context, const struct span *s)
{
    struct wide *w = context;
    REQUIRE(s->y >= 0 && s->y < TALL && s->x >= 0 && s->length > 0 && s->x + s->length <= WIDE);
    // Spans that touch would be one.
    REQUIRE(s->y > w->y || (s->y == w->y && s->x > w->x));
    w->y = s->y;
    w->x = s->x + s->length;
    for (int32_t i = 0; i < s->length; i++) {
        REQUIRE(s->mask == NULL || s->mask[i] != 0);
        w->bytes[s->y][s->x + i] = s->mask != NULL ? s->mask[i] : s->coverage;
    }
}

// A box of many columns and rows has what small ones have, which the slow reference has checked.
static void test_wide(void)
{
    static struct wide wide;
    static struct canvas part;
    struct pixel_box box = {0, 0, WIDE, TALL};
    for (int round = 0; round < 60; round++) {
        struct point p[60];
        int count = random_points(p, 60, -30, WIDE + 30);
        bool antialias = round % 4 != 0;
        double width = round % 3 == 0 ? anywhere(0.01, 1) : 1;
        REQUIRE(thin_begin(thin, &unit, width, box, antialias));
        send(p, count);
        memset(&wide, 0, sizeof wide);
        wide.y = wide.x = -1;
        REQUIRE(thin_sweep(thin, wide_span, &wide));
        bool same = true;
        for (int y = 0; y < TALL; y += 40)
            for (int x = 0; x < WIDE; x += 50) {
                draw(&part, (struct pixel_box){x, y, x + 50, y + 40}, &unit, width, antialias, p,
                     count);
                for (int row = 0; row < 40; row++)
                    same &= memcmp(part.bytes[row], wide.bytes[y + row] + x, 50) == 0;
            }
        CHECK(same);
    }
}

// A level line is a rectangle only when it is alone, and another line counts outside the clip too:
// half a pixel is 127 then, and 128 otherwise.
static void test_alone(void)
{
    static struct canvas c;
    struct pixel_box box = {0, 0, 8, 8};
    struct point p[] = {{1, 4}, {6, 4}, {BREAK, 0}, {40, 40}, {50, 45}};
    draw(&c, box, &unit, 1, true, p, 2);
    CHECK(c.bytes[3][2] == 127 && c.bytes[4][2] == 127);
    draw(&c, box, &unit, 1, true, p, 5);
    CHECK(c.bytes[3][2] == 128 && c.bytes[4][2] == 128);
}

// Matrices that press everything onto a line, with a determinant that cannot be divided by.
static void test_flat_matrix(void)
{
    static struct canvas flat, nearly;
    struct pixel_box box = {0, 0, 12, 12};
    struct point p[] = {{1, 2}, {9, 7}, {3, 10}};
    for (int i = 0; i < 2; i++) {
        struct affine m = {0.5, i ? 0.5 : 0, i ? 0 : 0.5, 1e-310, 0, 0}, other = m;
        other.d = 1e-30;
        CHECK(thin_applies(&m, 1) && thin_applies(&other, 1));
        draw(&flat, box, &m, 1, true, p, 3);
        draw(&nearly, box, &other, 1, true, p, 3);
        CHECK(canvas_same(&flat, &nearly));
    }
}

// ---- which strokes are thin ----

static void test_applies(void)
{
    struct affine tenth = {0.1, 0, 0, 0.1, 5, 5}, flat = {1, 0, 0, 0.25, 0, 0};
    struct affine turned = {0.6, 0.8, -0.8, 0.6, 0, 0}, singular = {1, 1, 1, 1, 0, 0};
    struct affine not_finite = {INFINITY, 0, 0, 1, 0, 0}, nan_matrix = {NAN, 0, 0, 1, 0, 0};
    struct affine huge = {1e200, 0, 0, 1e200, 0, 0};
    CHECK(thin_applies(&unit, 1) && thin_applies(&unit, -1) && thin_applies(&unit, 0.01));
    CHECK(!thin_applies(&unit, 1.00001) && !thin_applies(&unit, 0));
    CHECK(thin_applies(&tenth, 10) && !thin_applies(&tenth, 10.01));
    CHECK(thin_applies(&flat, 1) && !thin_applies(&flat, 2));
    CHECK(thin_applies(&turned, 1) && !thin_applies(&turned, 1.001));
    CHECK(!thin_applies(&singular, 0.1) && !thin_applies(&not_finite, 0.1));
    CHECK(!thin_applies(&nan_matrix, 0.1) && !thin_applies(&huge, 0.1));
    CHECK(!thin_applies(&unit, NAN) && !thin_applies(&unit, INFINITY));
}

// ---- hostile input ----

static void test_far(void)
{
    static struct canvas c, near_canvas;
    struct pixel_box box = {0, 0, SIDE, SIDE};
    // A line whose ends are far away is the line between.
    struct point far_line[] = {{-1e15, -1e15}, {1e15, 1e15}}, near_line[] = {{-99, -99}, {99, 99}};
    draw(&c, box, &unit, 1, true, far_line, 2);
    draw(&near_canvas, box, &unit, 1, true, near_line, 2);
    CHECK(canvas_same(&c, &near_canvas) && c.bytes[5][5] == 236);
    far_line[0] = (struct point){-0x1p30, -0x1p29};
    far_line[1] = (struct point){0x1p30, 0x1p29};
    near_line[0] = (struct point){-128, -64};
    near_line[1] = (struct point){128, 64};
    draw(&c, box, &unit, 1, true, far_line, 2);
    draw(&near_canvas, box, &unit, 1, true, near_line, 2);
    CHECK(canvas_same(&c, &near_canvas) && c.bytes[5][10] > 0);
    struct point far_level[] = {{-1e300, 9.5}, {1e300, 9.5}};
    REQUIRE(thin_begin(thin, &unit, 1, box, true));
    send(far_level, 1);
    REQUIRE(sink.line(sink.context, (struct point){1e299, 9.5}));
    canvas_init(&c, box);
    REQUIRE(thin_sweep(thin, canvas_span, &c));
    CHECK(c.bytes[9][0] == 255 && c.bytes[9][SIDE - 1] == 255 && c.bytes[8][3] == 0);

    static const double odd[] = {NAN,   INFINITY, -INFINITY, DBL_MAX, -DBL_MAX,
                                 1e100, 1e-320,   0,         7.5};
    enum { ODD = sizeof odd / sizeof *odd };
    for (int i = 0; i < ODD * ODD * ODD; i++) {
        struct point p = {odd[i % ODD], odd[i / ODD % ODD]}, q = {odd[i / ODD / ODD], 12};
        REQUIRE(thin_begin(thin, &unit, 1, box, i % 2 == 0));
        REQUIRE(sink.move(sink.context, p) && sink.line(sink.context, q) &&
                sink.line(sink.context, p) && sink.close(sink.context));
        canvas_init(&c, box);
        REQUIRE(thin_sweep(thin, canvas_span, &c));
    }
    checks++;

    // Lines that are not finite are left out, the others stay.
    struct point some[] = {{2, 2}, {20, 9}};
    REQUIRE(thin_begin(thin, &unit, 1, box, true));
    REQUIRE(sink.move(sink.context, (struct point){NAN, 1}) &&
            sink.line(sink.context, (struct point){30, 30}));
    send(some, 2);
    canvas_init(&c, box);
    REQUIRE(thin_sweep(thin, canvas_span, &c));
    draw(&near_canvas, box, &unit, 1, true, some, 2);
    CHECK(canvas_same(&c, &near_canvas));
}

static void test_boxes(void)
{
    enum { LARGEST = RASTER_MAX_SIZE };
    struct pixel_box all = {-LARGEST, -LARGEST, LARGEST, LARGEST}, over = {0, 0, LARGEST + 1, 4};
    struct pixel_box empty = {5, 5, 5, 9}, backwards = {9, 9, 1, 1};
    struct point line[] = {{-3e6, -2e6}, {3e6, 2e6}};
    unsigned long pixels = 0;
    CHECK(!thin_begin(thin, &unit, 1, over, true));
    CHECK(thin_begin(thin, &unit, 1, empty, true));
    send(line, 2);
    CHECK(thin_sweep(thin, count_span, &pixels) && pixels == 0);
    CHECK(thin_begin(thin, &unit, 1, backwards, true));
    send(line, 2);
    CHECK(thin_sweep(thin, count_span, &pixels) && pixels == 0);
    // Across the largest box: two or three pixels for each of 2^21 columns.
    CHECK(thin_begin(thin, &unit, 1, all, true));
    send(line, 2);
    CHECK(thin_sweep(thin, count_span, &pixels));
    CHECK(pixels > 2ul << 21 && pixels < 3ul << 21);
}

// Once warm nothing is allocated. Without memory nothing is reported, and the next stroke is right.
static void test_memory(void)
{
    static struct canvas want, got;
    struct pixel_box box = {0, 0, SIDE, SIDE};
    struct point p[200];
    for (int i = 0; i < 200; i++)
        p[i] = (struct point){anywhere(0, SIDE), anywhere(0, SIDE)};
    draw(&want, box, &unit, 1, true, p, 200);
    unsigned long before = alloc_calls;
    draw(&got, box, &unit, 1, true, p, 200);
    CHECK(alloc_calls == before && canvas_same(&want, &got));

    struct thin *kept = thin;
    // Many lines over the same pixels in a small object.
    thin = thin_create();
    sink = thin_sink(thin);
    struct pixel_box little = {0, 0, 3, 3};
    REQUIRE(thin_begin(thin, &unit, 1, little, true) &&
            sink.move(sink.context, (struct point){0, 1}));
    for (int i = 1; i < 5000; i++)
        REQUIRE(sink.line(sink.context, (struct point){i % 2 * 3, 1}));
    canvas_init(&got, little);
    REQUIRE(thin_sweep(thin, canvas_span, &got));
    CHECK(got.bytes[0][1] == 255 && got.bytes[1][1] == 255 && got.bytes[2][1] == 0);
    thin_destroy(thin);

    unsigned long calls = 1;
    for (;; calls++) {
        alloc_calls = 0;
        alloc_fail_at = calls;
        thin = thin_create();
        if (thin == NULL)
            continue;
        sink = thin_sink(thin);
        REQUIRE(thin_begin(thin, &unit, 1, box, true));
        bool taken = sink.move(sink.context, p[0]);
        for (int i = 1; i < 200 && taken; i++)
            taken = sink.line(sink.context, p[i]);
        canvas_init(&got, box);
        unsigned long pixels = 0;
        bool drawn = thin_sweep(thin, count_span, &pixels);
        CHECK(drawn || pixels == 0);
        alloc_fail_at = 0;
        if (!drawn) {
            draw(&got, box, &unit, 1, true, p, 200);
            CHECK(canvas_same(&want, &got));
        }
        thin_destroy(thin);
        if (drawn)
            break;
    }
    CHECK(calls > 10);
    thin_destroy(NULL);
    thin = kept;
    sink = thin_sink(thin);
}

// One line more than the limit: an error, nothing reported, and the object still works.
static void test_limit(void)
{
    struct pixel_box box = {0, 0, 4, 4};
    unsigned long pixels = 0;
    bool taken = true;
    REQUIRE(thin_begin(thin, &unit, 1, box, true));
    REQUIRE(sink.move(sink.context, (struct point){1, 0}));
    for (int i = 0; i < THIN_MAX_LINES && taken; i++)
        taken = sink.line(sink.context, (struct point){1, i % 2 == 0 ? 4 : 0});
    CHECK(taken);
    CHECK(!sink.line(sink.context, (struct point){2, 4}));
    CHECK(!thin_sweep(thin, count_span, &pixels) && pixels == 0);
    struct point line[] = {{0, 1.5}, {4, 1.5}};
    REQUIRE(thin_begin(thin, &unit, 1, box, true));
    send(line, 2);
    CHECK(thin_sweep(thin, count_span, &pixels) && pixels == 4);
}

// ---- the fuzzer ----

struct input {
    const uint8_t *data;
    size_t size;
};

static uint32_t take(struct input *in, int bytes)
{
    uint32_t v = 0;
    for (; bytes > 0 && in->size > 0; bytes--, in->data++, in->size--)
        v = v << 8 | *in->data;
    return v;
}

static double take_number(struct input *in)
{
    uint32_t kind = take(in, 1);
    double v = (double)(int32_t)take(in, 2) / 512 - 20;
    if (kind < 8) {
        static const double odd[] = {NAN, INFINITY, -INFINITY, 1e300, -1e300, 1e-310, 1e9, -1e16};
        return odd[kind];
    }
    return kind < 64 ? v * 1e6 : kind < 128 ? floor(v) : v;
}

// Spans by the rules, and a part of the box as the whole.
static int fuzz_one(const uint8_t *data, size_t size)
{
    static struct canvas all, part;
    struct input in = {data, size};
    struct pixel_box box = {0, 0, SIDE, SIDE}, inner;
    struct affine m = unit;
    uint32_t flags = take(&in, 1);
    if (thin == NULL) {
        thin = thin_create();
        REQUIRE(thin != NULL);
        sink = thin_sink(thin);
    }
    inner.x0 = (int32_t)(take(&in, 1) % SIDE);
    inner.y0 = (int32_t)(take(&in, 1) % SIDE);
    inner.x1 = inner.x0 + 1 + (int32_t)(take(&in, 1) % (uint32_t)(SIDE - inner.x0));
    inner.y1 = inner.y0 + 1 + (int32_t)(take(&in, 1) % (uint32_t)(SIDE - inner.y0));
    if (flags & 1)
        m = (struct affine){
            take_number(&in), take_number(&in), take_number(&in), take_number(&in), 0, 0};
    double width = take(&in, 2) / 65535.0;
    if (!thin_applies(&m, width))
        return 0;
    struct input lines = in;
    for (int pass = 0; pass < 2; pass++) {
        struct canvas *c = pass == 0 ? &all : &part;
        in = lines;
        REQUIRE(thin_begin(thin, &m, width, pass == 0 ? box : inner, (flags & 2) != 0));
        while (in.size > 0) {
            uint32_t what = take(&in, 1) % 8;
            struct point p = {take_number(&in), take_number(&in)};
            REQUIRE(what == 0   ? sink.close(sink.context)
                    : what == 1 ? sink.move(sink.context, p)
                                : sink.line(sink.context, p));
        }
        canvas_init(c, pass == 0 ? box : inner);
        REQUIRE(thin_sweep(thin, canvas_span, c));
    }
    for (int y = inner.y0; y < inner.y1; y++)
        REQUIRE(memcmp(part.bytes[y - inner.y0], all.bytes[y] + inner.x0,
                       (size_t)(inner.x1 - inner.x0)) == 0);
    return 0;
}

#if defined(THIN_FUZZ)
int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size);

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
    return fuzz_one(data, size);
}
#else
static void fuzz_random(int rounds)
{
    rng_state = 99;
    for (int round = 0; round < rounds; round++) {
        uint8_t data[256];
        const size_t size = next_u32() % sizeof data;
        for (size_t i = 0; i < size; i++)
            data[i] = (uint8_t)next_u32();
        fuzz_one(data, size);
    }
}

int main(void)
{
#if defined(THIN_FUZZ_STANDALONE)
    fuzz_random(50000);
    thin_destroy(thin);
#else
    thin = thin_create();
    REQUIRE(thin != NULL);
    sink = thin_sink(thin);
    test_measured_lines();
    test_measured_shapes();
    test_measured_scene();
    test_rule();
    test_clip_box();
    test_wide();
    test_alone();
    test_flat_matrix();
    test_applies();
    test_far();
    test_boxes();
    test_memory();
    test_limit();
    fuzz_random(3000);
    thin_destroy(thin);
    printf("coregraphics_thin: %lu checks, 0 failed\n", checks);
#endif
    return 0;
}
#endif
