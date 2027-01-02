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

// The box that grows to what it is given first.
static const struct box box_nothing = {INFINITY, INFINITY, -INFINITY, -INFINITY};

// A coordinate that is not a number changes nothing: every comparison with it is false.
static inline void box_include(struct box *box, struct point p)
{
    box->x0 = p.x < box->x0 ? p.x : box->x0;
    box->y0 = p.y < box->y0 ? p.y : box->y0;
    box->x1 = p.x > box->x1 ? p.x : box->x1;
    box->y1 = p.y > box->y1 ? p.y : box->y1;
}

static inline bool same_point(struct point a, struct point b)
{
    return a.x == b.x && a.y == b.y;
}

// A line (degree 1), or a quadratic (2) or cubic (3) Bezier curve.
struct curve {
    int degree;
    struct point p[4];
};

// The two parts of a curve, before and after `t`.
void curve_split(const struct curve *curve, double t, struct curve *first, struct curve *second);
// The same curve as a cubic. A cubic is returned as it is.
struct curve curve_as_cubic(const struct curve *curve);

// Sends a curve to `line` as path_flatten cuts it, without its start.
bool curve_lines(const struct curve *curve, double tolerance,
                 bool (*line)(void *context, struct point p), void *context);

// ---- walking along a path ----

// Receives each subpath, or each dash of it, as lines and curves that have a length. A function
// returns false to stop.
struct path_pen {
    void *context;
    bool (*begin)(void *context, bool closed);
    // Each piece begins where the last one ended, but for differences that are rounding.
    bool (*piece)(void *context, const struct curve *piece);
    bool (*end)(void *context); // a closed subpath is back at its start
    // A subpath that has an element after its move, or a close, but no length.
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

enum dash_kind {
    DASH_SOLID,   // the pattern counts as none
    DASH_NOTHING, // it has no length, so that nothing is left of a path
    DASH_PATTERN,
};

enum dash_kind dash_pattern_init(struct dash_pattern *pattern, const double *dash, size_t count,
                                 double phase);

// Walks along each subpath, or along its dashes when `pattern` is not NULL. A subpath with a
// point that is not finite, or beyond PATH_TRACE_LIMIT, is left out: squares of its coordinates
// could overflow.
#define PATH_TRACE_LIMIT 1e100
bool path_trace(const struct path *path, const struct dash_pattern *pattern,
                const struct path_pen *pen);

// The unit vector from `a` to `b`. False when there is none.
bool unit_between(struct point a, struct point b, struct point *u);

#endif
