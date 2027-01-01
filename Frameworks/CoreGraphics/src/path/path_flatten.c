// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// Curves as lines. The number of lines comes from Wang's bound: a curve of degree d, cut at n
// equal steps of its parameter, is nowhere further from its lines than
// d (d - 1) / 8 * M / n^2, where M is the longest second difference of its control points.
// (G. Wang, "The subdivision method for finding the intersection between two Bezier curves or
// surfaces", 1984.)

#include "path_internal.h"

#include <float.h>

// Beyond this the coefficients of a cubic, up to 8 times its points, could overflow.
#define HUGE_COORDINATE 1e300

static double second_difference(struct point a, struct point b, struct point c, double scale)
{
    double x = a.x * scale - 2 * (b.x * scale) + c.x * scale;
    double y = a.y * scale - 2 * (b.y * scale) + c.y * scale;
    return x * x + y * y;
}

static int line_count(double squared, double factor, double tolerance)
{
    if (squared == 0)
        return 1;
    double lines = sqrt(factor * sqrt(squared) / tolerance);
    // Also where the tolerance is 0 or not a number, and where the squares overflowed.
    if (!(lines < PATH_MAX_SEGMENTS) || !(tolerance > 0))
        return PATH_MAX_SEGMENTS;
    return lines <= 1 ? 1 : (int)ceil(lines);
}

void curve_steps_init(struct curve_steps *steps, const struct curve *curve, double tolerance)
{
    const struct point *p = curve->p;
    steps->curve = *curve;
    steps->huge = false;
    for (int i = 0; i <= curve->degree; i++) {
        if (fabs(p[i].x) > HUGE_COORDINATE || fabs(p[i].y) > HUGE_COORDINATE)
            steps->huge = true;
    }
    // Made smaller, huge points cannot give inf - inf; their squares may be infinite.
    double scale = steps->huge ? 0x1p-10 : 1;
    double squared = second_difference(p[0], p[1], p[2], scale);
    if (curve->degree == 2) {
        steps->count = line_count(squared, 0.25, tolerance);
        steps->a = (struct point){0, 0};
        steps->b = (struct point){p[0].x - 2 * p[1].x + p[2].x, p[0].y - 2 * p[1].y + p[2].y};
        steps->c = (struct point){2 * (p[1].x - p[0].x), 2 * (p[1].y - p[0].y)};
        return;
    }
    double other = second_difference(p[1], p[2], p[3], scale);
    steps->count = line_count(squared > other ? squared : other, 0.75, tolerance);
    steps->a = (struct point){p[3].x - p[0].x + 3 * (p[1].x - p[2].x),
                              p[3].y - p[0].y + 3 * (p[1].y - p[2].y)};
    steps->b =
        (struct point){3 * (p[0].x - 2 * p[1].x + p[2].x), 3 * (p[0].y - 2 * p[1].y + p[2].y)};
    steps->c = (struct point){3 * (p[1].x - p[0].x), 3 * (p[1].y - p[0].y)};
}

static double clamp_finite(double v)
{
    return v > DBL_MAX ? DBL_MAX : v < -DBL_MAX ? -DBL_MAX : v;
}

// By repeated interpolation, which cannot leave the control points' range by more than rounding.
static struct point point_of_huge(const struct curve *curve, double t)
{
    struct point q[4];
    for (int i = 0; i <= curve->degree; i++)
        q[i] = curve->p[i];
    for (int n = curve->degree; n > 0; n--) {
        for (int i = 0; i < n; i++) {
            q[i].x = clamp_finite((1 - t) * q[i].x + t * q[i + 1].x);
            q[i].y = clamp_finite((1 - t) * q[i].y + t * q[i + 1].y);
        }
    }
    return q[0];
}

struct point curve_steps_at(const struct curve_steps *s, double t)
{
    if (s->huge)
        return point_of_huge(&s->curve, t);
    return (struct point){s->curve.p[0].x + t * (s->c.x + t * (s->b.x + t * s->a.x)),
                          s->curve.p[0].y + t * (s->c.y + t * (s->b.y + t * s->a.y))};
}

struct point curve_steps_point(const struct curve_steps *s, int i)
{
    return i < s->count ? curve_steps_at(s, (double)i / s->count) : s->curve.p[s->curve.degree];
}

static bool curve_is_finite(const struct curve *curve)
{
    for (int i = 0; i <= curve->degree; i++) {
        if (!point_is_finite(curve->p[i]))
            return false;
    }
    return true;
}

static bool send_curve(const struct curve *curve, double tolerance, const struct path_sink *sink)
{
    if (!curve_is_finite(curve))
        return sink->line(sink->context, curve->p[curve->degree]);
    struct curve_steps steps;
    curve_steps_init(&steps, curve, tolerance);
    for (int i = 1; i <= steps.count; i++) {
        if (!sink->line(sink->context, curve_steps_point(&steps, i)))
            return false;
    }
    return true;
}

bool path_flatten(const struct path *path, const struct affine *m, double tolerance,
                  const struct path_sink *sink)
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
            more = send_curve(&curve, tolerance, sink);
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
