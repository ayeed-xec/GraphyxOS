// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// Host test for src/paint: places along gradients against the same geometry done in long double
// with the textbook's formulas, spans against whole rows, and wrong arguments.

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "paint/dither.h"
#include "paint/place.h"
#include "paint/ramp.h"
#include "paint/tiling.h"

static unsigned long checks;

#define CHECK(cond)                                                                                \
    do {                                                                                           \
        checks++;                                                                                  \
        if (!(cond)) {                                                                             \
            fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);                        \
            exit(1);                                                                               \
        }                                                                                          \
    } while (0)

enum { WIDTH = 48, HEIGHT = 48 };

static uint64_t random_state = 1;

static double next_random(double low, double high)
{
    random_state = random_state * 6364136223846793005u + 1442695040888963407u;
    return low + (high - low) * (double)(random_state >> 33) / 2147483648.0;
}

static struct point at(double x, double y)
{
    struct point p = {x, y};
    return p;
}

static double one(const struct place *place, int32_t x, int32_t y)
{
    double t;
    place_row(place, y, x, 1, &t);
    return t;
}

static bool same(double a, double b)
{
    return isnan(a) ? isnan(b) : a == b;
}

// ---- the reference ----

struct scene {
    enum place_kind kind;
    struct affine matrix;
    struct point start, end;
    double r0, r1, angle;
    bool before, after;
};

static bool make(struct place *place, const struct scene *s)
{
    if (s->kind == PLACE_LINEAR)
        return place_linear(place, &s->matrix, s->start, s->end, s->before, s->after);
    if (s->kind == PLACE_CIRCLES)
        return place_circles(place, &s->matrix, s->start, s->r0, s->end, s->r1, s->before,
                             s->after);
    return place_around(place, &s->matrix, s->start, s->angle);
}

// Notes how near a decision was, so that a pixel exactly on an edge is not held against it.
static bool above(long double value, long double edge, long double *margin)
{
    *margin = fminl(*margin, fabsl(value - edge));
    return value >= edge;
}

static long double limit(const struct scene *s, long double t, long double *margin)
{
    if (!above(t, 0, margin))
        return s->before ? PLACE_BEFORE : (long double)NAN;
    if (above(t, 1, margin) && t != 1)
        return s->after ? PLACE_AFTER : (long double)NAN;
    return t;
}

static long double reference(const struct scene *s, int x, int y, long double *margin)
{
    const struct affine *m = &s->matrix;
    long double determinant = (long double)m->a * m->d - (long double)m->b * m->c;
    long double px = x + 0.5L - m->tx, py = y + 0.5L - m->ty;
    long double u = (m->d * px - m->c * py) / determinant - s->start.x;
    long double v = (m->a * py - m->b * px) / determinant - s->start.y;
    long double dx = (long double)s->end.x - s->start.x, dy = (long double)s->end.y - s->start.y;

    *margin = 1;
    if (s->kind == PLACE_LINEAR)
        return limit(s, (u * dx + v * dy) / (dx * dx + dy * dy), margin);
    if (s->kind == PLACE_AROUND) {
        long double t = (atan2l(v, u) - s->angle) / (2 * acosl(-1));
        t -= floorl(t);
        *margin = fminl(t, 1 - t);
        return t;
    }

    long double dr = (long double)s->r1 - s->r0, a = dx * dx + dy * dy - dr * dr;
    long double b = u * dx + v * dy + s->r0 * dr, c = u * u + v * v - (long double)s->r0 * s->r0;
    long double roots[2];
    if (a == 0) {
        roots[0] = roots[1] = c / (2 * b);
    }
    else {
        long double inside = b * b - a * c;
        if (!above(inside, 0, margin))
            return (long double)NAN;
        roots[0] = (b + sqrtl(inside)) / a;
        roots[1] = (b - sqrtl(inside)) / a;
        if (roots[0] < roots[1]) {
            long double larger = roots[1];
            roots[1] = roots[0];
            roots[0] = larger;
        }
    }
    for (int i = 0; i < 2; i++) {
        if (!isfinite(roots[i]) || !above(s->r0 + roots[i] * dr, 0, margin))
            continue;
        long double t = limit(s, roots[i], margin);
        if (!isnan(t))
            return t;
    }
    return (long double)NAN;
}

static bool scene_is_right(const struct scene *s)
{
    struct place place;
    bool right = make(&place, s);

    for (int y = 0; right && y < HEIGHT; y++) {
        double row[WIDTH];

        place_row(&place, y, 0, WIDTH, row);
        for (int x = 0; x < WIDTH; x++) {
            long double margin, want = reference(s, x, y, &margin);

            if (isnan(want) != isnan(row[x]) || fabsl(want - row[x]) > 1e-9L)
                right = right && margin < 1e-9L;
            if (!right) {
                fprintf(stderr, "pixel %d,%d is %.17g, not %.17Lg (margin %Lg)\n", x, y, row[x],
                        want, margin);
                break;
            }
        }
    }
    return right;
}

// ---- checks ----

static void check_known(void)
{
    struct place p;

    // The middles of 8 pixels along 8 units.
    CHECK(place_linear(&p, &affine_identity, at(0, 0), at(8, 0), false, false));
    for (int x = 0; x < 8; x++)
        CHECK(one(&p, x, 5) == (x + 0.5) / 8);
    CHECK(isnan(one(&p, -1, 0)) && isnan(one(&p, 8, 0)));
    CHECK(place_linear(&p, &affine_identity, at(0, 0), at(8, 0), true, false));
    CHECK(one(&p, -1, 0) == PLACE_BEFORE && isnan(one(&p, 8, 0)));
    CHECK(place_linear(&p, &affine_identity, at(0, 0), at(8, 0), false, true));
    CHECK(isnan(one(&p, -1, 0)) && one(&p, 8, 0) == PLACE_AFTER);
    // A pixel whose middle is at an end has the end's colour.
    CHECK(place_linear(&p, &affine_identity, at(0.5, 0), at(4.5, 0), false, false));
    CHECK(one(&p, 0, 0) == 0 && one(&p, 4, 0) == 1 && one(&p, 2, 9) == 0.5);

    // Rings from 1 to 5 around the middle of pixel (10, 10).
    CHECK(place_circles(&p, &affine_identity, at(10.5, 10.5), 1, at(10.5, 10.5), 5, false, false));
    CHECK(isnan(one(&p, 10, 10)) && one(&p, 11, 10) == 0 && one(&p, 10, 7) == 0.5);
    CHECK(one(&p, 13, 14) == 1 && isnan(one(&p, 16, 10)));
    CHECK(place_circles(&p, &affine_identity, at(10.5, 10.5), 5, at(10.5, 10.5), 1, true, true));
    CHECK(one(&p, 10, 10) == PLACE_AFTER && one(&p, 13, 14) == 0 &&
          one(&p, 16, 10) == PLACE_BEFORE);

    // Circles of one size that move to the right: the later one is on top.
    CHECK(place_circles(&p, &affine_identity, at(10.5, 10.5), 5, at(20.5, 10.5), 5, false, false));
    CHECK(one(&p, 15, 10) == 1 && one(&p, 12, 10) == 0.7 && one(&p, 25, 10) == 1);
    CHECK(isnan(one(&p, 26, 10)) && isnan(one(&p, 12, 16)) && isnan(one(&p, 4, 10)));

    // A point on the edge of the larger circle: `square` is 0.
    CHECK(place_circles(&p, &affine_identity, at(0.5, 8.5), 0, at(8.5, 8.5), 8, false, true));
    CHECK(one(&p, 16, 8) == 1 && one(&p, 8, 8) == 0.5 && isnan(one(&p, 0, 4)));

    // The point itself: all circles touch there, and the last is on top. Where the point is inside
    // the larger circle, no other circle reaches it.
    CHECK(one(&p, 0, 8) == 1);
    CHECK(place_circles(&p, &affine_identity, at(10.5, 8.5), 0, at(12.5, 8.5), 8, false, false));
    CHECK(one(&p, 10, 8) == 0);

    // A quarter of a turn from the x axis to the y axis.
    CHECK(place_around(&p, &affine_identity, at(4.5, 4.5), 0));
    CHECK(one(&p, 6, 4) == 0 && one(&p, 4, 6) == 0.25 && one(&p, 2, 4) == 0.5);
    CHECK(one(&p, 4, 2) == 0.75 && one(&p, 4, 4) == 0);
    CHECK(place_around(&p, &affine_identity, at(4.5, 4.5), acos(-1) / 2));
    CHECK(one(&p, 6, 4) == 0.75 && one(&p, 4, 6) == 0);
    // So little before the first colour that it rounds to a whole turn.
    CHECK(place_around(&p, &affine_identity, at(4.5, 4.5), 1e-18));
    CHECK(one(&p, 6, 4) == 0);

    // A line without a length is one unit long, to the right.
    CHECK(place_linear(&p, &affine_identity, at(3, 4), at(3, 4), true, true));
    CHECK(one(&p, 2, 9) == PLACE_BEFORE && one(&p, 3, 0) == 0.5 && one(&p, 4, 0) == PLACE_AFTER);
    // Two equal circles part the plane, and the sign of a radius does not count.
    CHECK(place_circles(&p, &affine_identity, at(5, 5), 3, at(5, 5), 3, true, true));
    CHECK(one(&p, 5, 5) == PLACE_BEFORE && one(&p, 9, 5) == PLACE_AFTER);
    CHECK(place_circles(&p, &affine_identity, at(5, 5), 3, at(5, 5), 3, false, false));
    CHECK(isnan(one(&p, 5, 5)) && isnan(one(&p, 9, 5)));
    CHECK(
        place_circles(&p, &affine_identity, at(10.5, 10.5), -1, at(10.5, 10.5), -5, false, false));
    CHECK(isnan(one(&p, 10, 10)) && one(&p, 11, 10) == 0 && one(&p, 10, 7) == 0.5);
}

// Lengths in pixels, which decide how many colours there are.
static void check_length(void)
{
    const struct affine twice = {2, 0, 0, 2, 9, 9}, aside = {0, 2, -2, 0, 0, 0};
    const struct affine turned = {0.8, 0.6, -0.6, 0.8, 6, -4};
    struct place p;

    CHECK(place_linear(&p, &affine_identity, at(1, 1), at(4, 5), 0, 0) && p.length == 5);
    CHECK(place_linear(&p, &twice, at(1, 1), at(4, 5), 0, 0) && p.length == 10);
    CHECK(place_linear(&p, &aside, at(1, 1), at(4, 5), 0, 0) && p.length == 10);
    CHECK(place_linear(&p, &turned, at(1, 1), at(4, 5), 0, 0) && p.length == 128);
    CHECK(place_linear(&p, &turned, at(0, 0), at(300, 400), 0, 0) && fabs(p.length - 500) < 1e-9);
    CHECK(place_circles(&p, &affine_identity, at(1, 1), 7, at(4, 5), 1, 0, 0) && p.length == 11);
    CHECK(place_circles(&p, &twice, at(1, 1), 7, at(4, 5), 1, 0, 0) && p.length == 22);
    // What coregraphics/gradient saw: 80 calls for 64 pixels, and so on.
    CHECK(ramp_size(0) == 16 && ramp_size(8) == 16 && ramp_size(14) == 16 && ramp_size(16) == 32);
    CHECK(ramp_size(14.0000000000001) == 16 && ramp_size(64) == 80 && ramp_size(128) == 144);
    CHECK(ramp_size(255) == 272 && ramp_size(1000) == 1008 && ramp_size(1024) == 1040);
    CHECK(ramp_size(4079) == 4096 && ramp_size(4096) == 4096 && ramp_size(65536) == 4096);
    CHECK(ramp_size(INFINITY) == 4096 && ramp_size(NAN) == 4096);
}

// What coregraphics/speed:gradient-radial counted on macOS.
static void check_count(void)
{
    static double row[1024];
    struct place p;
    unsigned painted = 0;

    CHECK(place_circles(&p, &affine_identity, at(512, 512), 0, at(512, 512), 512, false, false));
    for (int y = 0; y < 1024; y++) {
        place_row(&p, y, 0, 1024, row);
        for (int x = 0; x < 1024; x++)
            painted += isnan(row[x]) ? 0 : 1;
    }
    CHECK(painted == 823592);
}

static void check_reference(void)
{
    static const double circles[][6] = {
        {24, 24, 0, 24, 24, 20},  {24, 24, 8, 24, 24, 20}, {24, 24, 20, 24, 24, 8},
        {18, 26, 0, 24, 24, 20},  {12, 24, 8, 24, 24, 20}, {4, 24, 0, 24, 24, 20},
        {12, 24, 4, 34, 24, 10},  {12, 24, 10, 34, 24, 4}, {12, 24, 8, 34, 26, 8},
        {18, 24, 10, 28, 24, 12}, {12, 24, 10, 34, 24, 0}, {12, 24, 0, 34, 24, 0},
        {24, 24, 20, 18, 26, 0},  {24, 24, 20, 12, 24, 8},
    };
    static const struct affine matrices[] = {
        {1, 0, 0, 1, 0, 0},         {2, 0, 0, -1, -20, 48},     {0.8, 0.6, -0.6, 0.8, 14, -9},
        {1, 0.5, 0.25, 1, -6, -12}, {1e-3, 0, 0, 1e-3, 24, 24}, {1e3, 0, 0, 1e3, -24000, -24000}};

    for (size_t m = 0; m < sizeof matrices / sizeof matrices[0]; m++)
        for (int ends = 0; ends < 4; ends++) {
            struct scene s = {.matrix = matrices[m], .before = ends & 1, .after = ends & 2};

            s.kind = PLACE_LINEAR;
            s.start = at(8, 6);
            s.end = at(31, 40);
            CHECK(scene_is_right(&s));
            s.kind = PLACE_AROUND;
            s.angle = ends * 1.1 - 2;
            CHECK(scene_is_right(&s));
            s.kind = PLACE_CIRCLES;
            for (size_t c = 0; c < sizeof circles / sizeof circles[0]; c++) {
                s.start = at(circles[c][0], circles[c][1]);
                s.r0 = circles[c][2];
                s.end = at(circles[c][3], circles[c][4]);
                s.r1 = circles[c][5];
                CHECK(scene_is_right(&s));
            }
        }
    for (int i = 0; i < 3000; i++) {
        struct scene s = {.kind = (enum place_kind)(i % 3)};
        double turn = next_random(-3, 3), x = next_random(0.3, 3), y = next_random(0.3, 3);

        s.matrix = (struct affine){x * cos(turn), x * sin(turn),      -y * sin(turn),
                                   y * cos(turn), next_random(0, 48), next_random(0, 48)};
        s.start = at(next_random(-20, 40), next_random(-20, 40));
        s.end = at(next_random(-20, 40), next_random(-20, 40));
        s.r0 = i % 5 ? next_random(0, 20) : 0;
        s.r1 = next_random(0, 20);
        s.angle = next_random(-10, 10);
        s.before = i & 8;
        s.after = i & 16;
        CHECK(scene_is_right(&s));
    }
}

// Any part of a row has the values of the whole row, bit for bit, and so has the plain form.
static void check_parts(void)
{
    static const struct scene scenes[] = {
        {PLACE_LINEAR, {1.1, 0.3, -0.2, 0.9, 3, 4}, {3, 5}, {37, 21}, 0, 0, 0, false, false},
        {PLACE_CIRCLES, {1.1, 0.3, -0.2, 0.9, 3, 4}, {20, 20}, {20, 20}, 3, 17, 0, false, true},
        {PLACE_CIRCLES, {1.1, 0.3, -0.2, 0.9, 3, 4}, {12, 20}, {30, 22}, 3, 9, 0, true, true},
        {PLACE_AROUND, {1.1, 0.3, -0.2, 0.9, 3, 4}, {20, 20}, {0, 0}, 0, 0, 1, false, false},
    };

    for (size_t i = 0; i < sizeof scenes / sizeof scenes[0]; i++) {
        struct place p;
        bool right = true;

        CHECK(make(&p, &scenes[i]));
        for (int y = -3; y < 40; y += 7) {
            double whole[WIDTH], part[WIDTH];

            place_row(&p, y, -5, WIDTH, whole);
            place_row_plain(&p, y, -5, WIDTH, part);
            for (size_t x = 0; x < WIDTH; x++)
                right = right && same(part[x], whole[x]);
            for (size_t from = 0; from < WIDTH; from++)
                for (size_t count = 0; count <= WIDTH - from; count++) {
                    place_row(&p, y, (int32_t)from - 5, count, part);
                    for (size_t x = 0; x < count; x++)
                        right = right && same(part[x], whole[from + x]);
                }
        }
        CHECK(right);
    }
}

// The steps of a row are those of its places one by one, also where a row takes several parts.
static void check_steps(void)
{
    enum { MANY = 200, COLORS = 96 };
    static const struct scene scenes[] = {
        {PLACE_LINEAR, {1, 0, 0, 1, 0, 0}, {30, 5}, {150, 21}, 0, 0, 0, true, false},
        {PLACE_CIRCLES, {1, 0, 0, 1, 0, 0}, {90, 20}, {90, 20}, 20, 70, 0, false, true},
        {PLACE_CIRCLES, {1, 0, 0, 1, 0, 0}, {90, 20}, {90, 20}, 30, 30, 0, true, true},
        {PLACE_CIRCLES, {1, 0, 0, 1, 0, 0}, {60, 20}, {130, 22}, 3, 9, 0, false, false},
        {PLACE_AROUND, {1, 0, 0, 1, 0, 0}, {100, 20}, {0, 0}, 0, 0, 1, false, false},
    };

    for (size_t i = 0; i < sizeof scenes / sizeof scenes[0]; i++)
        for (int y = 0; y < 40; y += 3)
            for (size_t count = MANY; count > 0; count /= 3) {
                int32_t steps[MANY], plain[MANY];
                double places[MANY];
                struct place p;
                bool right = true;

                CHECK(make(&p, &scenes[i]));
                place_row(&p, y, 7, count, places);
                place_steps(&p, y, 7, count, COLORS, steps);
                place_steps_plain(&p, y, 7, count, COLORS, plain);
                for (size_t x = 0; x < count; x++) {
                    double t = places[x];
                    int32_t want = isnan(t)            ? -1
                                   : t == PLACE_BEFORE ? 0
                                   : t == PLACE_AFTER  ? COLORS - 1
                                                       : ramp_step(t, COLORS);
                    right = right && steps[x] == want && plain[x] == want;
                }
                CHECK(right);
            }
}

static void check_wrong(void)
{
    static const struct affine flat = {1, 2, 2, 4, 0, 0}, none = {0, 0, 0, 0, 0, 0};
    const struct affine far = {1, 0, 0, 1, INFINITY, 0}, odd = {NAN, 0, 0, 1, 0, 0};
    const struct affine *matrices[] = {&flat, &none, &far, &odd};
    const double values[] = {NAN, INFINITY, -INFINITY, 1.7e308};
    const struct affine *m = &affine_identity;
    struct place p;

    for (size_t i = 0; i < 4; i++) {
        CHECK(!place_linear(&p, matrices[i], at(0, 0), at(8, 0), true, true));
        CHECK(!place_circles(&p, matrices[i], at(0, 0), 1, at(8, 0), 2, true, true));
        CHECK(!place_around(&p, matrices[i], at(0, 0), 0));
    }
    for (size_t i = 0; i < 4; i++) {
        double v = values[i];

        CHECK(!place_linear(&p, m, at(v, 0), at(8, 0), true, true));
        CHECK(!place_linear(&p, m, at(0, 0), at(0, v), true, true));
        CHECK(!place_circles(&p, m, at(0, v), 1, at(8, 0), 2, true, true));
        CHECK(!place_circles(&p, m, at(0, 0), 1, at(8, 0), v, true, true));
        CHECK(i == 3 || !place_around(&p, m, at(0, 0), v));
    }
    CHECK(!place_circles(&p, m, at(3, 4), 0, at(3, 4), 0, true, true));
    // Very large and very small are fine where the result is a number.
    CHECK(place_linear(&p, m, at(-1e200, 0), at(1e200, 0), false, false));
    CHECK(one(&p, 7, 7) == 0.5);
    CHECK(place_circles(&p, m, at(0, 0), 0, at(0, 0), 1e200, false, false));
    CHECK(one(&p, 7, 7) >= 0 && one(&p, 7, 7) < 1e-190);
}

// The colours between stops, by hand.
static void check_ramp(void)
{
    static const double places[5] = {0.75, 0.25, 0.5, 0.5, 0};
    static const double colors[10] = {8, 1, 4, 0, 10, 1, 20, 0.5, 2, 0};
    static const double want[8][3] = {{-0.1, 2, 0},      {0, 2, 0},       {0.125, 3, 0},
                                      {0.25, 4, 0},      {0.375, 7, 0.5}, {0.5, 10, 1},
                                      {0.625, 14, 0.75}, {1, 8, 1}};
    struct ramp_stop stops[5];
    double mixed[2];
    size_t next = 0;

    ramp_sort(places, 5, stops);
    CHECK(stops[0].index == 4 && stops[0].place == 0 && stops[1].index == 1);
    CHECK(stops[2].index == 2 && stops[3].index == 3 && stops[4].index == 0);
    for (int i = 0; i < 8; i++) {
        ramp_mix(stops, 5, colors, 2, want[i][0], &next, mixed);
        CHECK(mixed[0] == want[i][1] && mixed[1] == want[i][2]);
    }
    // One stop is one colour everywhere.
    next = 0;
    for (int i = 0; i < 3; i++) {
        ramp_mix(stops + 4, 1, colors, 2, i / 2.0, &next, mixed);
        CHECK(mixed[0] == 8 && mixed[1] == 1);
    }
    for (size_t size = 16; size <= RAMP_MOST; size += 16) {
        size_t wrong = 0;

        for (size_t i = 1; i + 1 < size; i++)
            wrong += ramp_step(ramp_place(i, size), size) != (int32_t)i;
        CHECK(wrong == 0);
        CHECK(ramp_step(0, size) == 0 && ramp_step(1, size) == (int32_t)size - 2);
        CHECK(ramp_place(0, size) < 0 && ramp_place(size - 1, size) > 1);
    }
    // The numbers that macOS gives a function.
    CHECK(ramp_place(1, 80) == 0.0064102564938366413 && ramp_place(2, 16) == 0.1071428656578064);
    CHECK(ramp_place(3, 4096) == 0.00061064970213919878);
}

static void count_places(void *info, double place, double *numbers)
{
    ++*(size_t *)info;
    numbers[0] = place;
    numbers[1] = 1;
}

// A store keeps its longest ramp.
static void check_store(void)
{
    struct ramp_store store;
    struct ramp_table *a, *b, *c;
    size_t calls = 0;

    ramp_store_init(&store);
    a = ramp_table_get(&store, 32, 2, count_places, &calls);
    b = ramp_table_get(&store, 16, 2, count_places, &calls);
    CHECK(a != NULL && a == b && calls == 32 && a->size == 32);
    c = ramp_table_get(&store, 48, 2, count_places, &calls);
    CHECK(c != a && calls == 80 && c->size == 48 && a->numbers[2] == (float)ramp_place(1, 32));
    ramp_table_release(a);
    ramp_table_release(b);
    a = ramp_table_get(NULL, 16, 2, count_places, &calls);
    CHECK(a != c && a->size == 16 && calls == 96);
    ramp_table_release(a);
    ramp_store_empty(&store);
    CHECK(c->numbers[3] == 1); // it is still in use
    ramp_table_release(c);
    ramp_table_release(NULL);
}

// Each threshold once; what is full or empty stays so, and the mean is kept.
static void check_dither(void)
{
    bool seen[256] = {false};
    unsigned sum = 0;

    for (int y = 0; y < DITHER_SIDE; y++)
        for (int x = 0; x < DITHER_SIDE; x++) {
            uint8_t threshold = dither_matrix[y][x];

            CHECK(!seen[threshold]);
            seen[threshold] = true;
            CHECK(dither_byte(DITHER_ONE, threshold) == 255 && dither_byte(0, threshold) == 0);
            sum += dither_byte(100 * 256 + 64, threshold);
        }
    CHECK(sum == 100 * 256 + 64);
    // Many pixels at once are the same as one byte after another.
    uint16_t values[4 * 200];
    uint8_t pixels[4 * 200], plain[4 * 200];

    for (size_t i = 0; i < 4 * 200; i++)
        values[i] = (uint16_t)next_random(0, (double)DITHER_ONE + 0.9);
    for (size_t x = 0; x < 20; x++) {
        size_t count = 200 - 7 * x;

        dither_pixels(values, dither_matrix[3], (int32_t)x, count, pixels);
        dither_pixels_plain(values, dither_matrix[3], (int32_t)x, count, plain);
        CHECK(memcmp(pixels, plain, 4 * count) == 0);
        for (size_t i = 0; i < 4 * count; i++)
            CHECK(pixels[i] == dither_byte(values[i], dither_matrix[3][(x + i / 4) % DITHER_SIDE]));
    }
    CHECK(dither_byte(100 * 256 + 127, DITHER_NEAREST) == 100);
    CHECK(dither_byte(100 * 256 + 128, DITHER_NEAREST) == 101);
}

// ---- tiling ----

static struct tiling tiling_of(struct affine m, struct box bounds, double x, double y, bool distort)
{
    struct tiling t;

    CHECK(tiling_make(&t, &m, bounds, x, y, distort));
    return t;
}

static void check_tiling_known(void)
{
    const struct box ten = {0, 0, 10, 10};
    struct tiling t = tiling_of((struct affine){1, 0, 0, -1, 3, 50}, ten, 10, 12, false);

    CHECK(t.straight && t.constant && t.across.x == 10 && t.up.y == 12);
    CHECK(t.bounds.x0 == 3 && t.bounds.y0 == 40 && t.bounds.x1 == 13 && t.bounds.y1 == 50);
    // The left and lower side go to the nearest pixel.
    t = tiling_of((struct affine){1, 0, 0, -1, 3.4, 50.6}, ten, 10, 10, false);
    CHECK(t.bounds.x0 == 3 && t.bounds.y1 == 51 && t.cell.tx == 3 && t.cell.ty == 51);
    // 10.4 pixels apart: the cell is stretched to 10, or each goes to its own nearest pixel.
    t = tiling_of((struct affine){1.04, 0, 0, -1, 0, 50}, ten, 10, 10, true);
    CHECK(t.constant && t.across.x == 10 && fabs(t.cell.a - 1) < 1e-12 &&
          fabs(t.bounds.x1 - 10) < 1e-9);
    t = tiling_of((struct affine){1.04, 0, 0, -1, 0, 50}, ten, 10, 10, false);
    CHECK(t.straight && !t.constant && t.cell.a == 1.04);
    CHECK(tiling_offset(&t, 1, 0).x == 10 && tiling_offset(&t, 2, 0).x == 21 &&
          tiling_offset(&t, -1, 3).x == -10 && tiling_offset(&t, -1, 3).y == 30);
    // A quarter turn: the steps change places.
    t = tiling_of((struct affine){0, 1, 1, 0, 0, 0}, ten, 10, 20, false);
    CHECK(t.straight && t.constant && t.across.x == 20 && t.up.y == 10);
    // Steps below a pixel become one, or every n-th cell.
    t = tiling_of((struct affine){0.01, 0, 0, 0.01, 0, 0}, ten, 10, 10, false);
    CHECK(t.constant && t.across.x == 1 && t.up.y == 1);
    t = tiling_of((struct affine){0.01, 0.01, -0.01, 0.01, 5, 6}, ten, 10, 10, false);
    CHECK(!t.straight && hypot(t.across.x, t.across.y) >= 1 && hypot(t.across.x, t.across.y) < 2);
    CHECK(t.cell.tx == 5 && t.cell.ty == 6 && fabs(t.cell.a - 0.08) < 1e-12);
}

static void check_tiling_wrong(void)
{
    const struct box ten = {0, 0, 10, 10};
    const struct affine one = affine_identity, flat = {1, 1, 1, 1, 0, 0}, no = {NAN, 0, 0, 1, 0, 0};
    struct tiling t;

    CHECK(!tiling_make(&t, &one, ten, 0, 10, true));
    CHECK(!tiling_make(&t, &one, ten, 10, NAN, true));
    CHECK(!tiling_make(&t, &one, ten, INFINITY, 10, true));
    CHECK(!tiling_make(&t, &one, (struct box){0, 0, 0, 10}, 10, 10, true));
    CHECK(!tiling_make(&t, &one, (struct box){0, 0, 1e300, 10}, 10, 10, true));
    CHECK(!tiling_make(&t, &flat, ten, 10, 10, true));
    CHECK(!tiling_make(&t, &no, ten, 10, 10, true));
}

static bool touches(const struct tiling *t, struct pixel_box box, int64_t i, int64_t j)
{
    struct point by = tiling_offset(t, i, j);

    return t->bounds.x0 + by.x < box.x1 && t->bounds.x1 + by.x > box.x0 &&
           t->bounds.y0 + by.y < box.y1 && t->bounds.y1 + by.y > box.y0;
}

// Every cell that touches the box is in the range.
static void check_tiling_range(void)
{
    const struct pixel_box box = {-7, 3, 25, 30};

    for (int round = 0; round < 300; round++) {
        struct affine m = {next_random(-3, 3), next_random(-3, 3),   next_random(-3, 3),
                           next_random(-3, 3), next_random(-20, 20), next_random(-20, 20)};
        struct box bounds = {next_random(-5, 0), next_random(-5, 0), next_random(1, 9),
                             next_random(1, 9)};
        struct tile_range range;
        struct tiling t;
        bool whole = true;

        if (round % 3 == 0)
            m.b = m.c = 0;
        if (round % 3 == 1)
            m.a = m.d = 0;
        if (fabs(m.a * m.d - m.b * m.c) < 0.5)
            continue;
        t = tiling_of(m, bounds, next_random(1, 9), next_random(1, 9), round % 2 == 0);
        CHECK(tiling_range(&t, box, 1 << 20, &range));
        for (int64_t i = -150; i < 150; i++)
            for (int64_t j = -150; j < 150; j++)
                if (touches(&t, box, i, j))
                    whole = whole && i >= range.i0 && i < range.i1 && j >= range.j0 && j < range.j1;
        CHECK(whole);
        CHECK(!tiling_range(&t, box, 1, &range));
    }
}

int main(void)
{
    check_tiling_known();
    check_tiling_wrong();
    check_tiling_range();
    check_ramp();
    check_store();
    check_dither();
    check_known();
    check_length();
    check_count();
    check_reference();
    check_parts();
    check_steps();
    check_wrong();
    printf("coregraphics_paint: %lu checks, 0 failed\n", checks);
    return 0;
}
