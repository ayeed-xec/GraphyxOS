// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// Curves as lines, in the two ways that macOS has: for drawing each curve is halved where it bends
// (coregraphics/fill:circle, coregraphics/stroke:curve), and a flattened copy of a path has equal
// steps of the parameter (coregraphics/path:flatten).
//
// Both use the second differences of a cubic's control points, p0 - 2 p1 + p2 and p1 - 2 p2 + p3.
// Cut at n equal steps, the curve is nowhere further from its lines than 3/4 of the longer one
// over n^2. (G. Wang, "The subdivision method for finding the intersection between two Bezier
// curves or surfaces", 1984.)

#include "path_internal.h"

#include <float.h>

// Beyond this the differences of a cubic, up to 24 times its points, could overflow.
#define HUGE_COORDINATE 1e300

// Halvings of one curve: PATH_MAX_SEGMENTS lines.
enum { MAX_DEPTH = 10 };

static double mix(double a, double b, double t)
{
    return a * (1 - t) + b * t;
}

void curve_split(const struct curve *curve, double t, struct curve *first, struct curve *second)
{
    int degree = curve->degree;
    struct point q[4] = {curve->p[0], curve->p[1], curve->p[2], curve->p[3]};
    first->degree = second->degree = degree;
    first->p[0] = q[0];
    second->p[degree] = q[degree];
    for (int n = degree; n > 0; n--) {
        for (int i = 0; i < n; i++)
            q[i] = (struct point){mix(q[i].x, q[i + 1].x, t), mix(q[i].y, q[i + 1].y, t)};
        first->p[degree - n + 1] = q[0];
        second->p[n - 1] = q[n - 1];
    }
}

static double third_of(double end, double control)
{
    const double between = control - end;
    if (isfinite(between))
        return end + 2.0 / 3.0 * between;
    return end / 3 + 2.0 / 3.0 * control; // of both signs and too far apart for a difference
}

static struct point third_to(struct point end, struct point control)
{
    return (struct point){third_of(end.x, control.x), third_of(end.y, control.y)};
}

struct curve curve_as_cubic(const struct curve *curve)
{
    const struct point *p = curve->p;
    if (curve->degree == 3)
        return *curve;
    return (struct curve){3, {p[0], third_to(p[0], p[1]), third_to(p[2], p[1]), p[2]}};
}

static bool curve_is_finite(const struct curve *curve)
{
    for (int i = 0; i <= curve->degree; i++) {
        if (!point_is_finite(curve->p[i]))
            return false;
    }
    return true;
}

// A quarter of a - 2 b + c, which no finite points make overflow. Its digits are the same.
static inline struct point bend(struct point a, struct point b, struct point c)
{
    return (struct point){a.x / 4 - b.x / 2 + c.x / 4, a.y / 4 - b.y / 2 + c.y / 4};
}

// ---- for drawing ----

// A part of a cubic that waits to be sent.
struct part {
    struct point p[4];
    int depth;
};

static inline bool is_flat(const struct point p[4], double tolerance)
{
    struct point a = bend(p[0], p[1], p[2]), b = bend(p[1], p[2], p[3]);
    tolerance /= 4;
    return !(fabs(a.x) > tolerance || fabs(a.y) > tolerance || fabs(b.x) > tolerance ||
             fabs(b.y) > tolerance);
}

// Whether all of it is on one side of what can be drawn: then its chord is as good.
static inline bool is_out_of_reach(const struct point p[4])
{
    const double far = PATH_REACH;
    return (p[0].x > far && p[1].x > far && p[2].x > far && p[3].x > far) ||
           (p[0].x < -far && p[1].x < -far && p[2].x < -far && p[3].x < -far) ||
           (p[0].y > far && p[1].y > far && p[2].y > far && p[3].y > far) ||
           (p[0].y < -far && p[1].y < -far && p[2].y < -far && p[3].y < -far);
}

static inline struct point middle(struct point a, struct point b)
{
    return (struct point){a.x / 2 + b.x / 2, a.y / 2 + b.y / 2};
}

static bool send_halves(const struct curve *cubic, double tolerance,
                        bool (*line)(void *context, struct point p), void *context)
{
    // The second halves still to be sent, the next one last.
    struct part waiting[MAX_DEPTH + 1];
    int count = 0;
    struct point p0 = cubic->p[0], p1 = cubic->p[1], p2 = cubic->p[2], p3 = cubic->p[3];
    int depth = 0;
    for (;;) {
        while (depth < MAX_DEPTH) {
            const struct point p[4] = {p0, p1, p2, p3};
            if (is_flat(p, tolerance) || is_out_of_reach(p))
                break;
            struct point a = middle(p0, p1), b = middle(p1, p2), c = middle(p2, p3);
            struct point ab = middle(a, b), bc = middle(b, c), m = middle(ab, bc);
            waiting[count++] = (struct part){{m, bc, c, p3}, ++depth};
            p1 = a;
            p2 = ab;
            p3 = m;
        }
        if (!line(context, p3))
            return false;
        if (count == 0)
            return true;
        const struct part *next = &waiting[--count];
        p0 = next->p[0];
        p1 = next->p[1];
        p2 = next->p[2];
        p3 = next->p[3];
        depth = next->depth;
    }
}

bool curve_lines(const struct curve *curve, double tolerance,
                 bool (*line)(void *context, struct point p), void *context)
{
    if (!curve_is_finite(curve))
        return line(context, curve->p[curve->degree]);
    struct curve cubic = curve_as_cubic(curve);
    return send_halves(&cubic, tolerance, line, context);
}

// ---- for a copy ----

// 2^k lines, each at most `threshold` from the curve, and at most PATH_MAX_SEGMENTS.
static int even_count(const struct curve *curve, double threshold)
{
    struct curve cubic = curve_as_cubic(curve);
    struct point a = bend(cubic.p[0], cubic.p[1], cubic.p[2]);
    struct point b = bend(cubic.p[1], cubic.p[2], cubic.p[3]);
    double far = 0.75 * fmax(hypot(a.x, a.y), hypot(b.x, b.y));
    int count = 1;
    threshold = fabs(threshold) / 4; // as the bends are
    while (count < PATH_MAX_SEGMENTS && far > threshold) {
        count *= 2;
        far /= 4;
    }
    return count;
}

static double clamp_finite(double v)
{
    return v > DBL_MAX ? DBL_MAX : v < -DBL_MAX ? -DBL_MAX : v;
}

// One coordinate of a cubic and its differences from step to step.
struct stepper {
    double at, d1, d2, d3;
};

// The differences of one step over the whole curve, which are then halved. This order gives the
// last digits that macOS has.
static struct stepper stepper_init(double p0, double p1, double p2, double p3, int count)
{
    double a = (p3 - p0) + 3 * (p1 - p2), b = 3 * (p0 - 2 * p1 + p2), c = 3 * (p1 - p0);
    struct stepper s = {p0, a + b + c, 6 * a + 2 * b, 6 * a};
    for (; count > 1; count /= 2) {
        s.d3 /= 8;
        s.d2 = s.d2 / 4 - s.d3;
        s.d1 = (s.d1 - s.d2) / 2;
    }
    return s;
}

static double stepper_next(struct stepper *s)
{
    s->at += s->d1;
    s->d1 += s->d2;
    s->d2 += s->d3;
    return s->at;
}

static bool send_evenly(const struct curve *curve, double threshold, const struct path_sink *sink)
{
    struct point end = curve->p[curve->degree];
    if (!curve_is_finite(curve))
        return sink->line(sink->context, end);
    struct curve c = curve_as_cubic(curve);
    int count = even_count(curve, threshold);
    double size = 1;
    for (int i = 0; i < 4; i++) {
        if (fabs(c.p[i].x) > HUGE_COORDINATE || fabs(c.p[i].y) > HUGE_COORDINATE)
            size = 0x1p-10;
    }
    for (int i = 0; i < 4; i++)
        c.p[i] = (struct point){c.p[i].x * size, c.p[i].y * size};
    struct stepper x = stepper_init(c.p[0].x, c.p[1].x, c.p[2].x, c.p[3].x, count);
    struct stepper y = stepper_init(c.p[0].y, c.p[1].y, c.p[2].y, c.p[3].y, count);
    for (int i = 1; i < count; i++) {
        struct point p = {stepper_next(&x), stepper_next(&y)};
        p = (struct point){clamp_finite(p.x / size), clamp_finite(p.y / size)};
        if (!sink->line(sink->context, p))
            return false;
    }
    return sink->line(sink->context, end);
}

// ---- a path as lines ----

static bool send_path(const struct path *path, const struct affine *m, double tolerance,
                      bool evenly, const struct path_sink *sink)
{
    const struct point *p = path->points;
    struct point start = {0, 0}, current = {0, 0};
    for (size_t i = 0; i < path->element_count; i++) {
        enum path_element element = path->elements[i];
        struct curve curve = {.p = {current}};
        int points = path_element_points[element];
        for (int j = 0; j < points; j++)
            curve.p[j + 1] = point_map(m, *p++);
        bool more = true;
        switch (element) {
        case PATH_MOVE:
            start = curve.p[1];
            more = sink->move(sink->context, start);
            break;
        case PATH_LINE:
            more = sink->line(sink->context, curve.p[1]);
            break;
        case PATH_QUAD:
        case PATH_CUBIC:
            curve.degree = points;
            more = evenly ? send_evenly(&curve, tolerance, sink)
                          : curve_lines(&curve, tolerance, sink->line, sink->context);
            break;
        case PATH_CLOSE:
            more = sink->close(sink->context);
            break;
        }
        if (!more)
            return false;
        current = element == PATH_CLOSE ? start : curve.p[points];
    }
    return true;
}

bool path_flatten(const struct path *path, const struct affine *m, double tolerance,
                  const struct path_sink *sink)
{
    return send_path(path, m, tolerance, false, sink);
}

bool path_flatten_evenly(const struct path *path, double threshold, const struct path_sink *sink)
{
    return send_path(path, NULL, threshold, true, sink);
}
