// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// The stroker (ADR-897). It walks along the path, sends the left side of the stroke as it goes
// and keeps the right side, which it sends backwards at the end.
//
// The outline is the sum of a quadrilateral for each step, across its whole width, and a wedge
// on the outer side of each turn. All of them run the same way round, so their windings never
// cancel: the winding is not 0 wherever one of them lies, however tight the curve is.
//
// At the inner side of a turn the quadrilaterals overlap. At a corner of the path the outline
// passes through the corner point between them. Within a curve it takes the point where the two
// inner sides meet, when both steps are long enough to have it: then nothing overlaps, and a
// rasteriser that adds areas gives the curve's inner edge its true coverage.
//
// Where a curve is tighter than half the width, the inner side runs backwards and the normals
// at a step's ends cross each other. Steps there take the curve's own normals for their ends
// (put_tight): far beyond the crossing, a step's own normals would be off by a good part of
// the turn times the width.

#include "path_internal.h"

#include <float.h>
#include <stdlib.h>
#include <string.h>

enum { LEFT = 1, RIGHT = -1 };

// A point of the right side. Two control points come before a cubic's end.
struct side_point {
    struct point p;
    bool control;
};

enum { FIRST_CAPACITY = 128 };

struct stroker {
    const struct affine *m;
    const struct path_sink *sink;
    double half;
    double tolerance; // in the path's space
    double slight;    // a turn is slight from this value of 1 + its cosine
    enum stroke_cap cap;
    enum stroke_join join;
    double miter_limit;

    bool moved;             // the contour has its first point
    struct point last_left; // as sent
    struct side_point *right;
    size_t right_count, right_capacity;

    struct point start, start_tangent;
    bool closed;
    bool stepped;
    struct point first_direction, last_direction;
    double first_length, last_length;
    struct point at;

    struct side_point own[FIRST_CAPACITY]; // `right`, until it is too small
};

static struct point left_of(struct point u)
{
    return (struct point){-u.y, u.x};
}

static struct point negative(struct point u)
{
    return (struct point){-u.x, -u.y};
}

static struct point offset(struct point p, double distance, struct point u)
{
    return (struct point){p.x + distance * u.x, p.y + distance * u.y};
}

static bool same_point(struct point a, struct point b)
{
    return a.x == b.x && a.y == b.y;
}

// ---- output ----

static bool send_point(struct stroker *s, struct point p)
{
    if (!s->moved) {
        s->moved = true;
        s->last_left = p;
        return s->sink->move(s->sink->context, p);
    }
    if (same_point(p, s->last_left))
        return true;
    s->last_left = p;
    return s->sink->line(s->sink->context, p);
}

static bool send_cubic(struct stroker *s, struct point c1, struct point c2, struct point p)
{
    s->last_left = p;
    return s->sink->cubic(s->sink->context, c1, c2, p);
}

static bool send_close(struct stroker *s)
{
    s->moved = false;
    return s->sink->close(s->sink->context);
}

static bool keep_point(struct stroker *s, struct point p, bool control)
{
    if (s->right_count == s->right_capacity) {
        if (s->right_capacity > SIZE_MAX / sizeof *s->right / 2)
            return false;
        size_t capacity = s->right_capacity * 2;
        bool own = s->right == s->own;
        struct side_point *grown = realloc(own ? NULL : s->right, capacity * sizeof *grown);
        if (!grown)
            return false;
        if (own)
            memcpy(grown, s->own, sizeof s->own);
        s->right = grown;
        s->right_capacity = capacity;
    }
    s->right[s->right_count++] = (struct side_point){p, control};
    return true;
}

static bool put_point(struct stroker *s, int side, struct point p)
{
    p = point_map(s->m, p);
    if (side == LEFT)
        return send_point(s, p);
    if (s->right_count > 0 && same_point(s->right[s->right_count - 1].p, p))
        return true;
    return keep_point(s, p, false);
}

static bool put_cubic(struct stroker *s, int side, struct point c1, struct point c2, struct point p)
{
    c1 = point_map(s->m, c1);
    c2 = point_map(s->m, c2);
    p = point_map(s->m, p);
    if (side == LEFT)
        return send_cubic(s, c1, c2, p);
    return keep_point(s, c1, true) && keep_point(s, c2, true) && keep_point(s, p, false);
}

// Sends the right side from its end to its start.
static bool send_right(struct stroker *s)
{
    size_t i = s->right_count;
    if (i == 0)
        return true;
    const struct side_point *q = s->right;
    if (!send_point(s, q[--i].p))
        return false;
    while (i > 0) {
        if (q[i - 1].control) {
            if (!send_cubic(s, q[i - 1].p, q[i - 2].p, q[i - 3].p))
                return false;
            i -= 3;
        }
        else if (!send_point(s, q[--i].p))
            return false;
    }
    s->right_count = 0;
    return true;
}

// ---- arcs ----

// The arc about `centre` from the direction `u`, where the side's last point is, to `v`: at
// most half a turn, counterclockwise when `way` is 1. It is halved until each part is within
// the tolerance, with square roots only, so that every machine gives the same points.
static bool put_arc(struct stroker *s, int side, struct point centre, struct point u,
                    struct point v, double way)
{
    double c = u.x * v.x + u.y * v.y;
    double sine = fmax((u.x * v.y - u.y * v.x) * way, 0);
    int parts = 1;
    double half_c, half_s;
    for (;;) {
        // The root of the sum that does not cancel; the other follows from the sine.
        if (c > 0) {
            half_c = sqrt((1 + c) / 2);
            half_s = sine / (2 * half_c);
        }
        else {
            half_s = sqrt((1 - c) / 2);
            half_c = sine / (2 * half_s);
        }
        bool enough;
        if (s->sink->cubic) {
            // A cubic for a quarter turn is 2.73e-4 of the radius off at most, and the error
            // falls with the sixth power of the angle; (1 - c)^3 falls no faster.
            double e = 1 - c;
            enough = c > -1e-12 && 2.8e-4 * s->half * e * e * e <= s->tolerance;
        }
        else
            enough = s->half * (1 - half_c) <= s->tolerance;
        // The smallest part is half a turn / PATH_MAX_SEGMENTS.
        if (enough || (c > 0 && 1 - c < 4.8e-6))
            break;
        c = half_c;
        sine = half_s;
        parts *= 2;
    }
    double k = 4.0 / 3.0 * (half_s / (1 + half_c)) * way;
    struct point w = u;
    for (int i = 1; i <= parts; i++) {
        struct point next = {w.x * c - w.y * sine * way, w.y * c + w.x * sine * way};
        if (i == parts)
            next = v;
        struct point p = offset(centre, s->half, next);
        if (s->sink->cubic) {
            struct point c1 = {w.x - k * w.y, w.y + k * w.x};
            struct point c2 = {next.x + k * next.y, next.y - k * next.x};
            if (!put_cubic(s, side, offset(centre, s->half, c1), offset(centre, s->half, c2), p))
                return false;
        }
        else if (!put_point(s, side, p))
            return false;
        w = next;
    }
    return true;
}

// ---- turns ----

struct turn {
    double c, s;  // cosine and sine from the first direction to the second
    int outer;    // the side away from which the path turns
    bool slight;  // a mitre and an arc differ by less than the tolerance
    double inner; // how far before and after the point the inner sides meet
};

static struct turn turn_between(const struct stroker *s, struct point d1, struct point d2)
{
    struct turn t;
    t.c = d1.x * d2.x + d1.y * d2.y;
    t.s = d1.x * d2.y - d1.y * d2.x;
    t.outer = t.s > 0 ? RIGHT : LEFT;
    t.slight = t.c > 0 && 1 + t.c >= s->slight;
    t.inner = t.c > 0 ? s->half * fabs(t.s) / (1 + t.c) : INFINITY;
    return t;
}

// The corner where the sides of two steps, moved out by half the width, meet.
static struct point miter_point(const struct stroker *s, struct point p, struct point n1,
                                struct point n2, double c)
{
    struct point sum = {(n1.x + n2.x) / (1 + c), (n1.y + n2.y) / (1 + c)};
    return offset(p, s->half, sum);
}

// Both sides at the point `p`, where the direction changes from `d1` to `d2`. The steps before
// and after it have the given lengths. `corner`: a corner of the path, else a place in a curve.
static bool put_turn(struct stroker *s, struct point p, struct point d1, struct point d2,
                     double length1, double length2, bool corner)
{
    struct turn t = turn_between(s, d1, d2);
    struct point n1 = left_of(d1), n2 = left_of(d2);
    bool fits = t.inner <= length1 / 2 && t.inner <= length2 / 2;
    if (!corner && t.slight && fits && length1 > 0) {
        // Nearly every turn of a curve: one point on each side, opposite each other.
        struct point q = miter_point(s, p, n1, n2, t.c);
        return put_point(s, LEFT, q) &&
               put_point(s, RIGHT, (struct point){2 * p.x - q.x, 2 * p.y - q.y});
    }
    if (t.outer == RIGHT) {
        n1 = negative(n1);
        n2 = negative(n2);
    }
    bool sharp = corner && !t.slight;
    enum stroke_join join = sharp ? s->join : STROKE_JOIN_ROUND;

    // The ratio of mitre length to width is 1 / cos(half the turn) (S1 8.4.3.5). Rounding must
    // not turn a mitre at the limit into a bevel.
    double limit = s->miter_limit;
    bool miter = t.slight;
    if (join == STROKE_JOIN_MITER && limit >= 1 && t.c > -1)
        miter = limit * limit * (1 + t.c) >= 2 * (1 - 1e-12);
    if (miter) {
        struct point q = miter_point(s, p, n1, n2, t.c);
        // Far out, the division by a turn of nearly a half must not overflow.
        if (!point_is_finite(q))
            miter = false;
        // A step of no length, or a tight one, has not led this side to the turn.
        else if ((length1 == 0 && !put_point(s, t.outer, offset(p, s->half, n1))) ||
                 !put_point(s, t.outer, q) ||
                 (length2 == 0 && !put_point(s, t.outer, offset(p, s->half, n2))))
            return false;
    }
    if (!miter) {
        if (!put_point(s, t.outer, offset(p, s->half, n1)))
            return false;
        bool sent = join == STROKE_JOIN_ROUND
                        ? put_arc(s, t.outer, p, n1, n2, t.outer == LEFT ? -1 : 1)
                        : put_point(s, t.outer, offset(p, s->half, n2));
        if (!sent)
            return false;
    }

    if (!sharp && fits)
        return put_point(s, -t.outer, miter_point(s, p, negative(n1), negative(n2), t.c));
    return put_point(s, -t.outer, offset(p, -s->half, n1)) && put_point(s, -t.outer, p) &&
           put_point(s, -t.outer, offset(p, -s->half, n2));
}

// One side where the direction changes from `d1` to `d2` within a curve: it goes from square to
// the one to square to the other.
static bool put_outer_bend(struct stroker *s, int outer, struct point p, struct point d1,
                           struct point d2)
{
    struct turn t = turn_between(s, d1, d2);
    struct point n1 = left_of(d1), n2 = left_of(d2);
    if (outer == RIGHT) {
        n1 = negative(n1);
        n2 = negative(n2);
    }
    if (!put_point(s, outer, offset(p, s->half, n1)))
        return false;
    if (t.slight)
        return put_point(s, outer, miter_point(s, p, n1, n2, t.c)) &&
               put_point(s, outer, offset(p, s->half, n2));
    return put_arc(s, outer, p, n1, n2, t.s < 0 ? -1 : 1);
}

// Both sides where a curve's tangent `tangent` meets its first or last step, which has the
// direction `step`. The stroke is cut square to the tangent, not to the step.
static bool put_bend(struct stroker *s, struct point p, struct point tangent, struct point step,
                     double length, bool at_start)
{
    if (same_point(tangent, step))
        return put_point(s, LEFT, offset(p, s->half, left_of(tangent))) &&
               put_point(s, RIGHT, offset(p, -s->half, left_of(tangent)));
    struct point d1 = at_start ? tangent : step, d2 = at_start ? step : tangent;
    struct turn t = turn_between(s, d1, d2);
    if (!(t.c > 0) || s->half * fabs(t.s) > length / 2)
        return put_turn(s, p, d1, d2, 0, 0, false);
    // The inner side ends where the cut does, and keeps its full distance from the step: the cut
    // alone is nearer to it by the cosine of the turn.
    struct point cut = offset(p, s->half * -t.outer, left_of(tangent));
    struct point full = offset(cut, s->half * (1 - t.c) * -t.outer, left_of(step));
    return put_outer_bend(s, t.outer, p, d1, d2) && put_point(s, -t.outer, at_start ? cut : full) &&
           put_point(s, -t.outer, at_start ? full : cut);
}

// Both sides at a place where the path has no corner. A step of length 0 is a tight one, which
// has the curve's own direction there; the other is cut along that.
static bool put_joint(struct stroker *s, struct point p, struct point d1, struct point d2,
                      double length1, double length2)
{
    if (length1 > 0 && length2 == 0)
        return put_bend(s, p, d2, d1, length1, false);
    if (length1 == 0 && length2 > 0)
        return put_bend(s, p, d1, d2, length2, true);
    return put_turn(s, p, d1, d2, length1, length2, false);
}

// Both sides at the start of an element: the step before it and its tangent, and the same after.
static bool put_corner(struct stroker *s, struct point p, struct point d1, double length1,
                       struct point in, struct point out, struct point d2, double length2)
{
    // No corner when even a side cut short by it stays within the tolerance.
    double c = in.x * out.x + in.y * out.y;
    if (c > 0 && s->half * (1 - c) <= s->tolerance)
        return put_joint(s, p, d1, d2, length1, length2);
    if (!same_point(d1, in)) {
        if (!put_bend(s, p, in, d1, length1, false))
            return false;
        length1 = 0;
    }
    bool bend = !same_point(d2, out);
    if (!put_turn(s, p, in, out, length1, bend ? 0 : length2, true))
        return false;
    return !bend || put_bend(s, p, out, d2, length2, true);
}

// A step of a tight curve, cut along the curve's normals.
struct tight_step {
    struct point start, end; // the curve's directions at the step's ends
    int inner;               // the side to which it turns
    bool crossed;            // the normals cross before they reach the stroke's inner side
    struct point crossing;
};

static bool find_tight(const struct stroker *s, const struct path_step *step,
                       struct tight_step *found)
{
    if (!step->tight)
        return false;
    struct point d0 = path_step_tangent(step, 0), d1 = path_step_tangent(step, 1);
    struct point d = step->direction;
    double c0 = d0.x * d.x + d0.y * d.y, c1 = d1.x * d.x + d1.y * d.y;
    if (!(c0 > 0 && c1 > 0))
        return false; // a cusp; the turns at its ends are round
    double sine = d0.x * d1.y - d0.y * d1.x;
    // Along the normals, from the step to the crossing.
    double far0 = step->length * c1 / fabs(sine), far1 = step->length * c0 / fabs(sine);
    found->start = d0;
    found->end = d1;
    found->inner = sine > 0 ? LEFT : RIGHT;
    found->crossed = far0 < s->half && far1 < s->half;
    if (found->crossed)
        found->crossing = offset(step->from, found->inner * far0, left_of(d0));
    return true;
}

// Beside a crossed step the stroke is two triangles that meet at the crossing. The inner side
// goes round the far one on its own, or its winding would be the other way and cancel what lies
// beneath it.
static bool put_tight(struct stroker *s, const struct path_step *step, const struct tight_step *t)
{
    int inner = t->inner;
    struct point i0 = offset(step->from, inner * s->half, left_of(t->start));
    struct point i1 = offset(step->to, inner * s->half, left_of(t->end));
    if (!put_outer_bend(s, -inner, step->from, t->start, step->direction) ||
        !put_outer_bend(s, -inner, step->to, step->direction, t->end))
        return false;
    if (!t->crossed)
        return put_point(s, inner, i0) && put_point(s, inner, i1);
    return put_point(s, inner, t->crossing) && put_point(s, inner, i1) && put_point(s, inner, i0) &&
           put_point(s, inner, t->crossing);
}

// ---- caps ----

// From one side to the other at an end of the path, outwards along `d`. The last point sent is
// on the left of `d`.
static bool send_cap(struct stroker *s, struct point p, struct point d)
{
    struct point n = left_of(d);
    if (s->cap == STROKE_CAP_ROUND)
        return put_arc(s, LEFT, p, n, negative(n), -1);
    if (s->cap == STROKE_CAP_SQUARE) {
        struct point far = offset(p, s->half, d);
        return put_point(s, LEFT, offset(far, s->half, n)) &&
               put_point(s, LEFT, offset(far, -s->half, n));
    }
    return true;
}

static bool send_dot(struct stroker *s, struct point p, struct point d)
{
    if (s->cap == STROKE_CAP_BUTT)
        return true;
    struct point n = left_of(d);
    return put_point(s, LEFT, offset(p, s->half, n)) && send_cap(s, p, d) &&
           put_point(s, LEFT, offset(p, -s->half, n)) && send_cap(s, p, negative(d)) &&
           send_close(s);
}

// ---- the walk ----

static bool stroke_begin(void *context, struct point p, struct point tangent, bool closed)
{
    struct stroker *s = context;
    s->start = s->at = p;
    s->start_tangent = tangent;
    s->closed = closed;
    s->stepped = false;
    s->moved = false;
    s->right_count = 0;
    return true;
}

static bool stroke_step(void *context, const struct path_step *step)
{
    struct stroker *s = context;
    struct tight_step turned = {.inner = LEFT};
    bool tight = find_tight(s, step, &turned);
    struct point direction = tight ? turned.start : step->direction;
    // No part of such a step is free for the turns at its ends.
    double length = tight ? 0 : step->length;
    bool sent = true;
    if (!s->stepped) {
        s->stepped = true;
        s->first_direction = direction;
        s->first_length = length;
        // The start of a closed subpath is a corner like the others; it comes last.
        if (!s->closed)
            sent = put_bend(s, step->from, s->start_tangent, direction, length, true);
    }
    else if (step->corner)
        sent = put_corner(s, step->from, s->last_direction, s->last_length, step->in, step->out,
                          direction, length);
    else
        sent = put_joint(s, step->from, s->last_direction, direction, s->last_length, length);
    s->last_direction = tight ? turned.end : direction;
    s->last_length = length;
    s->at = step->to;
    return sent && (!tight || put_tight(s, step, &turned));
}

static bool stroke_end(void *context, struct point tangent, bool closed)
{
    struct stroker *s = context;
    if (!s->stepped)
        return send_dot(s, s->start, tangent);
    if (closed)
        return put_corner(s, s->start, s->last_direction, s->last_length, tangent, s->start_tangent,
                          s->first_direction, s->first_length) &&
               send_close(s) && send_right(s) && send_close(s);
    return put_bend(s, s->at, tangent, s->last_direction, s->last_length, false) &&
           send_cap(s, s->at, tangent) && send_right(s) &&
           send_cap(s, s->start, negative(s->start_tangent)) && send_close(s);
}

static bool stroke_dot(void *context, struct point p)
{
    struct stroker *s = context;
    s->moved = false;
    return send_dot(s, p, (struct point){1, 0});
}

bool path_stroke(const struct path *path, const struct stroke_style *style, const struct affine *m,
                 double tolerance, const struct path_sink *sink)
{
    double scale = affine_largest_scale(m);
    if (!(style->width > 0) || !isfinite(style->width) || !isfinite(scale))
        return true;
    struct stroker s;
    s.m = m;
    s.sink = sink;
    s.half = fmin(style->width / 2, PATH_TRACE_LIMIT);
    // A path that `m` maps to a point needs no precision at all, and 0 / 0 is not a number.
    s.tolerance = tolerance > 0 ? tolerance / fmax(scale, DBL_MIN) : 0;
    // From half * (1 / cos(turn / 2) - 1) <= tolerance, the height of a mitre above its arc.
    double k = s.half / (s.half + s.tolerance);
    s.slight = 2 * k * k;
    s.cap = style->cap;
    s.join = style->join;
    s.miter_limit = style->miter_limit;
    s.moved = false;
    s.right = s.own;
    s.right_count = 0;
    s.right_capacity = FIRST_CAPACITY;

    struct dash_pattern pattern;
    bool dashed = dash_pattern_init(&pattern, style->dash, style->dash_count, style->dash_phase);
    struct path_tracer tracer = {&s, stroke_begin, stroke_step, stroke_end, stroke_dot};
    bool sent = path_trace(path, dashed ? &pattern : NULL, s.tolerance, s.half, &tracer);
    if (s.right != s.own)
        free(s.right);
    return sent;
}
