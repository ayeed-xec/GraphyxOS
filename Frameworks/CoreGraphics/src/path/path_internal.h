// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// What the files of this module share: curves, their lines, and the walk along a path that the
// stroker and the dasher are built on.

#ifndef PATH_INTERNAL_H
#define PATH_INTERNAL_H

#include <math.h>

#include "path.h"

static inline bool point_is_finite(struct point p)
{
    return isfinite(p.x) && isfinite(p.y);
}

static inline struct point point_map(const struct affine *m, struct point p)
{
    return m ? affine_apply(m, p) : p;
}

// A quadratic (degree 2) or cubic (degree 3) Bezier curve.
struct curve {
    int degree;
    struct point p[4];
};

// A curve cut into `count` lines at equal steps of its parameter.
struct curve_steps {
    struct curve curve;
    struct point a, b, c; // p[0] + t (c + t (b + t a))
    int count;
    bool huge; // the coefficients may overflow
};

void curve_steps_init(struct curve_steps *steps, const struct curve *curve, double tolerance);
// The end of line `i`, 1 to count. The last one is the curve's end exactly.
struct point curve_steps_point(const struct curve_steps *steps, int i);
// The curve at any parameter between 0 and 1.
struct point curve_steps_at(const struct curve_steps *steps, double t);

// ---- walking along a path ----

// One straight piece of a flattened path.
struct path_step {
    struct point from, to;
    struct point direction; // of unit length
    double length;
    // The step starts a new element. `in` and `out` are the tangents before and after that
    // point; they differ from the steps' own directions beside a curve.
    bool corner;
    struct point in, out;
    const struct curve_steps *curve; // NULL for a line
    double t0, t1;                   // the curve's parameter at `from` and `to`
    bool tight;                      // the curve may be tighter here than half the stroke's width
};

// The direction of the curve itself, of unit length, at a fraction of the step: a dash is cut
// square to the curve and not to the step.
struct point path_step_tangent(const struct path_step *step, double f);

// Receives a path as steps. A function returns false to stop.
struct path_tracer {
    void *context;
    bool (*begin)(void *context, struct point p, struct point tangent, bool closed);
    bool (*step)(void *context, const struct path_step *step);
    // A closed piece has returned to its start.
    bool (*end)(void *context, struct point tangent, bool closed);
    // A subpath that has no length.
    bool (*dot)(void *context, struct point p);
};

// A dash pattern and the place in it where each subpath starts.
struct dash_pattern {
    const double *lengths;
    size_t count;
    size_t first;       // index into `lengths`
    double first_left;  // what is left of that one
    bool first_is_dash; // and not a gap
};

// False when the pattern counts as none.
bool dash_pattern_init(struct dash_pattern *pattern, const double *dash, size_t count,
                       double phase);

// Walks along each subpath, or along its dashes when `pattern` is not NULL. `half` is half the
// width of a stroke, or 0: steps far below it are joined to the next, and a
// curve is cut finer where the stroke is wider than the curve is round. A subpath with a point
// that is not finite, or beyond PATH_TRACE_LIMIT, is left out: squares of its coordinates could
// overflow.
#define PATH_TRACE_LIMIT 1e100
bool path_trace(const struct path *path, const struct dash_pattern *pattern, double tolerance,
                double half, const struct path_tracer *tracer);

// The largest factor by which `m` stretches a length. 1 for NULL.
double affine_largest_scale(const struct affine *m);

#endif
