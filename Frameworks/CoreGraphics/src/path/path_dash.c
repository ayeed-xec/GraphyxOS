// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// The walk along a path as straight steps, and the dasher, which passes on those parts of the
// walk that a dash covers.

#include "path_internal.h"

// More dashes than this in one subpath: the rest is solid.
#define MAX_DASHES 1000000

// A step as good as nothing: smaller than the rounding of the lengths added up so far.
#define LENGTH_ROUNDING 1e-12

double affine_largest_scale(const struct affine *m)
{
    if (!m)
        return 1;
    // The larger singular value of the 2 by 2 part.
    double half_sum = (m->a * m->a + m->b * m->b + m->c * m->c + m->d * m->d) / 2;
    double half_difference = (m->a * m->a + m->b * m->b - m->c * m->c - m->d * m->d) / 2;
    double mixed = m->a * m->c + m->b * m->d;
    return sqrt(half_sum + sqrt(half_difference * half_difference + mixed * mixed));
}

// ---- walking ----

// The elements of one subpath after its move, and their points.
struct subpath {
    const uint8_t *elements;
    size_t count;
    const struct point *points;
    struct point start;
    bool closed;
};

struct walker {
    const struct path_tracer *tracer;
    double tolerance, half;
    bool closed;
    bool begun;
    struct point at;  // the end of the last step
    struct point in;  // the tangent there
    struct point out; // the tangent at the start of this element
    bool fresh;       // no step of this element yet
    int halvings;     // that this curve may still have
};

static bool within_limit(struct point p)
{
    return fabs(p.x) <= PATH_TRACE_LIMIT && fabs(p.y) <= PATH_TRACE_LIMIT;
}

static bool walk_to(struct walker *w, struct point to, const struct curve_steps *curve, double *t0,
                    double t1, bool tight)
{
    struct point d = {to.x - w->at.x, to.y - w->at.y};
    double length = sqrt(d.x * d.x + d.y * d.y);
    // Steps far below the width are noise, as between an arc's end and the point it closes to,
    // and so are differences near the rounding of the coordinates: they have a direction that
    // means nothing and would turn into a mitre.
    double least = w->half > 0 ? fmax(w->half * 1e-9, 1e-14 * (fabs(to.x) + fabs(to.y))) : 0;
    if (!(length > least))
        return true;
    const struct path_tracer *tracer = w->tracer;
    struct path_step step = {.from = w->at,
                             .to = to,
                             .direction = {d.x / length, d.y / length},
                             .length = length,
                             .corner = w->fresh && w->begun,
                             .in = w->in,
                             .out = curve ? w->out : (struct point){d.x / length, d.y / length},
                             .curve = curve,
                             .t0 = *t0,
                             .t1 = t1,
                             .tight = tight};
    if (!w->begun && !tracer->begin(tracer->context, w->at, step.out, w->closed))
        return false;
    w->begun = true;
    w->fresh = false;
    w->at = to;
    w->in = step.direction;
    *t0 = t1;
    return tracer->step(tracer->context, &step);
}

static bool walk_line(struct walker *w, struct point to)
{
    double t0 = 0;
    w->fresh = true;
    return walk_to(w, to, NULL, &t0, 1, false);
}

// The unit tangent at an end of a curve: towards the first control point that is not, but for
// rounding, the end itself. `toward` is 1 at the start and -1 at the end.
static bool end_tangent(const struct curve *curve, int toward, struct point *tangent)
{
    const struct point *end = toward > 0 ? &curve->p[0] : &curve->p[curve->degree];
    double longest = 0;
    struct point d[3];
    double lengths[3];
    for (int i = 0; i < curve->degree; i++) {
        const struct point *q = end + toward * (i + 1);
        d[i] = (struct point){(q->x - end->x) * toward, (q->y - end->y) * toward};
        lengths[i] = sqrt(d[i].x * d[i].x + d[i].y * d[i].y);
        longest = fmax(longest, lengths[i]);
    }
    for (int i = 0; i < curve->degree; i++) {
        if (lengths[i] > 1e-9 * longest) {
            *tangent = (struct point){d[i].x / lengths[i], d[i].y / lengths[i]};
            return true;
        }
    }
    return false;
}

static struct point derivative_at(const struct curve_steps *s, double t)
{
    return (struct point){s->c.x + t * (2 * s->b.x + t * 3 * s->a.x),
                          s->c.y + t * (2 * s->b.y + t * 3 * s->a.y)};
}

struct point path_step_tangent(const struct path_step *step, double f)
{
    if (!step->curve)
        return step->direction;
    double t = f <= 0 ? step->t0 : f >= 1 ? step->t1 : step->t0 + (step->t1 - step->t0) * f;
    struct point tangent;
    if (t <= 0 || t >= 1)
        return end_tangent(&step->curve->curve, t <= 0 ? 1 : -1, &tangent) ? tangent
                                                                           : step->direction;
    struct point v = derivative_at(step->curve, t);
    double length = sqrt(v.x * v.x + v.y * v.y);
    // At a cusp the derivative vanishes and has no direction.
    if (!(length * (step->t1 - step->t0) > 1e-9 * step->length))
        return step->direction;
    return (struct point){v.x / length, v.y / length};
}

// Whether the curve between two parameters may be rounder than half the width, so that the
// normals of the stroke cross each other. Written without a root or a division, because nearly
// every step of every curve is told apart here.
static bool may_cross(const struct walker *w, const struct curve_steps *steps, double t0, double t1,
                      struct point to)
{
    struct point v0 = derivative_at(steps, t0), v1 = derivative_at(steps, t1);
    struct point d = {to.x - w->at.x, to.y - w->at.y};
    double turned = w->half * (v0.x * v1.y - v0.y * v1.x);
    double squares = (v0.x * v0.x + v0.y * v0.y) * (v1.x * v1.x + v1.y * v1.y);
    bool ahead = v0.x * v1.x + v0.y * v1.y > 0;
    return !ahead || 4 * turned * turned >= (d.x * d.x + d.y * d.y) * squares;
}

// Wang's bound knows nothing of the width. A tight place is halved until the turn within a step
// moves the stroke's sides by less than half the tolerance, since both sides and the steps
// themselves are off there; a cusp, which stays one, 12 times. The limit for the whole curve is
// for curves so small beside their coordinates that rounding gives their direction.
static bool walk_part(struct walker *w, const struct curve_steps *steps, double *t0, double t1,
                      struct point to, int depth)
{
    bool tight = w->half > 0 && may_cross(w, steps, *t0, t1, to);
    if (tight && depth < 12 && w->halvings > 0) {
        struct path_step whole = {.curve = steps, .t0 = *t0, .t1 = t1, .direction = {1, 0}};
        struct point a = path_step_tangent(&whole, 0), b = path_step_tangent(&whole, 1);
        double half_cosine = sqrt(fmax(1 + a.x * b.x + a.y * b.y, 0) / 2);
        // As an arc of the stroker, never finer than half a turn / PATH_MAX_SEGMENTS.
        if (w->half * (1 - half_cosine) > w->tolerance / 2 && 1 - half_cosine > 1.2e-6) {
            double t = (*t0 + t1) / 2;
            w->halvings--;
            return walk_part(w, steps, t0, t, curve_steps_at(steps, t), depth + 1) &&
                   walk_part(w, steps, t0, t1, to, depth + 1);
        }
    }
    return walk_to(w, to, steps, t0, t1, tight);
}

static bool walk_curve(struct walker *w, const struct curve *curve)
{
    struct point in;
    if (!end_tangent(curve, 1, &w->out) || !end_tangent(curve, -1, &in))
        return true; // all its points are one
    struct curve_steps steps;
    curve_steps_init(&steps, curve, w->tolerance);
    double t0 = 0;
    w->fresh = true;
    w->halvings = PATH_MAX_SEGMENTS;
    for (int i = 1; i <= steps.count; i++) {
        double t1 = (double)i / steps.count;
        if (!walk_part(w, &steps, &t0, t1, curve_steps_point(&steps, i), 0))
            return false;
    }
    if (!w->fresh)
        w->in = in;
    return true;
}

static bool walk_subpath(const struct subpath *s, double tolerance, double half,
                         const struct path_tracer *tracer)
{
    struct walker w = {.tracer = tracer,
                       .tolerance = tolerance,
                       .half = half,
                       .closed = s->closed,
                       .at = s->start};
    struct point current = s->start; // `at` may lag behind it by a step too short to take
    const struct point *p = s->points;
    for (size_t i = 0; i < s->count; i++) {
        int points = path_element_points[s->elements[i]];
        struct curve curve = {.degree = points, .p = {current}};
        bool line = points == 1;
        for (int j = 0; j < points; j++) {
            curve.p[j + 1] = p[j];
            line = line || !within_limit(p[j]);
        }
        p += points;
        current = curve.p[points];
        if (!(line ? walk_line(&w, current) : walk_curve(&w, &curve)))
            return false;
    }
    if (s->closed && !walk_line(&w, s->start))
        return false;
    if (!w.begun)
        return tracer->dot(tracer->context, s->start);
    return tracer->end(tracer->context, w.in, s->closed);
}

// ---- dashing ----

bool dash_pattern_init(struct dash_pattern *pattern, const double *dash, size_t count, double phase)
{
    if (!dash || count == 0)
        return false;
    double sum = 0;
    for (size_t i = 0; i < count; i++) {
        if (!(dash[i] >= 0) || !isfinite(dash[i]))
            return false;
        sum += dash[i];
    }
    // An odd number of lengths: the second time round, dashes and gaps change places.
    double period = count % 2 ? 2 * sum : sum;
    if (!(sum > 0) || !isfinite(period))
        return false;
    double left = isfinite(phase) ? fmod(phase, period) : 0;
    if (left < 0)
        left += period;
    *pattern = (struct dash_pattern){dash, count, 0, dash[0], true};
    for (size_t round = 0; round < 2; round++) {
        for (size_t i = 0; i < count; i++) {
            // A length of 0 is met when the phase is exactly there.
            if (left < dash[i] || (left == 0 && dash[i] == 0)) {
                pattern->first = i;
                pattern->first_left = dash[i] - left;
                pattern->first_is_dash = (round * count + i) % 2 == 0;
                return true;
            }
            left -= dash[i];
        }
    }
    return true; // rounding led past the end, which is the beginning again
}

struct dasher {
    const struct dash_pattern *pattern;
    const struct path_tracer *tracer; // gets the dashes

    size_t index;
    double left; // of this dash or gap
    bool is_dash;
    bool begun; // `tracer` has been given the start of this dash
    int dashes;
    double travelled;
    struct point at;
    struct point start_tangent;
    bool closed;

    // On a closed subpath that starts inside a dash, that dash is passed over at first. At the
    // end the walk starts again and stops after it, so that a dash which reaches the end goes
    // on through the start.
    bool silent;
    double covered; // where that dash ended, when it was the end of a step
    bool again;
    bool stopped;
    bool join; // the next step goes on from the end of the subpath
    struct point join_in;
};

static void dasher_rewind(struct dasher *d)
{
    d->index = d->pattern->first;
    d->left = d->pattern->first_left;
    d->is_dash = d->pattern->first_is_dash;
    d->travelled = 0;
    d->dashes = 0;
}

static bool dash_is_point(const struct dasher *d)
{
    return d->is_dash && d->pattern->lengths[d->index] == 0;
}

static bool dasher_begin(void *context, struct point p, struct point tangent, bool closed)
{
    struct dasher *d = context;
    d->start_tangent = tangent;
    if (d->again)
        return true;
    dasher_rewind(d);
    d->at = p;
    d->closed = closed;
    d->begun = false;
    d->covered = -1;
    d->silent = closed && d->is_dash && d->left > 0;
    return true;
}

static struct point point_in_step(const struct path_step *step, double f)
{
    if (f <= 0)
        return step->from;
    if (f >= 1)
        return step->to;
    return (struct point){step->from.x + (step->to.x - step->from.x) * f,
                          step->from.y + (step->to.y - step->from.y) * f};
}

// Passes on the part of `step` between two fractions of it.
static bool send_part(struct dasher *d, const struct path_step *step, double f0, double f1)
{
    const struct path_tracer *tracer = d->tracer;
    struct path_step part = *step;
    part.from = point_in_step(step, f0);
    part.to = point_in_step(step, f1);
    part.length = step->length * (f1 - f0);
    part.t0 = step->t0 + (step->t1 - step->t0) * f0;
    part.t1 = step->t0 + (step->t1 - step->t0) * f1;
    if (!d->begun) {
        part.corner = false;
        if (!tracer->begin(tracer->context, part.from, path_step_tangent(step, f0), false))
            return false;
        d->begun = true;
    }
    else if (d->join) {
        part.corner = true;
        part.in = d->join_in;
        part.out = d->start_tangent;
    }
    d->join = false;
    return tracer->step(tracer->context, &part);
}

static bool send_point(struct dasher *d, struct point p, struct point tangent)
{
    const struct path_tracer *tracer = d->tracer;
    return tracer->begin(tracer->context, p, tangent, false) &&
           tracer->end(tracer->context, tangent, false);
}

// The dash ends at the fraction `f1`; the part of it in this step started at `f0`.
static bool finish_dash(struct dasher *d, const struct path_step *step, double f0, double f1)
{
    struct point tangent = path_step_tangent(step, f1);
    if (d->silent) {
        d->silent = false;
        d->covered = f1 >= 1 ? d->travelled : -1;
        return true;
    }
    if (!d->begun && !(f1 > f0))
        return send_point(d, point_in_step(step, f1), tangent);
    if (f1 > f0 && !send_part(d, step, f0, f1))
        return false;
    d->begun = false;
    return d->tracer->end(d->tracer->context, tangent, false);
}

static bool dasher_step(void *context, const struct path_step *step)
{
    struct dasher *d = context;
    d->travelled += step->length;
    d->at = step->to;
    double slack = d->travelled * LENGTH_ROUNDING;
    double done = 0;
    for (;;) {
        double ahead = step->length - done;
        // A change that rounding puts next to the step's end is at the end: neither a corner
        // nor the end of the path gets a sliver of a dash.
        if (d->left > ahead + slack)
            break;
        // A dash of no length at the step's end waits for the next step's direction, or for
        // the end of the path.
        if (dash_is_point(d) && ahead <= slack)
            break;
        double next = d->left >= ahead - slack ? step->length : done + d->left;
        if (d->is_dash) {
            if (!finish_dash(d, step, done / step->length, next / step->length))
                return false;
            if (d->again) {
                d->stopped = true;
                return false;
            }
            d->dashes++;
        }
        done = next;
        d->index = (d->index + 1) % d->pattern->count;
        d->is_dash = !d->is_dash;
        d->left = d->pattern->lengths[d->index];
        if (d->is_dash && d->dashes >= MAX_DASHES)
            d->left = INFINITY;
    }
    double ahead = step->length - done;
    if (ahead <= slack && done > 0)
        return true;
    d->left = fmax(d->left - ahead, 0);
    if (!d->is_dash || d->silent)
        return true;
    return send_part(d, step, done / step->length, 1);
}

static bool dasher_end(void *context, struct point tangent, bool closed)
{
    struct dasher *d = context;
    d->join_in = tangent;
    if (d->again || !closed) {
        if (d->begun) {
            d->begun = false;
            return d->tracer->end(d->tracer->context, tangent, false);
        }
        return d->again || !dash_is_point(d) || send_point(d, d->at, tangent);
    }
    // One dash covers everything: dash_subpath sends the whole subpath, closed.
    if (d->covered == d->travelled)
        d->silent = true;
    if (d->silent)
        return true;
    bool starts_inside = d->pattern->first_is_dash && d->pattern->first_left > 0;
    if (!starts_inside) {
        if (d->begun) {
            d->begun = false;
            return d->tracer->end(d->tracer->context, tangent, false);
        }
        // A point here is the one at the start when there was one there.
        if (dash_is_point(d) && !d->pattern->first_is_dash)
            return send_point(d, d->at, tangent);
    }
    return true;
}

static bool dasher_dot(void *context, struct point p)
{
    struct dasher *d = context;
    return !d->pattern->first_is_dash || d->tracer->dot(d->tracer->context, p);
}

static bool dash_subpath(const struct subpath *s, const struct dash_pattern *pattern,
                         double tolerance, double half, const struct path_tracer *tracer)
{
    struct dasher d = {.pattern = pattern, .tracer = tracer};
    struct path_tracer dashes = {&d, dasher_begin, dasher_step, dasher_end, dasher_dot};
    if (!walk_subpath(s, tolerance, half, &dashes))
        return false;
    if (!d.closed || !pattern->first_is_dash || !(pattern->first_left > 0))
        return true;
    if (d.silent)
        return walk_subpath(s, tolerance, half, tracer);
    d.again = true;
    d.join = d.begun;
    dasher_rewind(&d);
    return walk_subpath(s, tolerance, half, &dashes) || d.stopped;
}

bool path_trace(const struct path *path, const struct dash_pattern *pattern, double tolerance,
                double half, const struct path_tracer *tracer)
{
    // A line is shorter than its curve. With a quarter of the tolerance the dashes of a whole
    // circle drift by about half of the tolerance.
    if (pattern)
        tolerance /= 4;
    const struct point *p = path->points;
    struct point start = {0, 0};
    size_t i = 0;
    while (i < path->element_count) {
        struct subpath s = {.start = start};
        if (path->elements[i] == PATH_MOVE) {
            s.start = start = *p++;
            i++;
        }
        bool usable = within_limit(start);
        s.elements = path->elements + i;
        s.points = p;
        while (i < path->element_count && path->elements[i] != PATH_MOVE && !s.closed) {
            int points = path_element_points[path->elements[i++]];
            if (points == 0) {
                s.closed = true;
                break;
            }
            p += points;
            usable = usable && within_limit(p[-1]);
            s.count++;
        }
        // A move and nothing after it paints nothing.
        if (!usable || (s.count == 0 && !s.closed))
            continue;
        if (!(pattern ? dash_subpath(&s, pattern, tolerance, half, tracer)
                      : walk_subpath(&s, tolerance, half, tracer)))
            return false;
    }
    return true;
}

// ---- dashes as a path ----

struct dash_sender {
    const struct affine *m;
    const struct path_sink *sink;
    struct point start;
    bool moved; // no line yet
};

static bool send_begin(void *context, struct point p, struct point tangent, bool closed)
{
    struct dash_sender *s = context;
    (void)tangent;
    (void)closed;
    s->start = point_map(s->m, p);
    s->moved = true;
    return s->sink->move(s->sink->context, s->start);
}

static bool send_step(void *context, const struct path_step *step)
{
    struct dash_sender *s = context;
    s->moved = false;
    return s->sink->line(s->sink->context, point_map(s->m, step->to));
}

static bool send_end(void *context, struct point tangent, bool closed)
{
    struct dash_sender *s = context;
    (void)tangent;
    // A dash of no length is a line to its own start, so that a stroke of it paints caps.
    if (s->moved && !s->sink->line(s->sink->context, s->start))
        return false;
    return !closed || s->sink->close(s->sink->context);
}

static bool send_dot(void *context, struct point p)
{
    return send_begin(context, p, p, false) && send_end(context, p, false);
}

bool path_dash(const struct path *path, const double *dash, size_t dash_count, double phase,
               const struct affine *m, double tolerance, const struct path_sink *sink)
{
    struct dash_pattern pattern;
    if (!dash_pattern_init(&pattern, dash, dash_count, phase))
        return path_flatten(path, m, tolerance, sink);
    double scale = affine_largest_scale(m);
    if (!isfinite(scale))
        return true;
    struct dash_sender sender = {.m = m, .sink = sink};
    struct path_tracer tracer = {&sender, send_begin, send_step, send_end, send_dot};
    return path_trace(path, &pattern, tolerance / scale, 0, &tracer);
}
