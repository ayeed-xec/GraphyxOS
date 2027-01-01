// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// Host test for the path module: builders against values worked out by hand, flattening against
// dense samples, winding and strokes against slow references written here from their
// definitions, dashes by hand, and failed allocations.

#include <float.h>
#include <limits.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "path/path.h"

#define PI 3.14159265358979323846
#define COUNT(a) (sizeof(a) / sizeof *(a))

// ---- allocation: the module is compiled with realloc and free renamed to these ----

void *path_test_realloc(void *ptr, size_t size);
void path_test_free(void *ptr);

static long allocations_left = -1; // below 0: no limit
static long live_blocks;

void *path_test_realloc(void *ptr, size_t size)
{
    if (allocations_left == 0)
        return NULL;
    if (allocations_left > 0)
        allocations_left--;
    void *grown = realloc(ptr, size);
    if (!ptr && grown)
        live_blocks++;
    return grown;
}

void path_test_free(void *ptr)
{
    if (ptr)
        live_blocks--;
    free(ptr);
}

// ---- checks ----

static unsigned long checks;

#define CHECK(cond)                                                                                \
    do {                                                                                           \
        checks++;                                                                                  \
        if (!(cond)) {                                                                             \
            fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);                        \
            exit(1);                                                                               \
        }                                                                                          \
    } while (0)

static uint64_t rng_state = 1;

static uint32_t next_u32(void)
{
    rng_state += 0x9E3779B97F4A7C15ULL;
    uint64_t z = rng_state;
    z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ULL;
    z = (z ^ (z >> 27)) * 0x94D049BB133111EBULL;
    z ^= z >> 31;
    return (uint32_t)(z >> 32);
}

static double random_in(double low, double high)
{
    return low + (high - low) * (next_u32() / 4294967296.0);
}

static struct point random_point(double low, double high)
{
    double x = random_in(low, high);
    return (struct point){x, random_in(low, high)};
}

// One number a statement: compilers evaluate the parts of an expression in different orders.
static struct point random_grid(uint32_t count, double divisor)
{
    double x = next_u32() % count / divisor;
    return (struct point){x, next_u32() % count / divisor};
}

static bool near(double a, double b, double by)
{
    return fabs(a - b) <= by;
}

static double distance(struct point a, struct point b)
{
    double x = a.x - b.x, y = a.y - b.y;
    return sqrt(x * x + y * y);
}

// The elements as letters, "MLQCZ", and the points, each within `by`.
static bool path_is(const struct path *path, const char *elements, const double *values, double by)
{
    size_t count = strlen(elements);
    bool same = path->element_count == count;
    size_t points = 0;
    for (size_t i = 0; same && i < count; i++) {
        same = "MLQCZ"[path->elements[i]] == elements[i];
        points += path_element_points[path->elements[i]];
    }
    same = same && points == path->point_count;
    for (size_t i = 0; same && i < points; i++)
        same = near(path->points[i].x, values[2 * i], by) &&
               near(path->points[i].y, values[2 * i + 1], by);
    if (!same) {
        fprintf(stderr, "want %s, got ", elements);
        size_t at = 0;
        for (size_t i = 0; i < path->element_count; i++) {
            fprintf(stderr, "%c", "MLQCZ"[path->elements[i]]);
            for (int j = 0; j < path_element_points[path->elements[i]]; j++, at++)
                fprintf(stderr, "(%.17g,%.17g)", path->points[at].x, path->points[at].y);
        }
        fprintf(stderr, "\n");
    }
    return same;
}

#define CHECK_PATH(path, elements, by, ...)                                                        \
    CHECK(path_is((path), (elements), (const double[]){__VA_ARGS__}, (by)))

// ---- builders ----

static void test_elements(void)
{
    struct path p;
    path_init(&p);
    CHECK(!p.has_current && p.element_count == 0);

    // Nothing is added without a current point.
    CHECK(path_line(&p, NULL, 1, 2));
    CHECK(path_quad(&p, NULL, 1, 2, 3, 4));
    CHECK(path_cubic(&p, NULL, 1, 2, 3, 4, 5, 6));
    CHECK(path_arc_to(&p, NULL, 1, 2, 3, 4, 5));
    CHECK(path_close(&p));
    CHECK(p.element_count == 0 && p.point_count == 0 && !p.has_current);

    // x' = 2x + 10, y' = 3y + 20
    struct affine m = {2, 0, 0, 3, 10, 20};
    CHECK(path_move(&p, &m, 1, 1));
    CHECK(path_line(&p, &m, 2, 1));
    CHECK(path_quad(&p, NULL, 1, 2, 3, 4));
    CHECK(path_cubic(&p, &m, 0, 0, 1, 0, 0, 1));
    CHECK(p.current.x == 10 && p.current.y == 23);
    CHECK(path_close(&p));
    CHECK(p.has_current && p.current.x == 12 && p.current.y == 23);
    CHECK(path_close(&p)); // a second close adds nothing
    CHECK_PATH(&p, "MLQCZ", 0, 12, 23, 14, 23, 1, 2, 3, 4, 10, 20, 12, 20, 10, 23);

    // After a close: a move to the closed subpath's start first.
    CHECK(path_line(&p, NULL, 7, 8));
    CHECK_PATH(&p, "MLQCZML", 0, 12, 23, 14, 23, 1, 2, 3, 4, 10, 20, 12, 20, 10, 23, 12, 23, 7, 8);
    CHECK(path_close(&p));
    CHECK(path_move(&p, NULL, 5, 5));
    CHECK(path_move(&p, NULL, 6, 6));
    CHECK(p.element_count == 10 && p.start.x == 6);

    path_reset(&p);
    CHECK(p.element_count == 0 && !p.has_current && p.element_capacity > 0);
    path_destroy(&p);
    CHECK(p.elements == NULL && p.points == NULL && p.point_capacity == 0);
}

static void test_shapes(void)
{
    struct path p;
    path_init(&p);
    CHECK(path_rect(&p, NULL, 1, 2, 10, 20));
    CHECK_PATH(&p, "MLLLZ", 0, 1, 2, 11, 2, 11, 22, 1, 22);
    path_reset(&p);
    CHECK(path_rect(&p, NULL, 11, 22, -10, -20));
    CHECK_PATH(&p, "MLLLZ", 0, 1, 2, 11, 2, 11, 22, 1, 22);
    path_reset(&p);
    struct affine turn = {0, 1, -1, 0, 0, 0}; // (x, y) to (-y, x)
    CHECK(path_rect(&p, &turn, 1, 2, 10, 20));
    CHECK_PATH(&p, "MLLLZ", 0, -2, 1, -2, 11, -22, 11, -22, 1);

    // The control distance of a quarter circle is 4/3 (sqrt(2) - 1) of the radius.
    const double k = 4.0 / 3.0 * (sqrt(2) - 1);
    path_reset(&p);
    CHECK(path_ellipse(&p, NULL, 10, 20, 8, 4)); // centre 14, 22
    const double a = 4 * k, b = 2 * k;
    CHECK_PATH(&p, "MCCCCZ", 1e-14, 18, 22,    //
               18, 22 + b, 14 + a, 24, 14, 24, //
               14 - a, 24, 10, 22 + b, 10, 22, //
               10, 22 - b, 14 - a, 20, 14, 20, //
               14 + a, 20, 18, 22 - b, 18, 22);
    path_reset(&p);
    CHECK(path_ellipse(&p, NULL, 18, 24, -8, -4));
    CHECK(p.points[0].x == 18 && p.points[0].y == 22 && p.points[6].x == 10);

    path_reset(&p);
    CHECK(path_round_rect(&p, NULL, 0, 0, 20, 10, 3, 2));
    const double x = 3 * (1 - k), y = 2 * (1 - k);
    CHECK_PATH(&p, "MLCLCLCLCZ", 1e-14, 3, 0, 17, 0,  //
               20 - x, 0, 20, y, 20, 2, 20, 8,        //
               20, 10 - y, 20 - x, 10, 17, 10, 3, 10, //
               x, 10, 0, 10 - y, 0, 8, 0, 2,          //
               0, y, x, 0, 3, 0);
    path_reset(&p);
    CHECK(path_round_rect(&p, NULL, 0, 0, 20, 10, 99, 99)); // limited to 10 and 5
    CHECK(p.points[0].x == 10 && p.points[1].x == 10 && p.points[4].y == 5 && p.points[5].y == 5);
    path_reset(&p);
    CHECK(path_round_rect(&p, NULL, 0, 0, 20, 10, 0, 5));
    CHECK_PATH(&p, "MLLLZ", 0, 0, 0, 20, 0, 20, 10, 0, 10);
    path_destroy(&p);
}

static void test_arcs(void)
{
    const double k = 4.0 / 3.0 * (sqrt(2) - 1);
    struct path p;
    path_init(&p);

    CHECK(path_arc(&p, NULL, 10, 20, 2, 0, PI / 2, false));
    CHECK_PATH(&p, "MC", 1e-14, 12, 20, 12, 20 + 2 * k, 10 + 2 * k, 22, 10, 22);
    CHECK(p.points[3].x == 10 && p.points[3].y == 22);

    // Clockwise, the same angles are the long way round: down, left, up.
    path_reset(&p);
    CHECK(path_arc(&p, NULL, 0, 0, 1, 0, PI / 2, true));
    CHECK_PATH(&p, "MCCC", 1e-14, 1, 0, //
               1, -k, k, -1, 0, -1,     //
               -k, -1, -1, -k, -1, 0,   //
               -1, k, -k, 1, 0, 1);

    // A current point is joined by a line, and the matrix applies to the arc only.
    struct affine m = {1, 0, 0, -1, 0, 0};
    path_reset(&p);
    CHECK(path_move(&p, NULL, 5, 5));
    CHECK(path_arc(&p, &m, 0, 0, 1, 0, PI / 2, false));
    CHECK_PATH(&p, "MLC", 1e-14, 5, 5, 1, 0, 1, -k, k, -1, 0, -1);

    // A full turn and more: one turn that ends where it starts.
    static const double ends[3] = {2 * PI, 5 * PI, 1e300};
    for (size_t i = 0; i < COUNT(ends); i++) {
        path_reset(&p);
        CHECK(path_arc(&p, NULL, 0, 0, 3, 0, ends[i], false));
        CHECK(p.element_count == 5 && p.points[12].x == 3 && p.points[12].y == 0);
        CHECK(p.points[3].x == 0 && p.points[3].y == 3 && p.points[6].x == -3);
    }
    // The end is taken modulo a turn in the arc's direction.
    path_reset(&p);
    CHECK(path_arc(&p, NULL, 0, 0, 1, PI / 2, 0, false)); // three quarters
    CHECK(p.element_count == 4 && p.points[9].x == 1 && p.points[9].y == 0);
    path_reset(&p);
    CHECK(path_arc(&p, NULL, 0, 0, 1, 1, 1, false));
    CHECK(p.element_count == 1);

    // Half a quarter: the control distance is 4/3 tan(sweep / 4).
    path_reset(&p);
    const double s = sqrt(0.5), q = 4.0 / 3.0 * tan(PI / 16);
    CHECK(path_arc(&p, NULL, 0, 0, 1, 0, PI / 4, false));
    CHECK_PATH(&p, "MC", 1e-15, 1, 0, 1, q, s + q * s, s - q * s, s, s);
    // A quarter and a half.
    path_reset(&p);
    CHECK(path_relative_arc(&p, NULL, 0, 0, 1, PI / 2, -3 * PI / 4));
    CHECK_PATH(&p, "MCC", 1e-15, 0, 1, k, 1, 1, k, 1, 0, 1, -q, s + q * s, -s + q * s, s, -s);
    path_reset(&p);
    CHECK(path_relative_arc(&p, NULL, 0, 0, 1, 0, -7));
    CHECK(p.element_count == 5 && p.points[3].y == -1 && p.points[12].x == 1);

    // Arcs of every size stay on the circle: a quarter's cubic is 2.73e-4 of the radius off.
    bool on_circle = true, ends_right = true, count_right = true;
    for (int i = 0; i < 2000; i++) {
        double start = random_in(-20, 20), sweep = random_in(-6.28, 6.28);
        path_reset(&p);
        on_circle = on_circle && path_relative_arc(&p, NULL, 0, 0, 100, start, sweep);
        for (size_t e = 1; e < p.element_count; e++) {
            const struct point *c = &p.points[(e - 1) * 3];
            for (int j = 0; j <= 16; j++) {
                double t = j / 16.0, r = 1 - t;
                double x = r * r * r * c[0].x + 3 * r * r * t * c[1].x + 3 * r * t * t * c[2].x +
                           t * t * t * c[3].x;
                double y = r * r * r * c[0].y + 3 * r * r * t * c[1].y + 3 * r * t * t * c[2].y +
                           t * t * t * c[3].y;
                on_circle = on_circle && near(sqrt(x * x + y * y), 100, 0.0274);
            }
        }
        ends_right = ends_right && near(p.current.x, 100 * cos(start + sweep), 1e-11) &&
                     near(p.current.y, 100 * sin(start + sweep), 1e-11);
        count_right = count_right && p.element_count == 1 + (size_t)ceil(fabs(sweep) / (PI / 2));
    }
    CHECK(on_circle);
    CHECK(ends_right);
    CHECK(count_right);
    path_destroy(&p);
}

static void test_arc_to(void)
{
    const double k = 4.0 / 3.0 * (sqrt(2) - 1);
    struct path p;
    path_init(&p);
    CHECK(path_move(&p, NULL, 0, 0));
    CHECK(path_arc_to(&p, NULL, 10, 0, 10, 10, 4));
    CHECK_PATH(&p, "MLC", 1e-14, 0, 0, 6, 0, 6 + 4 * k, 0, 10, 4 - 4 * k, 10, 4);
    path_reset(&p);
    CHECK(path_move(&p, NULL, 0, 0));
    CHECK(path_arc_to(&p, NULL, 10, 0, 10, -10, 4));
    CHECK_PATH(&p, "MLC", 1e-14, 0, 0, 6, 0, 6 + 4 * k, 0, 10, -4 + 4 * k, 10, -4);

    // A turn of 120 degrees at (10, 0): radius * tan(60) along both lines, two curves. Under a
    // matrix the current point is mapped back first.
    struct affine m = {2, 0, 0, 2, 1, 1};
    path_reset(&p);
    CHECK(path_move(&p, &m, 0, 0));
    CHECK(path_arc_to(&p, &m, 10, 0, 5, 5 * sqrt(3), 2));
    double t = 2 * sqrt(3);
    CHECK(p.element_count == 4 && p.elements[2] == PATH_CUBIC && p.elements[3] == PATH_CUBIC);
    CHECK(near(p.points[1].x, 1 + 2 * (10 - t), 1e-13) && near(p.points[1].y, 1, 1e-13));
    CHECK(near(p.points[4].x, 1 + 2 * (12 - t), 1e-13) && near(p.points[4].y, 5, 1e-13));
    CHECK(near(p.current.x, 1 + 2 * (10 - t / 2), 1e-13));
    CHECK(near(p.current.y, 1 + 2 * t * sqrt(3) / 2, 1e-13));

    // No such arc: a line to the corner.
    static const double plain[6][5] = {{0, 0, 5, 5, 1},  {5, 0, 5, 0, 1}, {5, 0, 9, 0, 1},
                                       {5, 0, -3, 0, 1}, {5, 0, 5, 5, 0}, {5, 0, 5, 5, NAN}};
    for (size_t i = 0; i < COUNT(plain); i++) {
        const double *v = plain[i];
        path_reset(&p);
        CHECK(path_move(&p, NULL, 0, 0));
        CHECK(path_arc_to(&p, NULL, v[0], v[1], v[2], v[3], v[4]));
        CHECK_PATH(&p, "ML", 0, 0, 0, v[0], v[1]);
    }
    struct affine flat = {1, 1, 1, 1, 0, 0};
    path_reset(&p);
    CHECK(path_move(&p, NULL, 0, 0));
    CHECK(path_arc_to(&p, &flat, 1, 2, 5, 5, 1));
    CHECK_PATH(&p, "ML", 0, 0, 0, 3, 3);
    path_destroy(&p);
}

static void test_copy_append_equal(void)
{
    struct path a, b;
    path_init(&a);
    path_init(&b);
    CHECK(path_equal(&a, &b));
    CHECK(path_copy(&b, &a, NULL) && !b.has_current);
    CHECK(path_rect(&a, NULL, 0, 0, 1, 2));
    CHECK(path_ellipse(&b, NULL, 0, 0, 5, 5));
    CHECK(!path_equal(&a, &b));
    struct affine m = {1, 0, 0, 1, 10, 20};
    CHECK(path_copy(&b, &a, &m));
    CHECK_PATH(&b, "MLLLZ", 0, 10, 20, 11, 20, 11, 22, 10, 22);
    CHECK(b.has_current && b.current.x == 10 && b.current.y == 20);
    CHECK(path_copy(&b, &a, NULL) && path_equal(&a, &b));
    CHECK(path_append(&b, &m, &a));
    CHECK(path_line(&b, NULL, 0, 0)); // goes on from the appended path's start
    CHECK_PATH(&b, "MLLLZMLLLZML", 0, 0, 0, 1, 0, 1, 2, 0, 2, 10, 20, 11, 20, 11, 22, 10, 22, 10,
               20, 0, 0);
    // To itself, both ways.
    CHECK(path_append(&a, &m, &a));
    CHECK_PATH(&a, "MLLLZMLLLZ", 0, 0, 0, 1, 0, 1, 2, 0, 2, 10, 20, 11, 20, 11, 22, 10, 22);
    CHECK(path_copy(&a, &a, &m));
    CHECK(a.points[0].x == 10 && a.points[7].y == 42 && a.start.x == 20);

    // Equal in all but one coordinate, or one element; NaN equals itself.
    CHECK(path_copy(&b, &a, NULL));
    b.points[3].y += 1e-12;
    CHECK(!path_equal(&a, &b));
    path_reset(&a);
    path_reset(&b);
    CHECK(path_move(&a, NULL, NAN, INFINITY) && path_move(&b, NULL, NAN, INFINITY));
    CHECK(path_equal(&a, &b));
    CHECK(path_close(&a));
    CHECK(!path_equal(&a, &b));
    path_destroy(&a);
    path_destroy(&b);
}

static void test_not_finite(void)
{
    struct path p;
    path_init(&p);
    CHECK(path_move(&p, NULL, NAN, 1));
    CHECK(path_line(&p, NULL, INFINITY, 2));
    CHECK(p.point_count == 2 && isnan(p.points[0].x) && isinf(p.points[1].x));
    struct box box;
    CHECK(!path_control_box(&p, &box) && !path_tight_box(&p, &box));
    CHECK(path_line(&p, NULL, 3, 4));
    CHECK(path_control_box(&p, &box) && box.x0 == 3 && box.y1 == 4);
    CHECK(path_winding(&p, NULL, (struct point){2, 2}) == 0);
    path_reset(&p);
    CHECK(path_arc(&p, NULL, 0, 0, 1, 0, NAN, false));
    CHECK(path_arc(&p, NULL, 0, 0, 1, INFINITY, 0, true));
    CHECK(path_arc(&p, NULL, 0, 0, 1, -DBL_MAX, DBL_MAX, false));
    CHECK(path_relative_arc(&p, NULL, 0, 0, NAN, NAN, NAN));
    CHECK(path_rect(&p, NULL, NAN, 0, INFINITY, -INFINITY));
    CHECK(path_round_rect(&p, NULL, 0, 0, NAN, 1, 1, 1));
    path_destroy(&p);
}

// ---- boxes and rectangles ----

static struct point bezier(const struct point *p, int degree, double t)
{
    double r = 1 - t;
    if (degree == 1)
        return (struct point){r * p[0].x + t * p[1].x, r * p[0].y + t * p[1].y};
    if (degree == 2)
        return (struct point){r * r * p[0].x + 2 * r * t * p[1].x + t * t * p[2].x,
                              r * r * p[0].y + 2 * r * t * p[1].y + t * t * p[2].y};
    return (struct point){
        r * r * r * p[0].x + 3 * r * r * t * p[1].x + 3 * r * t * t * p[2].x + t * t * t * p[3].x,
        r * r * r * p[0].y + 3 * r * r * t * p[1].y + 3 * r * t * t * p[2].y + t * t * t * p[3].y};
}

static bool box_is(struct box b, double x0, double y0, double x1, double y1, double by)
{
    return near(b.x0, x0, by) && near(b.y0, y0, by) && near(b.x1, x1, by) && near(b.y1, y1, by);
}

static void test_boxes(void)
{
    struct path p;
    struct box box;
    path_init(&p);
    CHECK(!path_control_box(&p, &box) && !path_tight_box(&p, &box));

    CHECK(path_move(&p, NULL, 0, 0) && path_quad(&p, NULL, 1, 4, 2, 0));
    CHECK(path_control_box(&p, &box) && box_is(box, 0, 0, 2, 4, 0));
    CHECK(path_tight_box(&p, &box) && box_is(box, 0, 0, 2, 2, 0)); // half the control height
    path_reset(&p);
    // y = 3 t (1 - t) 4 is 3 at the middle.
    CHECK(path_move(&p, NULL, 0, 0) && path_cubic(&p, NULL, 0, 4, 8, 4, 8, 0));
    CHECK(path_tight_box(&p, &box) && box_is(box, 0, 0, 8, 3, 1e-15));
    path_reset(&p);
    // x = 3 (1-t)^2 t - 3 (1-t) t^2 = 3t - 9t^2 + 6t^3: extrema at 1/2 -+ sqrt(3)/6, of
    // +- sqrt(3)/6.
    CHECK(path_move(&p, NULL, 0, 0) && path_cubic(&p, NULL, 1, 0, -1, 0, 0, 0));
    CHECK(path_tight_box(&p, &box) && box_is(box, -sqrt(3) / 6, 0, sqrt(3) / 6, 0, 1e-15));
    path_reset(&p);
    CHECK(path_ellipse(&p, NULL, 10, 20, 8, 4));
    CHECK(path_tight_box(&p, &box) && box_is(box, 10, 20, 18, 24, 0));
    path_reset(&p);
    CHECK(path_move(&p, NULL, -1.7e308, 0) &&
          path_cubic(&p, NULL, 1.7e308, 1.7e308, -1.7e308, 0, 1, 1));
    // y = 3 * 1.7e308 (1-t)^2 t, and at t = 1/3 that is 4/9 of 1.7e308.
    CHECK(path_tight_box(&p, &box) && near(box.y1, 4.0 / 9.0 * 1.7e308, 1e295));

    // Random curves: samples lie inside, and close to each side.
    bool holds = true, touches = true;
    for (int i = 0; i < 2000; i++) {
        struct point c[4];
        int degree = 2 + i % 2;
        for (int j = 0; j < 4; j++)
            c[j] = random_point(-50, 50);
        path_reset(&p);
        holds = holds && path_move(&p, NULL, c[0].x, c[0].y);
        holds = holds && (degree == 2 ? path_quad(&p, NULL, c[1].x, c[1].y, c[2].x, c[2].y)
                                      : path_cubic(&p, NULL, c[1].x, c[1].y, c[2].x, c[2].y, c[3].x,
                                                   c[3].y));
        struct box seen = {INFINITY, INFINITY, -INFINITY, -INFINITY};
        for (int j = 0; j <= 400; j++) {
            struct point q = bezier(c, degree, j / 400.0);
            seen = (struct box){fmin(seen.x0, q.x), fmin(seen.y0, q.y), fmax(seen.x1, q.x),
                                fmax(seen.y1, q.y)};
        }
        struct box all;
        holds = holds && path_tight_box(&p, &box) && path_control_box(&p, &all);
        holds = holds && box.x0 <= seen.x0 + 1e-12 && box.y0 <= seen.y0 + 1e-12 &&
                box.x1 >= seen.x1 - 1e-12 && box.y1 >= seen.y1 - 1e-12;
        holds =
            holds && all.x0 <= box.x0 && all.y0 <= box.y0 && all.x1 >= box.x1 && all.y1 >= box.y1;
        // Between samples an extremum rises at most |p''| (1/800)^2 / 2, with |p''| <= 6 * 400.
        touches = touches && box_is(box, seen.x0, seen.y0, seen.x1, seen.y1, 2400 / 640000.0 / 2);
    }
    CHECK(holds);
    CHECK(touches);
    path_destroy(&p);
}

static void add_polygon(struct path *p, const double *v, size_t count, bool close)
{
    bool added = path_move(p, NULL, v[0], v[1]);
    for (size_t i = 1; i < count; i++)
        added = added && path_line(p, NULL, v[2 * i], v[2 * i + 1]);
    CHECK(added && (!close || path_close(p)));
}

static void test_is_rect(void)
{
    static const double square[10] = {1, 2, 4, 2, 4, 6, 1, 6, 1, 2};
    static const double upwards[8] = {4, 6, 4, 2, 1, 2, 1, 6};
    static const double slanted[8] = {0, 0, 4, 1, 4, 5, 0, 4};
    static const double crossed[8] = {0, 0, 4, 4, 4, 0, 0, 4};
    struct path p;
    struct box box;
    path_init(&p);
    CHECK(!path_is_rect(&p, &box));
    add_polygon(&p, square, 4, true);
    CHECK(path_is_rect(&p, &box) && box_is(box, 1, 2, 4, 6, 0) && path_is_rect(&p, NULL));
    CHECK(path_move(&p, NULL, 0, 0) && !path_is_rect(&p, &box));
    path_reset(&p);
    add_polygon(&p, square, 5, false);
    CHECK(path_is_rect(&p, &box) && path_close(&p) && path_is_rect(&p, &box));
    path_reset(&p);
    add_polygon(&p, square, 4, false);
    CHECK(!path_is_rect(&p, &box));
    path_reset(&p);
    add_polygon(&p, square, 3, true);
    CHECK(!path_is_rect(&p, &box));
    path_reset(&p);
    add_polygon(&p, upwards, 4, true);
    CHECK(path_is_rect(&p, &box) && box_is(box, 1, 2, 4, 6, 0));
    path_reset(&p);
    add_polygon(&p, slanted, 4, true);
    CHECK(!path_is_rect(&p, &box));
    path_reset(&p);
    add_polygon(&p, crossed, 4, true);
    CHECK(!path_is_rect(&p, &box));
    path_reset(&p);
    CHECK(path_ellipse(&p, NULL, 0, 0, 1, 1) && !path_is_rect(&p, &box));
    path_reset(&p);
    CHECK(path_rect(&p, NULL, 0, 0, INFINITY, 1) && !path_is_rect(&p, &box));
    path_destroy(&p);
}

// ---- lines collected from a sink ----

struct lines {
    struct point *p;
    bool *starts; // the point is a move
    size_t count, capacity;
    size_t closes;
    size_t stop_after; // calls; 0: never
    size_t calls;
    bool finite;
};

static bool lines_add(struct lines *l, struct point p, bool starts)
{
    if (l->count == l->capacity) {
        l->capacity = l->capacity ? l->capacity * 2 : 1024;
        l->p = realloc(l->p, l->capacity * sizeof *l->p);
        l->starts = realloc(l->starts, l->capacity * sizeof *l->starts);
        if (!l->p || !l->starts)
            abort();
    }
    l->p[l->count] = p;
    l->starts[l->count++] = starts;
    l->finite = l->finite && isfinite(p.x) && isfinite(p.y);
    l->calls++;
    return l->stop_after == 0 || l->calls < l->stop_after;
}

static bool lines_move(void *context, struct point p)
{
    return lines_add(context, p, true);
}

static bool lines_line(void *context, struct point p)
{
    return lines_add(context, p, false);
}

static bool lines_close(void *context)
{
    struct lines *l = context;
    l->closes++;
    l->calls++;
    return l->stop_after == 0 || l->calls < l->stop_after;
}

static struct path_sink lines_sink(struct lines *l)
{
    l->count = l->closes = l->calls = 0;
    l->finite = true;
    return (struct path_sink){l, lines_move, lines_line, NULL, lines_close};
}

static void lines_free(struct lines *l)
{
    free(l->p);
    free(l->starts);
}

// The winding number by the angle-free crossing rule, each contour closed. Only for points that
// are not on an edge.
static int polygon_winding(const struct lines *l, struct point q)
{
    int winding = 0;
    size_t first = 0;
    for (size_t i = 0; i < l->count; i++) {
        if (l->starts[i])
            first = i;
        struct point a = l->p[i];
        struct point b = i + 1 < l->count && !l->starts[i + 1] ? l->p[i + 1] : l->p[first];
        if ((a.y <= q.y) == (b.y <= q.y))
            continue;
        double x = a.x + (q.y - a.y) / (b.y - a.y) * (b.x - a.x);
        if (x > q.x)
            winding += b.y > a.y ? 1 : -1;
    }
    return winding;
}

static double segment_distance(struct point q, struct point a, struct point b)
{
    double dx = b.x - a.x, dy = b.y - a.y, squared = dx * dx + dy * dy;
    double t = squared > 0 ? ((q.x - a.x) * dx + (q.y - a.y) * dy) / squared : 0;
    t = t < 0 ? 0 : t > 1 ? 1 : t;
    return distance(q, (struct point){a.x + t * dx, a.y + t * dy});
}

static double edge_distance(const struct lines *l, struct point q)
{
    double best = INFINITY;
    size_t first = 0;
    for (size_t i = 0; i < l->count; i++) {
        if (l->starts[i])
            first = i;
        struct point b = i + 1 < l->count && !l->starts[i + 1] ? l->p[i + 1] : l->p[first];
        best = fmin(best, segment_distance(q, l->p[i], b));
    }
    return best;
}

// ---- flattening ----

static void test_flatten(void)
{
    struct path p;
    struct lines l = {0};
    path_init(&p);

    // Wang's bound by hand: a quadratic's second difference (0, -8), so n = sqrt(8 / 4 / 0.1)
    // = 4.47, rounded up. y(t) = 8 t (1 - t).
    CHECK(path_move(&p, NULL, 0, 0) && path_quad(&p, NULL, 1, 4, 2, 0) && path_close(&p));
    struct path_sink sink = lines_sink(&l);
    CHECK(path_flatten(&p, NULL, 0.1, &sink));
    CHECK(l.count == 6 && l.closes == 1 && l.starts[0] && !l.starts[5]);
    CHECK(near(l.p[1].x, 0.4, 1e-15) && near(l.p[1].y, 8 * 0.16, 1e-15));
    CHECK(l.p[5].x == 2 && l.p[5].y == 0);
    // After a matrix that doubles, n = sqrt(4 / 0.1) = 6.3.
    struct affine twice = {2, 0, 0, 2, 1, 0};
    sink = lines_sink(&l);
    CHECK(path_flatten(&p, &twice, 0.1, &sink) && l.count == 8 && l.p[7].x == 5);

    // Limits: no tolerance, a straight curve, points that are not finite, huge points.
    static const double none[3] = {0, -1, NAN};
    for (size_t i = 0; i < COUNT(none); i++) {
        sink = lines_sink(&l);
        CHECK(path_flatten(&p, NULL, none[i], &sink) && l.count == 1 + PATH_MAX_SEGMENTS);
    }
    path_reset(&p);
    CHECK(path_move(&p, NULL, 0, 0) && path_cubic(&p, NULL, 1, 1, 2, 2, 3, 3));
    CHECK(path_cubic(&p, NULL, NAN, 1, 2, 2, 3, 3) && path_quad(&p, NULL, INFINITY, 1, 7, 7));
    sink = lines_sink(&l);
    CHECK(path_flatten(&p, NULL, 0.1, &sink) && l.count == 4 && l.p[3].x == 7);
    path_reset(&p);
    CHECK(path_move(&p, NULL, DBL_MAX, -DBL_MAX));
    CHECK(path_cubic(&p, NULL, -DBL_MAX, DBL_MAX, DBL_MAX, DBL_MAX, -DBL_MAX, -DBL_MAX));
    sink = lines_sink(&l);
    CHECK(path_flatten(&p, NULL, 0.1, &sink) && l.finite && l.count == 1 + PATH_MAX_SEGMENTS);

    // The sink stops the sender.
    for (size_t stop = 1; stop < 4; stop++) {
        l.stop_after = stop;
        sink = lines_sink(&l);
        CHECK(!path_flatten(&p, NULL, 0.1, &sink) && l.calls == stop);
    }
    l.stop_after = 0;

    // Random curves: every dense sample is within the tolerance of the line for its parameter,
    // and each line ends on the curve.
    bool within = true, on_curve = true, exact = true;
    for (int i = 0; i < 3000; i++) {
        struct point c[4];
        int degree = 2 + i % 2;
        double size = i % 3 == 0 ? 5 : i % 3 == 1 ? 200 : 5000;
        double tolerance = i % 5 == 0 ? 0.01 : 0.1;
        for (int j = 0; j < 4; j++)
            c[j] = random_point(-size, size);
        path_reset(&p);
        within = within && path_move(&p, NULL, c[0].x, c[0].y);
        within = within && (degree == 2 ? path_quad(&p, NULL, c[1].x, c[1].y, c[2].x, c[2].y)
                                        : path_cubic(&p, NULL, c[1].x, c[1].y, c[2].x, c[2].y,
                                                     c[3].x, c[3].y));
        sink = lines_sink(&l);
        within = within && path_flatten(&p, NULL, tolerance, &sink);
        size_t n = l.count - 1;
        exact = exact && l.p[n].x == c[degree].x && l.p[n].y == c[degree].y;
        for (size_t j = 0; j < n; j++) {
            struct point q = bezier(c, degree, (double)j / (double)n);
            on_curve = on_curve && distance(q, l.p[j]) <= 1e-11 * size;
            for (int k = 1; k < 8; k++) {
                q = bezier(c, degree, ((double)j + k / 8.0) / (double)n);
                within = within && segment_distance(q, l.p[j], l.p[j + 1]) <= tolerance;
            }
        }
    }
    CHECK(within);
    CHECK(on_curve);
    CHECK(exact);

    // Into a path, which is then equal to one built from the same lines.
    path_reset(&p);
    CHECK(path_rect(&p, NULL, 0, 0, 5, 5));
    struct path copy;
    path_init(&copy);
    sink = path_sink_to(&copy);
    CHECK(path_flatten(&p, NULL, 0.1, &sink) && path_equal(&p, &copy));
    CHECK(
        sink.cubic(sink.context, (struct point){1, 2}, (struct point){3, 4}, (struct point){5, 6}));
    path_destroy(&copy);
    path_destroy(&p);
    lines_free(&l);
}

// ---- winding ----

static int winding_at(const struct path *p, double x, double y)
{
    return path_winding(p, NULL, (struct point){x, y});
}

static void test_winding_edges(void)
{
    static const double diamond[8] = {5, 0, 10, 5, 5, 10, 0, 5};
    struct path p;
    path_init(&p);
    CHECK(winding_at(&p, 0, 0) == 0);

    // A rectangle has its minimum edges and corner, and not its maximum ones.
    for (int way = 1; way >= -1; way -= 2) {
        struct affine flip = {way, 0, 0, 1, way > 0 ? 0 : 10, 0};
        path_reset(&p);
        CHECK(path_rect(&p, &flip, 0, 0, 10, 10));
        CHECK(winding_at(&p, 5, 5) == way);
        CHECK(winding_at(&p, 0, 5) == way && winding_at(&p, 5, 0) == way);
        CHECK(winding_at(&p, 10, 5) == 0 && winding_at(&p, 5, 10) == 0);
        CHECK(winding_at(&p, 0, 0) == way && winding_at(&p, 10, 0) == 0);
        CHECK(winding_at(&p, 0, 10) == 0 && winding_at(&p, 10, 10) == 0);
        CHECK(winding_at(&p, -1, 0) == 0 && winding_at(&p, -1, 10) == 0);
    }
    CHECK(path_rect(&p, NULL, 2, 2, 4, 4)); // against the first one, which runs clockwise
    CHECK(winding_at(&p, 3, 3) == 0 && winding_at(&p, 2, 2) == 0 && winding_at(&p, 6, 6) == -1);
    struct affine half = {0.5, 0, 0, 0.5, 0, 0};
    CHECK(path_winding(&p, &half, (struct point){14, 14}) == -1);

    // Sloped edges belong to the side of larger x. The ray passes through two vertices.
    path_reset(&p);
    add_polygon(&p, diamond, 4, false);
    CHECK(winding_at(&p, 5, 5) == 1 && winding_at(&p, -1, 5) == 0 && winding_at(&p, 11, 5) == 0);
    CHECK(winding_at(&p, 2, 3) == 1 && winding_at(&p, 2, 7) == 1);
    CHECK(winding_at(&p, 8, 3) == 0 && winding_at(&p, 8, 7) == 0);
    CHECK(winding_at(&p, 0, 5) == 1 && winding_at(&p, 10, 5) == 0 && winding_at(&p, 5, 10) == 0);
    CHECK(winding_at(&p, 1, 0) == 0 && winding_at(&p, 1, 10) == 0);

    // An ellipse runs vertically at two of its joints and horizontally at the others.
    path_reset(&p);
    CHECK(path_ellipse(&p, NULL, 0, 0, 10, 10));
    CHECK(winding_at(&p, 0, 5) == 1 && winding_at(&p, 5, 0) == 1);
    CHECK(winding_at(&p, 10, 5) == 0 && winding_at(&p, 5, 10) == 0);
    CHECK(winding_at(&p, 4.9, 0) == 0 && winding_at(&p, 5, 5) == 1);

    // The same inside a curve, at the middle of its parameter.
    path_reset(&p);
    CHECK(path_move(&p, NULL, 0, 2) && path_quad(&p, NULL, 2, -2, 4, 2));
    CHECK(winding_at(&p, 2, 0) == 1 && winding_at(&p, 1.9, 0) == 0 && winding_at(&p, 2.1, 0) == 0);
    CHECK(winding_at(&p, 2, 2) == 0 && winding_at(&p, 2, 1.9) == 1);
    path_reset(&p);
    CHECK(path_move(&p, NULL, 0, 0) && path_quad(&p, NULL, 2, 4, 4, 0));
    CHECK(winding_at(&p, 2, 2) == 0 && winding_at(&p, 2, 0) == -1);
    // x = 4t, y = 8t(1-t): (1, 1.5) on the left flank, (3, 1.5) on the right one.
    CHECK(winding_at(&p, 1, 1.5) == -1 && winding_at(&p, 3, 1.5) == 0);
    path_reset(&p);
    CHECK(path_move(&p, NULL, 2, 0) && path_quad(&p, NULL, -2, 2, 2, 4));
    CHECK(winding_at(&p, 0, 2) == -1 && winding_at(&p, 2, 2) == 0);
    path_reset(&p);
    CHECK(path_move(&p, NULL, 0, 0) && path_quad(&p, NULL, 4, 2, 0, 4));
    CHECK(winding_at(&p, 2, 2) == 0 && winding_at(&p, 0, 2) == 1);
    // x = 6t and y = 72 t r^2 - 48 t^2 r + 8 t^3, with r = 1 - t, go up, down and up again; the
    // ray at y = 4 meets the curve three times, once in the middle, where y falls.
    path_reset(&p);
    CHECK(path_move(&p, NULL, 0, 0) && path_cubic(&p, NULL, 2, 24, 4, -16, 6, 8));
    CHECK(path_line(&p, NULL, 6, -20) && path_line(&p, NULL, 0, -20));
    CHECK(winding_at(&p, 3, 4) == 0); // larger x is above the falling curve, outside
    CHECK(winding_at(&p, 3, 3.9) == -1 && winding_at(&p, 3, 4.1) == 0);

    // Far out and very small.
    path_reset(&p);
    CHECK(path_rect(&p, NULL, -1e308, -1e308, 1.7e308, 1.7e308));
    CHECK(winding_at(&p, 0, 0) == 1 && winding_at(&p, 1e308, 0) == 0);
    path_reset(&p);
    CHECK(path_move(&p, NULL, 0, 0) && path_line(&p, NULL, 2e-310, 2e-310));
    CHECK(path_line(&p, NULL, 0, 2e-310));
    CHECK(winding_at(&p, 0.5e-310, 1e-310) == 1 && winding_at(&p, 1.5e-310, 1e-310) == 0);
    CHECK(winding_at(&p, NAN, 0) == 0);
    path_destroy(&p);
}

// Shapes that share all their edges cover a region once: every point, on edges and vertices
// too, belongs to exactly one of them.
static void test_winding_partition(void)
{
    bool once = true, curved = true;
    struct path whole, part;
    path_init(&whole);
    path_init(&part);
    CHECK(path_rect(&whole, NULL, 0, 0, 16, 16));
    static const double corners[10] = {0, 0, 16, 0, 16, 16, 0, 16, 0, 0};
    for (int i = 0; i < 300; i++) {
        double x = next_u32() % 15 + 1, y = next_u32() % 15 + 1;
        for (int q = 0; q <= 18 * 18; q++) {
            struct point at = {q % 19 - 1, q / 19 - 1};
            int sum = 0;
            for (int t = 0; t < 4; t++) {
                path_reset(&part);
                once = once && path_move(&part, NULL, x, y) &&
                       path_line(&part, NULL, corners[2 * t], corners[2 * t + 1]) &&
                       path_line(&part, NULL, corners[2 * t + 2], corners[2 * t + 3]);
                sum += path_winding(&part, NULL, at);
            }
            once = once && sum == path_winding(&whole, NULL, at);
        }
    }
    CHECK(once);
    // Cut in two by a curve from one side to the other. At eighths of the parameter its points
    // are exact doubles and lie on both parts' edge.
    for (int i = 0; i < 4000; i++) {
        struct point c[4];
        int degree = 2 + i % 2;
        for (int j = 0; j < 4; j++)
            c[j] = random_grid(16, 1);
        c[0].y = 0;
        c[degree].y = 16;
        bool built = true;
        struct path other;
        path_init(&other);
        path_reset(&part);
        built = built && path_move(&part, NULL, 0, 0) && path_line(&part, NULL, c[0].x, 0);
        built =
            built && path_move(&other, NULL, 16, 16) && path_line(&other, NULL, c[degree].x, 16);
        if (degree == 2) {
            built = built && path_quad(&part, NULL, c[1].x, c[1].y, c[2].x, c[2].y);
            built = built && path_quad(&other, NULL, c[1].x, c[1].y, c[0].x, c[0].y);
        }
        else {
            built =
                built && path_cubic(&part, NULL, c[1].x, c[1].y, c[2].x, c[2].y, c[3].x, c[3].y);
            built =
                built && path_cubic(&other, NULL, c[2].x, c[2].y, c[1].x, c[1].y, c[0].x, c[0].y);
        }
        built = built && path_line(&part, NULL, 0, 16) && path_line(&other, NULL, 16, 0);
        for (int j = 0; j < 40; j++) {
            struct point at = j < 9 ? bezier(c, degree, j / 8.0) : random_grid(65, 4);
            int sum = path_winding(&part, NULL, at) + path_winding(&other, NULL, at);
            curved = curved && built && sum == path_winding(&whole, NULL, at);
        }
        path_destroy(&other);
    }
    CHECK(curved);
    path_destroy(&whole);
    path_destroy(&part);
}

// Adds a random subpath of lines and curves.
static bool add_random(struct path *p, double size, bool lines_only)
{
    struct point a = random_point(-size, size);
    bool added = path_move(p, NULL, a.x, a.y);
    int count = 1 + (int)(next_u32() % 4);
    for (int i = 0; i < count; i++) {
        struct point b = random_point(-size, size), c = random_point(-size, size);
        a = random_point(-size, size);
        switch (lines_only ? 0 : next_u32() % 3) {
        case 0:
            added = added && path_line(p, NULL, a.x, a.y);
            break;
        case 1:
            added = added && path_quad(p, NULL, b.x, b.y, a.x, a.y);
            break;
        default:
            added = added && path_cubic(p, NULL, b.x, b.y, c.x, c.y, a.x, a.y);
            break;
        }
    }
    if (next_u32() % 2)
        added = added && path_close(p);
    return added;
}

// The path's curves as `steps` lines each, by the sums of Bernstein's polynomials.
static void sample(const struct path *path, int steps, struct lines *l)
{
    const struct point *p = path->points;
    struct point start = {0, 0}, current = {0, 0};
    for (size_t i = 0; i < path->element_count; i++) {
        int n = path_element_points[path->elements[i]];
        if (path->elements[i] == PATH_MOVE)
            lines_add(l, start = current = p[0], true);
        else if (n == 0)
            current = start;
        else {
            struct point c[4] = {current};
            for (int j = 0; j < n; j++)
                c[j + 1] = p[j];
            for (int j = 1; j <= (n == 1 ? 1 : steps); j++)
                lines_add(l, bezier(c, n, n == 1 ? 1 : (double)j / steps), false);
            current = p[n - 1];
        }
        p += n;
    }
}

static void test_winding_random(void)
{
    struct path p;
    struct lines l = {0};
    path_init(&p);
    bool same = true;
    int compared = 0;
    for (int i = 0; i < 300; i++) {
        path_reset(&p);
        for (int j = 0; j < 1 + i % 3; j++)
            same = same && add_random(&p, 50, false);
        lines_sink(&l);
        // Within 0.75 * 400 / 1000^2 of the curve.
        sample(&p, 1000, &l);
        for (int j = 0; j < 60; j++) {
            struct point q = random_point(-55, 55);
            if (edge_distance(&l, q) < 0.0004)
                continue;
            compared++;
            same = same && path_winding(&p, NULL, q) == polygon_winding(&l, q);
        }
    }
    CHECK(same);
    CHECK(compared > 17900);
    path_destroy(&p);
    lines_free(&l);
}

// ---- strokes ----

static struct stroke_style style_of(double width, enum stroke_cap cap, enum stroke_join join)
{
    return (struct stroke_style){.width = width, .cap = cap, .join = join, .miter_limit = 10};
}

// Strokes into an emptied path.
static bool stroke_to(struct path *out, const struct path *p, const struct stroke_style *style)
{
    path_reset(out);
    struct path_sink sink = path_sink_to(out);
    return path_stroke(p, style, NULL, 0.1, &sink);
}

static void test_stroke_by_hand(void)
{
    static const double corner[6] = {0, 0, 10, 0, 10, 10};
    static const double square[8] = {0, 0, 10, 0, 10, 10, 0, 10};
    const double k = 4.0 / 3.0 * (sqrt(2) - 1);
    struct path p, out;
    path_init(&p);
    path_init(&out);

    add_polygon(&p, corner, 2, false);
    struct stroke_style style = style_of(2, STROKE_CAP_BUTT, STROKE_JOIN_MITER);
    CHECK(stroke_to(&out, &p, &style));
    CHECK_PATH(&out, "MLLLZ", 0, 0, 1, 10, 1, 10, -1, 0, -1);
    style.cap = STROKE_CAP_SQUARE;
    CHECK(stroke_to(&out, &p, &style));
    CHECK_PATH(&out, "MLLLLLLLZ", 0, 0, 1, 10, 1, 11, 1, 11, -1, 10, -1, 0, -1, -1, -1, -1, 1);
    style.cap = STROKE_CAP_ROUND;
    CHECK(stroke_to(&out, &p, &style));
    CHECK_PATH(&out, "MLCCLCCZ", 1e-14, 0, 1, 10, 1,                //
               10 + k, 1, 11, k, 11, 0, 11, -k, 10 + k, -1, 10, -1, //
               0, -1, -k, -1, -1, -k, -1, 0, -1, k, -k, 1, 0, 1);

    // A corner: the inner side goes through the corner point.
    path_reset(&p);
    add_polygon(&p, corner, 3, false);
    style = style_of(2, STROKE_CAP_BUTT, STROKE_JOIN_MITER);
    CHECK(stroke_to(&out, &p, &style));
    CHECK_PATH(&out, "MLLLLLLLZ", 0, 0, 1, 10, 1, 10, 0, 9, 0, 9, 10, 11, 10, 11, -1, 0, -1);
    style.join = STROKE_JOIN_BEVEL;
    CHECK(stroke_to(&out, &p, &style));
    CHECK_PATH(&out, "MLLLLLLLLZ", 0, 0, 1, 10, 1, 10, 0, 9, 0, 9, 10, 11, 10, 11, 0, 10, -1, 0,
               -1);
    style.join = STROKE_JOIN_ROUND;
    CHECK(stroke_to(&out, &p, &style));
    CHECK_PATH(&out, "MLLLLLLCLZ", 1e-14, 0, 1, 10, 1, 10, 0, 9, 0, 9, 10, 11, 10, 11, 0, 11, -k,
               10 + k, -1, 10, -1, 0, -1);

    // Closed: an outline for each side, with a join at the start.
    path_reset(&p);
    add_polygon(&p, square, 4, true);
    style.join = STROKE_JOIN_MITER;
    CHECK(stroke_to(&out, &p, &style));
    CHECK_PATH(&out, "MLLLLLLLLLLLZMLLLZ", 0,                                                  //
               10, 1, 10, 0, 9, 0, 9, 10, 10, 10, 10, 9, 0, 9, 0, 10, 1, 10, 1, 0, 0, 0, 0, 1, //
               -1, -1, -1, 11, 11, 11, 11, -1);
    // Only back at the start and not closed: two caps and no join there.
    CHECK(path_move(&p, NULL, 0, 0));
    path_reset(&p);
    add_polygon(&p, square, 4, false);
    CHECK(path_line(&p, NULL, 0, 0) && stroke_to(&out, &p, &style));
    struct box box;
    CHECK(path_control_box(&out, &box) && box_is(box, -1, -1, 11, 11, 0));
    CHECK(path_winding(&out, NULL, (struct point){-0.5, -0.5}) == 0);

    // Coincident points are skipped: the same outline.
    path_reset(&p);
    CHECK(path_move(&p, NULL, 0, 0) && path_line(&p, NULL, 0, 0) && path_line(&p, NULL, 10, 0));
    CHECK(path_cubic(&p, NULL, 10, 0, 10, 0, 10, 0) && path_line(&p, NULL, 10, 1e-13));
    CHECK(path_line(&p, NULL, 10, 10) && stroke_to(&out, &p, &style));
    CHECK_PATH(&out, "MLLLLLLLZ", 1e-12, 0, 1, 10, 1, 10, 0, 9, 0, 9, 10, 11, 10, 11, -1, 0, -1);

    // Back along the same line: the mitre would be endless, so a bevel, here the straight end.
    static const double back[6] = {0, 0, 10, 0, 5, 0};
    path_reset(&p);
    add_polygon(&p, back, 3, false);
    style.miter_limit = INFINITY;
    CHECK(stroke_to(&out, &p, &style));
    CHECK(path_control_box(&out, &box) && box_is(box, 0, -1, 10, 1, 0));
    style.join = STROKE_JOIN_ROUND;
    CHECK(stroke_to(&out, &p, &style));
    CHECK(path_tight_box(&out, &box) && box_is(box, 0, -1, 11, 1, 1e-15));
    path_destroy(&p);
    path_destroy(&out);
}

static void test_miter_limit(void)
{
    // The mitre's length is the width over sin(angle / 2): sqrt(2) at 90 degrees, 2 at 60 and
    // 1 / sin(15) at 30.
    static const double angles[3] = {90, 60, 30};
    struct path p, out;
    struct box box;
    path_init(&p);
    path_init(&out);
    for (size_t i = 0; i < COUNT(angles); i++) {
        double a = angles[i] * PI / 180, ratio = 1 / sin(a / 2);
        // The tip points along +x: the arms leave the origin to the left.
        path_reset(&p);
        CHECK(path_move(&p, NULL, -20 * cos(a / 2), 20 * sin(a / 2)) && path_line(&p, NULL, 0, 0) &&
              path_line(&p, NULL, -20 * cos(a / 2), -20 * sin(a / 2)));
        struct stroke_style style = style_of(2, STROKE_CAP_BUTT, STROKE_JOIN_MITER);
        for (int j = 0; j < 3; j++) {
            style.miter_limit = ratio * (j == 0 ? 1 : j == 1 ? 1 + 1e-9 : 1 - 1e-9);
            CHECK(stroke_to(&out, &p, &style) && path_control_box(&out, &box));
            // The mitre reaches half its length; the bevel lies at sin(angle / 2).
            CHECK(near(box.x1, j < 2 ? ratio : sin(a / 2), 1e-12));
        }
        style.miter_limit = NAN;
        CHECK(stroke_to(&out, &p, &style) && path_control_box(&out, &box));
        CHECK(near(box.x1, sin(a / 2), 1e-12));
    }
    path_destroy(&p);
    path_destroy(&out);
}

static void test_stroke_degenerate(void)
{
    struct path p, out;
    path_init(&p);
    path_init(&out);
    const double k = 4.0 / 3.0 * (sqrt(2) - 1);
    struct stroke_style style = style_of(2, STROKE_CAP_ROUND, STROKE_JOIN_MITER);
    CHECK(path_move(&p, NULL, 5, 5) && stroke_to(&out, &p, &style) && out.element_count == 0);
    for (int i = 0; i < 3; i++) {
        path_reset(&p);
        CHECK(path_move(&p, NULL, 5, 5));
        CHECK(i == 0 ? path_line(&p, NULL, 5, 5)
                     : (i == 1 || path_cubic(&p, NULL, 5, 5, 5, 5, 5, 5)) && path_close(&p));
        style.cap = STROKE_CAP_ROUND;
        CHECK(stroke_to(&out, &p, &style));
        CHECK_PATH(&out, "MCCCCZ", 1e-14, 5, 6, 5 + k, 6, 6, 5 + k, 6, 5, 6, 5 - k, 5 + k, 4, 5, 4,
                   5 - k, 4, 4, 5 - k, 4, 5, 4, 5 + k, 5 - k, 6, 5, 6);
        style.cap = STROKE_CAP_SQUARE;
        CHECK(stroke_to(&out, &p, &style));
        struct box box;
        CHECK(path_control_box(&out, &box) && box_is(box, 4, 4, 6, 6, 0));
        CHECK(path_winding(&out, NULL, (struct point){4.1, 5.9}) == -1);
        style.cap = STROKE_CAP_BUTT;
        CHECK(stroke_to(&out, &p, &style) && out.element_count == 0);
    }
    static const double widths[5] = {0, -1, NAN, INFINITY, -INFINITY};
    path_reset(&p);
    CHECK(path_rect(&p, NULL, 0, 0, 5, 5));
    for (size_t i = 0; i < COUNT(widths); i++) {
        style = style_of(widths[i], STROKE_CAP_ROUND, STROKE_JOIN_ROUND);
        CHECK(stroke_to(&out, &p, &style) && out.element_count == 0);
    }

    // A matrix that flattens the plane to a line or a point, an uneven one, and no tolerance.
    static const struct affine flat[4] = {
        {1, 2, 2, 4, 0, 0}, {0, 0, 0, 0, 3, 3}, {1e-9, 0, 0, 1e9, 0, 0}, {1, 0, 0, 1e-300, 0, 0}};
    struct lines l = {0};
    CHECK(path_move(&p, NULL, 0, 0) && path_cubic(&p, NULL, 10, 10, 0, 10, 10, 0));
    for (int i = 0; i < 8; i++) {
        style = style_of(3, (enum stroke_cap)(i % 3), (enum stroke_join)(i / 3));
        struct path_sink sink = lines_sink(&l);
        CHECK(path_stroke(&p, &style, &flat[i % 4], i < 4 ? 0.1 : 0, &sink));
        CHECK(l.finite && l.closes == 3);
    }
    // Points beyond use, among others: only their subpath is left out.
    CHECK(path_move(&p, NULL, 0, 0) && path_line(&p, NULL, NAN, 5) && path_line(&p, NULL, 1, 1));
    CHECK(path_move(&p, NULL, 0, 0) && path_line(&p, NULL, 1e300, 5));
    struct path_sink sink = lines_sink(&l);
    CHECK(path_stroke(&p, &style, NULL, 0.1, &sink) && l.finite && l.closes == 3);
    lines_free(&l);
    path_destroy(&p);
    path_destroy(&out);
}

// ---- strokes against their definition ----

// A vertex of the densely sampled path, with what the definition needs there.
struct joint {
    struct point p, in, out; // directions of unit length; in or out is missing at an end
    bool has_in, has_out;
    bool corner;       // not within a curve
    struct point next; // the curve's direction at the end of the step from here
};

struct reference {
    struct joint *joints;
    size_t count, capacity;
    struct point end;
};

static struct point unit(struct point a, struct point b)
{
    double length = distance(a, b);
    return (struct point){(b.x - a.x) / length, (b.y - a.y) / length};
}

static void reference_add(struct reference *r, struct joint j)
{
    if (r->count == r->capacity) {
        r->capacity = r->capacity ? 2 * r->capacity : 1024;
        r->joints = realloc(r->joints, r->capacity * sizeof *r->joints);
        if (!r->joints)
            abort();
    }
    r->joints[r->count++] = j;
}

// The unit tangent of a curve, its control points all being apart.
static struct point tangent_at(const struct point *c, int degree, double t)
{
    double r = 1 - t;
    struct point zero = {0, 0}, v;
    if (degree == 1)
        return unit(c[0], c[1]);
    if (degree == 2)
        v = (struct point){r * (c[1].x - c[0].x) + t * (c[2].x - c[1].x),
                           r * (c[1].y - c[0].y) + t * (c[2].y - c[1].y)};
    else
        v = (struct point){
            r * r * (c[1].x - c[0].x) + 2 * r * t * (c[2].x - c[1].x) + t * t * (c[3].x - c[2].x),
            r * r * (c[1].y - c[0].y) + 2 * r * t * (c[2].y - c[1].y) + t * t * (c[3].y - c[2].y)};
    return unit(zero, v);
}

// The curve between two parameters in steps that turn by less than 0.02 and are short.
static void reference_curve(struct reference *r, const struct point *c, int degree, double t0,
                            double t1)
{
    struct point a = tangent_at(c, degree, t0), b = tangent_at(c, degree, t1);
    if (t1 - t0 > 1.0 / 100 || (t1 - t0 > 1e-7 && a.x * b.x + a.y * b.y < cos(0.02))) {
        double t = (t0 + t1) / 2;
        reference_curve(r, c, degree, t0, t);
        reference_curve(r, c, degree, t, t1);
        return;
    }
    r->joints[r->count - 1].next = b;
    reference_add(
        r, (struct joint){
               .p = bezier(c, degree, t1), .in = b, .out = b, .has_in = true, .has_out = true});
}

// One subpath as add_random makes them. A step runs from each joint with has_out to the next.
static void reference_build(struct reference *r, const struct path *path)
{
    r->count = 0;
    const struct point *p = path->points;
    struct point current = p[0];
    bool closed = false;
    reference_add(r, (struct joint){.p = p[0], .corner = true});
    for (size_t i = 0, n = 1; i < path->element_count; i++, p += n) {
        n = path_element_points[path->elements[i]];
        if (path->elements[i] == PATH_MOVE)
            continue;
        struct point c[4] = {current, path->points[0]};
        for (size_t j = 0; j < n; j++)
            c[j + 1] = p[j];
        int degree = n == 0 ? 1 : (int)n;
        closed = closed || n == 0;
        struct joint *first = &r->joints[r->count - 1];
        first->corner = first->has_out = true;
        first->out = tangent_at(c, degree, 0);
        if (degree == 1) {
            first->next = first->out;
            reference_add(r, (struct joint){.p = c[1], .in = unit(c[0], c[1]), .has_in = true});
        }
        else
            reference_curve(r, c, degree, 0, 1);
        r->joints[r->count - 1].has_out = false;
        current = c[degree];
    }
    if (closed) {
        // The end is the start: its turn is counted there.
        struct joint *last = &r->joints[--r->count];
        r->joints[0].in = last->in;
        r->joints[0].has_in = true;
        r->end = last->p;
    }
    else
        r->end = r->joints[r->count - 1].p;
}

static double dot(struct point a, struct point b)
{
    return a.x * b.x + a.y * b.y;
}

static bool in_triangle(struct point q, struct point a, struct point b, struct point c)
{
    double ab = (b.x - a.x) * (q.y - a.y) - (b.y - a.y) * (q.x - a.x);
    double bc = (c.x - b.x) * (q.y - b.y) - (c.y - b.y) * (q.x - b.x);
    double ca = (a.x - c.x) * (q.y - c.y) - (a.y - c.y) * (q.x - c.x);
    return (ab >= 0 && bc >= 0 && ca >= 0) || (ab <= 0 && bc <= 0 && ca <= 0);
}

// Inside one of the corners cut by a line through `q`: also where the sides cross each other.
static bool in_quad(struct point q, struct point a, struct point b, struct point c, struct point d)
{
    const struct point v[5] = {a, b, c, d, a};
    bool inside = false;
    for (int i = 0; i < 4; i++) {
        if ((v[i].y <= q.y) != (v[i + 1].y <= q.y)) {
            double t = (q.y - v[i].y) / (v[i + 1].y - v[i].y);
            inside ^= v[i].x + t * (v[i + 1].x - v[i].x) > q.x;
        }
    }
    return inside;
}

// Whether `q` is painted: beside a step, in the join of a turn or in a cap (S1 8.4.3).
static bool reference_paints(const struct reference *r, const struct stroke_style *style,
                             struct point q)
{
    double half = style->width / 2;
    for (size_t i = 0; i < r->count; i++) {
        const struct joint *j = &r->joints[i];
        struct point v = {q.x - j->p.x, q.y - j->p.y};
        double squared = dot(v, v);
        // Beside a step, between the curve's normals at its ends.
        if (j->has_out) {
            struct point b = i + 1 < r->count ? r->joints[i + 1].p : r->end;
            for (double side = -half; side <= half; side += 2 * half) {
                struct point a1 = {j->p.x - side * j->out.y, j->p.y + side * j->out.x};
                struct point b1 = {b.x - side * j->next.y, b.y + side * j->next.x};
                if (in_quad(q, j->p, b, b1, a1))
                    return true;
            }
        }
        if (!j->has_in || !j->has_out) {
            struct point d = j->has_in ? j->in : (struct point){-j->out.x, -j->out.y};
            double along = dot(v, d);
            if (style->cap == STROKE_CAP_ROUND && along >= 0 && squared <= half * half)
                return true;
            if (style->cap == STROKE_CAP_SQUARE && along >= 0 && along <= half &&
                fabs(d.x * v.y - d.y * v.x) <= half)
                return true;
            continue;
        }
        if (squared > half * half * 200 || dot(v, j->in) < -half || dot(v, j->out) > half)
            continue;
        if (!j->corner || style->join == STROKE_JOIN_ROUND) {
            if (squared <= half * half && dot(v, j->in) >= 0 && dot(v, j->out) <= 0)
                return true;
            continue;
        }
        double cross = j->in.x * j->out.y - j->in.y * j->out.x;
        double side = cross > 0 ? -half : half; // of the left normal
        struct point a = {j->p.x - j->in.y * side, j->p.y + j->in.x * side};
        struct point b = {j->p.x - j->out.y * side, j->p.y + j->out.x * side};
        if (in_triangle(q, j->p, a, b))
            return true;
        double ratio = 1 / sqrt((1 + dot(j->in, j->out)) / 2);
        if (style->join == STROKE_JOIN_MITER && ratio <= style->miter_limit) {
            // Where the two outer sides, moved on, meet.
            double on = half * fabs(cross) / (1 + dot(j->in, j->out));
            struct point tip = {a.x + j->in.x * on, a.y + j->in.y * on};
            if (in_triangle(q, a, tip, b))
                return true;
        }
    }
    return false;
}

static void test_stroke_against_definition(void)
{
    struct path p, curved;
    struct lines l = {0};
    struct reference r = {0};
    path_init(&p);
    path_init(&curved);
    bool sent = true, one_way = true, counts = true;
    int wrong = 0, wrong_curved = 0, inside = 0;
    for (int i = 0; i < 700; i++) {
        path_reset(&p);
        sent = sent && add_random(&p, 50, i % 4 == 0);
        double width = i % 5 == 0 ? random_in(40, 120) : random_in(0.5, 20);
        uint32_t ends = next_u32();
        struct stroke_style style =
            style_of(width, (enum stroke_cap)(ends % 3), (enum stroke_join)(ends / 3 % 3));
        style.miter_limit = random_in(1, 6);
        struct affine m = {.tx = 3, .ty = 4};
        m.a = random_in(0.2, 2);
        m.b = random_in(-1, 1);
        m.c = random_in(-1, 1);
        m.d = random_in(0.2, 2);
        if (i % 3)
            m = affine_identity;
        double det = m.a * m.d - m.b * m.c;
        if (fabs(det) < 0.05)
            m = affine_identity, det = 1;
        double tolerance = 0.1;
        struct path_sink sink = lines_sink(&l);
        sent = sent && path_stroke(&p, &style, &m, tolerance, &sink);
        bool closed = p.elements[p.element_count - 1] == PATH_CLOSE;
        counts = counts && l.closes == (closed ? 2 : 1) && l.finite;
        path_reset(&curved);
        sink = path_sink_to(&curved);
        sent = sent && path_stroke(&p, &style, &m, tolerance, &sink);
        reference_build(&r, &p);

        // The reference's own steps cut off up to 60 * 0.02^2 / 8 = 0.003, stretched by 2.3, or
        // 0.03 where the curve is straight enough to have only 100 steps.
        double band = tolerance + 0.03;
        for (int j = 0; j < 120; j++) {
            struct point u = random_point(-50 - style.width, 50 + style.width);
            if (j % 2) {
                // Half of the points near the edge of the stroke, where errors show.
                const struct joint *at = &r.joints[next_u32() % r.count];
                double angle = random_in(0, 2 * PI), far = style.width / 2 + random_in(-1, 1);
                u = (struct point){at->p.x + far * cos(angle), at->p.y + far * sin(angle)};
            }
            struct point q = affine_apply(&m, u);
            bool painted = reference_paints(&r, &style, u);
            inside += painted;
            int winding = polygon_winding(&l, q);
            // Left side forwards, right side backwards: everything runs the same way round.
            one_way = one_way && (det > 0 ? winding <= 0 : winding >= 0);
            bool bad = (winding != 0) != painted;
            bool bad_curved = (path_winding(&curved, NULL, q) != 0) != painted;
            for (int k = 0; (bad || bad_curved) && k < 48; k++) {
                // Near the boundary of the definition's set either answer is right.
                double x = band * (1 + k % 2) / 2 * cos(k * PI / 24);
                double y = band * (1 + k % 2) / 2 * sin(k * PI / 24);
                struct point w = {u.x + (m.d * x - m.c * y) / det, u.y + (m.a * y - m.b * x) / det};
                if (reference_paints(&r, &style, w) != painted)
                    bad = bad_curved = false;
            }
            if (bad || bad_curved)
                fprintf(stderr, "path %d point %g,%g: painted %d winding %d\n", i, q.x, q.y,
                        painted, winding);
            wrong += bad;
            wrong_curved += bad_curved;
        }
    }
    CHECK(sent);
    CHECK(counts);
    CHECK(one_way);
    CHECK(wrong == 0);
    CHECK(wrong_curved == 0);
    CHECK(inside > 20000);
    free(r.joints);
    lines_free(&l);
    path_destroy(&p);
    path_destroy(&curved);
}

static double area(const struct lines *l)
{
    double sum = 0;
    size_t first = 0;
    for (size_t i = 0; i < l->count; i++) {
        if (l->starts[i])
            first = i;
        struct point a = l->p[i];
        struct point b = i + 1 < l->count && !l->starts[i + 1] ? l->p[i + 1] : l->p[first];
        sum += a.x * b.y - a.y * b.x;
    }
    return sum / 2;
}

// A circle's stroke paints each point once (ADR-897): the areas the outline goes round add up
// to the ring's. And a stroke wider than the circle leaves no hole.
static void test_stroke_circle(void)
{
    struct path p;
    struct lines l = {0};
    path_init(&p);
    for (int join = 0; join < 3; join++) {
        path_reset(&p);
        CHECK(path_ellipse(&p, NULL, -50, -50, 100, 100));
        struct stroke_style style = style_of(20, STROKE_CAP_BUTT, (enum stroke_join)join);
        struct path_sink sink = lines_sink(&l);
        CHECK(path_stroke(&p, &style, NULL, 0.1, &sink));
        CHECK(near(-area(&l), 2 * PI * 50 * 20, 0.1 * 2 * 2 * PI * 50));
        double least = INFINITY, most = 0;
        for (size_t i = 0; i < l.count; i++) {
            double far = distance(l.p[i], (struct point){0, 0});
            least = fmin(least, far);
            most = fmax(most, far);
        }
        CHECK(near(least, 40, 0.1) && near(most, 60, 0.1)); // no spikes and no notches
        style.width = 140;
        sink = lines_sink(&l);
        CHECK(path_stroke(&p, &style, NULL, 0.1, &sink));
        bool filled = true;
        for (int i = 0; i < 5000; i++) {
            struct point q = random_point(-125, 125);
            double far = distance(q, (struct point){0, 0});
            if (fabs(far - 120) > 0.13)
                filled = filled && (polygon_winding(&l, q) != 0) == (far < 120);
        }
        CHECK(filled);
    }
    path_destroy(&p);
    lines_free(&l);
}

// ---- dashes ----

static bool dash_to(struct path *out, const struct path *p, const double *dash, size_t count,
                    double phase)
{
    path_reset(out);
    struct path_sink sink = path_sink_to(out);
    return path_dash(p, dash, count, phase, NULL, 0.1, &sink);
}

#define DASH(...) (const double[]){__VA_ARGS__}, COUNT(((const double[]){__VA_ARGS__}))

static void test_dash(void)
{
    static const double line[6] = {0, 0, 10, 0, 10, 10};
    static const double square[8] = {0, 0, 10, 0, 10, 10, 0, 10};
    struct path p, out;
    path_init(&p);
    path_init(&out);
    add_polygon(&p, line, 2, false);
    CHECK(dash_to(&out, &p, DASH(3, 2), 0));
    CHECK_PATH(&out, "MLML", 1e-14, 0, 0, 3, 0, 5, 0, 8, 0); // none of no length at 10
    CHECK(dash_to(&out, &p, DASH(3, 2), 1));
    CHECK_PATH(&out, "MLMLML", 1e-14, 0, 0, 2, 0, 4, 0, 7, 0, 9, 0, 10, 0);
    CHECK(dash_to(&out, &p, DASH(3, 2), 501));
    CHECK_PATH(&out, "MLMLML", 1e-14, 0, 0, 2, 0, 4, 0, 7, 0, 9, 0, 10, 0);
    CHECK(dash_to(&out, &p, DASH(3, 2), -1));
    CHECK_PATH(&out, "MLML", 1e-14, 1, 0, 4, 0, 6, 0, 9, 0);
    CHECK(dash_to(&out, &p, DASH(4), 0)); // one length for dashes and gaps
    CHECK_PATH(&out, "MLML", 1e-14, 0, 0, 4, 0, 8, 0, 10, 0);
    CHECK(dash_to(&out, &p, DASH(4), 5));
    CHECK_PATH(&out, "ML", 1e-14, 3, 0, 7, 0);
    CHECK(dash_to(&out, &p, DASH(1, 2, 3), 0)); // 1 on, 2 off, 3 on, 1 off, 2 on, 3 off
    CHECK_PATH(&out, "MLMLML", 1e-14, 0, 0, 1, 0, 3, 0, 6, 0, 7, 0, 9, 0);
    CHECK(dash_to(&out, &p, DASH(0, 5), 0)); // points, the last one at the end
    CHECK_PATH(&out, "MLMLML", 1e-14, 0, 0, 0, 0, 5, 0, 5, 0, 10, 0, 10, 0);
    struct affine m = {0, 2, -2, 0, 1, 1};
    path_reset(&out);
    struct path_sink sink = path_sink_to(&out);
    CHECK(path_dash(&p, DASH(3, 2), 0, &m, 0.1, &sink)); // lengths before the matrix
    CHECK_PATH(&out, "MLML", 1e-14, 1, 1, 1, 7, 1, 11, 1, 17);

    // Round a corner; then each subpath starts the pattern anew.
    CHECK(path_line(&p, NULL, 10, 10) && path_move(&p, NULL, 0, 50) && path_line(&p, NULL, 5, 50));
    CHECK(dash_to(&out, &p, DASH(4, 4), 0));
    CHECK_PATH(&out, "MLMLLMLML", 1e-14, 0, 0, 4, 0, 8, 0, 10, 0, 10, 2, 10, 6, 10, 10, 0, 50, 4,
               50);

    // A closed subpath: a dash over the start is one piece.
    path_reset(&p);
    add_polygon(&p, square, 4, true);
    CHECK(dash_to(&out, &p, DASH(15, 5), 0));
    CHECK_PATH(&out, "MLLMLL", 1e-14, 10, 10, 0, 10, 0, 5, 0, 0, 10, 0, 10, 5);
    CHECK(dash_to(&out, &p, DASH(15, 5), 5));
    CHECK_PATH(&out, "MLLMLL", 1e-14, 10, 5, 10, 10, 0, 10, 0, 5, 0, 0, 10, 0);
    struct stroke_style style = style_of(2, STROKE_CAP_BUTT, STROKE_JOIN_MITER);
    style.dash = (const double[]){15, 5};
    style.dash_count = 2;
    style.dash_phase = 5;
    CHECK(stroke_to(&out, &p, &style));
    // 15 to 30, then 35 to 50 with its join at the start
    CHECK_PATH(&out, "MLLLLLLLZMLLLLLLLZ", 1e-14,                      //
               9, 5, 9, 10, 10, 10, 10, 9, 0, 9, 0, 11, 11, 11, 11, 5, //
               1, 5, 1, 0, 0, 0, 0, 1, 10, 1, 10, -1, -1, -1, -1, 5);
    // Longer than the subpath, or just as long: closed, with a join everywhere.
    CHECK(dash_to(&out, &p, DASH(100, 5), 0));
    CHECK_PATH(&out, "MLLLLZ", 0, 0, 0, 10, 0, 10, 10, 0, 10, 0, 0);
    CHECK(dash_to(&out, &p, DASH(40, 5), 0) && out.element_count == 6);
    CHECK(dash_to(&out, &p, DASH(0, 5), 0) && out.element_count == 16); // 8 points, none twice
    CHECK(dash_to(&out, &p, DASH(0, 5), 2.5) && out.element_count == 16);
    CHECK(dash_to(&out, &p, DASH(5, 100), 102)); // 3 to 8
    CHECK_PATH(&out, "ML", 1e-14, 3, 0, 8, 0);

    // A point among dashes has the path's direction: a square cap is turned with it.
    path_reset(&p);
    CHECK(path_move(&p, NULL, 0, 0) && path_line(&p, NULL, 30, 40));
    style = style_of(2, STROKE_CAP_SQUARE, STROKE_JOIN_MITER);
    style.dash = (const double[]){0, 25};
    style.dash_count = 2;
    style.dash_phase = 1; // at 24 and 49
    CHECK(stroke_to(&out, &p, &style));
    // Centres (14.4, 19.2) and (29.4, 39.2); corners at +-(0.6, 0.8) +-(-0.8, 0.6).
    CHECK_PATH(&out, "MLLLLLZMLLLLLZ", 1e-14,                                      //
               13.6, 19.8, 14.2, 20.6, 15.8, 19.4, 15.2, 18.6, 14.6, 17.8, 13, 19, //
               28.6, 39.8, 29.2, 40.6, 30.8, 39.4, 30.2, 38.6, 29.6, 37.8, 28, 39);

    // Patterns that count as none send the path as path_flatten does.
    path_reset(&p);
    add_polygon(&p, square, 4, true);
    static const double bad[5][2] = {{0, 0}, {-1, 2}, {NAN, 1}, {INFINITY, 1}, {DBL_MAX, DBL_MAX}};
    for (size_t i = 0; i < COUNT(bad); i++)
        CHECK(dash_to(&out, &p, bad[i], 2, 0) && path_equal(&p, &out));
    CHECK(dash_to(&out, &p, NULL, 2, 0) && path_equal(&p, &out));
    CHECK(dash_to(&out, &p, bad[0], 0, 0) && path_equal(&p, &out));
    CHECK(dash_to(&out, &p, DASH(5, 5), NAN)); // as phase 0
    CHECK_PATH(&out, "MLMLMLML", 1e-14, 10, 0, 10, 5, 10, 10, 5, 10, 0, 10, 0, 5, 0, 0, 5, 0);
    path_destroy(&p);
    path_destroy(&out);
}

static void test_dash_curves(void)
{
    // A circle of radius 100 under {10, 10}: dashes at 20 i to 20 i + 10 along it. The cubics'
    // own error makes their length differ from the circle's by less than 2e-4 of it.
    struct path p;
    struct lines l = {0};
    path_init(&p);
    CHECK(path_ellipse(&p, NULL, -100, -100, 200, 200));
    struct path_sink sink = lines_sink(&l);
    CHECK(path_dash(&p, DASH(10, 10), 0, NULL, 0.1, &sink));
    bool placed = true;
    size_t dashes = 0;
    for (size_t i = 0; i < l.count; i++) {
        bool last = i + 1 == l.count || l.starts[i + 1];
        if (l.starts[i] || last) {
            // The dash at 620 goes on over the start, as one piece with the first.
            double along = dashes == 30 && last ? 10 : 20 * (double)dashes + (last ? 30 : 20);
            struct point want = {100 * cos(along / 100), 100 * sin(along / 100)};
            placed = placed && distance(want, l.p[i]) < 0.15;
        }
        dashes += last;
    }
    CHECK(placed);
    CHECK(dashes == 31);

    // Stroked 20 wide, the ends of the dashes are square to the circle.
    struct stroke_style style = style_of(20, STROKE_CAP_BUTT, STROKE_JOIN_MITER);
    style.dash = (const double[]){10, 10};
    style.dash_count = 2;
    sink = lines_sink(&l);
    CHECK(path_stroke(&p, &style, NULL, 0.1, &sink));
    bool painted = true;
    for (int i = 0; i < 20000; i++) {
        double a = random_in(0.01, 6.1), r = random_in(85, 115);
        double along = fmod(a * 100, 20);
        double edge = fmin(fmin(along, fabs(along - 10)), 20 - along) * r / 100;
        if (edge < 0.2 || fabs(fabs(r - 100) - 10) < 0.13)
            continue;
        bool want = along < 10 && fabs(r - 100) < 10;
        struct point q = {r * cos(a), r * sin(a)};
        painted = painted && (polygon_winding(&l, q) != 0) == want;
    }
    CHECK(painted);

    // A million dashes, then the rest in one piece.
    path_reset(&p);
    CHECK(path_move(&p, NULL, 0, 0) && path_line(&p, NULL, 3000000, 0));
    sink = lines_sink(&l);
    CHECK(path_dash(&p, DASH(1, 1), 0, NULL, 0.1, &sink));
    CHECK(l.count == 2 * 1000001);
    CHECK(near(l.p[l.count - 2].x, 2000000, 1e-3) && l.p[l.count - 1].x == 3000000);
    path_destroy(&p);
    lines_free(&l);
}

// For lines, a dashed stroke is the stroke of the dashes: joins, caps and all.
static void test_dashed_stroke(void)
{
    struct path p, dashes, direct, twice;
    path_init(&p);
    path_init(&dashes);
    path_init(&direct);
    path_init(&twice);
    bool built = true, same = true;
    for (int i = 0; i < 500; i++) {
        path_reset(&p);
        built = built && add_random(&p, 50, true);
        if (p.element_count < 4)
            continue; // one line and a close turn by exactly a half, to either side
        double dash[3];
        size_t count = i % 2 ? 3 : 2;
        for (size_t j = 0; j < 3; j++)
            dash[j] = random_in(1, i % 2 ? 20 : 80);
        struct stroke_style style =
            style_of(4, (enum stroke_cap)(i % 3), (enum stroke_join)(i / 3 % 3));
        built = built && dash_to(&dashes, &p, dash, count, i);
        built = built && stroke_to(&twice, &dashes, &style);
        style.dash = dash;
        style.dash_count = count;
        style.dash_phase = i;
        built = built && stroke_to(&direct, &p, &style);
        same = same && direct.element_count == twice.element_count &&
               direct.point_count == twice.point_count &&
               memcmp(direct.elements, twice.elements, direct.element_count) == 0;
        for (size_t j = 0; same && j < direct.point_count; j++)
            same = distance(direct.points[j], twice.points[j]) < 1e-9;
    }
    CHECK(built);
    CHECK(same);
    path_destroy(&p);
    path_destroy(&dashes);
    path_destroy(&direct);
    path_destroy(&twice);
}

// ---- failed allocation ----

static bool build(struct path *p, int which)
{
    switch (which) {
    case 0:
        return path_move(p, NULL, 1, 2);
    case 1:
        return path_line(p, NULL, 1, 2);
    case 2:
        return path_quad(p, NULL, 1, 2, 3, 4);
    case 3:
        return path_cubic(p, NULL, 1, 2, 3, 4, 5, 6);
    case 4:
        return path_close(p);
    case 5:
        return path_rect(p, NULL, 1, 2, 3, 4);
    case 6:
        return path_ellipse(p, NULL, 1, 2, 3, 4);
    case 7:
        return path_round_rect(p, NULL, 1, 2, 30, 40, 3, 4);
    case 8:
        return path_arc(p, NULL, 1, 2, 3, 0, 6, false);
    case 9:
        return path_relative_arc(p, NULL, 1, 2, 3, 0, 6);
    case 10:
        return path_arc_to(p, NULL, 50, 2, 3, 40, 6);
    default:
        return path_append(p, NULL, p);
    }
}

static void test_failed_allocation(void)
{
    // Before each call the path is filled with lines until the next element needs memory for its
    // element byte, for its point, or both; then the first or second allocation fails.
    bool unchanged = true, recovers = true, failed_once = false;
    long before = live_blocks;
    for (int which = 0; which < 12; which++) {
        for (size_t fill = 1; fill < 40; fill++) {
            for (long allowed = 0; allowed < 2; allowed++) {
                struct path p, copy;
                path_init(&p);
                path_init(&copy);
                bool built = path_move(&p, NULL, 0, 0);
                for (size_t i = 0; i < fill; i++)
                    built = built && path_line(&p, NULL, (double)i, 1);
                built = built && (fill % 3 || path_close(&p)) && path_copy(&copy, &p, NULL);
                struct path saved = p;
                allocations_left = allowed;
                bool done = build(&p, which);
                allocations_left = -1;
                if (!done) {
                    failed_once = true;
                    unchanged = unchanged && built && path_equal(&p, &copy) &&
                                p.current.x == saved.current.x && p.current.y == saved.current.y &&
                                p.start.x == saved.start.x && p.has_current == saved.has_current;
                    recovers = recovers && build(&p, which) && build(&copy, which) &&
                               path_equal(&p, &copy);
                }
                path_destroy(&p);
                path_destroy(&copy);
            }
        }
    }
    CHECK(failed_once);
    CHECK(unchanged);
    CHECK(recovers);

    struct path p, to;
    path_init(&p);
    path_init(&to);
    CHECK(path_rect(&to, NULL, 0, 0, 1, 1));
    for (int i = 0; i < 500; i++)
        CHECK(path_ellipse(&p, NULL, i, i, 50, 50));
    allocations_left = 0;
    CHECK(!path_copy(&to, &p, NULL));
    allocations_left = -1;
    CHECK_PATH(&to, "MLLLZ", 0, 0, 0, 1, 0, 1, 1, 0, 1);

    // The right side of a long stroke needs memory. Without it, or when the sink stops, at any
    // call, nothing is left behind.
    path_reset(&p);
    CHECK(path_move(&p, NULL, 0, 0));
    for (int i = 1; i < 1000; i++)
        CHECK(path_line(&p, NULL, i, i % 2));
    struct stroke_style style = style_of(0.1, STROKE_CAP_ROUND, STROKE_JOIN_ROUND);
    struct lines l = {0};
    long blocks = live_blocks;
    for (long allowed = 0; allowed < 3; allowed++) {
        struct path_sink sink = lines_sink(&l);
        allocations_left = allowed;
        CHECK(!path_stroke(&p, &style, NULL, 0.1, &sink));
        allocations_left = -1;
        CHECK(live_blocks == blocks);
    }
    struct path_sink sink = lines_sink(&l);
    CHECK(path_stroke(&p, &style, NULL, 0.1, &sink) && live_blocks == blocks);
    size_t all = l.calls;
    bool stops = true;
    for (size_t stop = 1; stop <= all; stop += 1 + stop / 20) {
        l.stop_after = stop;
        sink = lines_sink(&l);
        stops = stops && !path_stroke(&p, &style, NULL, 0.1, &sink) && l.calls == stop &&
                live_blocks == blocks;
    }
    CHECK(stops);
    // Flattening and dashing allocate nothing.
    allocations_left = 0;
    l.stop_after = 0;
    sink = lines_sink(&l);
    CHECK(path_flatten(&p, NULL, 0.1, &sink) && path_dash(&p, DASH(1, 1), 0, NULL, 0.1, &sink));
    allocations_left = -1;
    lines_free(&l);
    path_destroy(&p);
    path_destroy(&to);
    CHECK(live_blocks == before);
}

int main(void)
{
    test_elements();
    test_shapes();
    test_arcs();
    test_arc_to();
    test_copy_append_equal();
    test_not_finite();
    test_boxes();
    test_is_rect();
    test_flatten();
    test_winding_edges();
    test_winding_partition();
    test_winding_random();
    test_stroke_by_hand();
    test_miter_limit();
    test_stroke_degenerate();
    test_stroke_against_definition();
    test_stroke_circle();
    test_dash();
    test_dash_curves();
    test_dashed_stroke();
    test_failed_allocation();
    CHECK(live_blocks == 0);
    printf("coregraphics_path: %lu checks, 0 failed\n", checks);
    return 0;
}
