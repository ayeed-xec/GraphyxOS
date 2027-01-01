// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// The walk along a path, and the dasher, which passes on those parts of the walk that a dash
// covers. Curves stay curves.

#include "path_internal.h"

// More dashes than this in one subpath: the rest is solid. A dash of a curve counts once for
// each line that the curve is measured with.
#define MAX_DASHES 1000000

// Smaller than the rounding of the lengths added up so far.
#define LENGTH_ROUNDING 1e-12

// A dash of length 0 is this long (coregraphics/path:dash, case line-0-1).
#define SHORTEST_DASH 0x1p-16

// ---- walking ----

static bool within_limit(struct point p)
{
    return fabs(p.x) <= PATH_TRACE_LIMIT && fabs(p.y) <= PATH_TRACE_LIMIT;
}

// Whether a piece goes nowhere, or no further than the rounding of its coordinates, as between an
// arc's end and the point that it closes to: its direction would mean nothing.
static bool is_point(const struct curve *piece)
{
    struct point a = piece->p[0];
    double least = 1e-14 * (fabs(a.x) + fabs(a.y));
    for (int i = 1; i <= piece->degree; i++) {
        if (fabs(piece->p[i].x - a.x) > least || fabs(piece->p[i].y - a.y) > least)
            return false;
    }
    return true;
}

struct walk {
    const struct path_pen *pen;
    bool closed, begun;
};

static bool walk_piece(struct walk *w, const struct curve *piece)
{
    const struct path_pen *pen = w->pen;
    if (is_point(piece))
        return true;
    if (!w->begun && !pen->begin(pen->context, w->closed))
        return false;
    w->begun = true;
    return pen->piece(pen->context, piece);
}

// Walks along `count` elements after a move to `start`, and back when it is closed.
static bool walk_subpath(const uint8_t *elements, size_t count, const struct point *p,
                         struct point start, bool closed, const struct path_pen *pen)
{
    struct walk w = {pen, closed, false};
    struct point current = start;
    for (size_t i = 0; i < count; i++) {
        int points = path_element_points[elements[i]];
        struct curve piece = {.degree = points, .p = {current}};
        bool usable = true;
        for (int j = 0; j < points; j++) {
            piece.p[j + 1] = p[j];
            usable = usable && within_limit(p[j]);
        }
        p += points;
        current = piece.p[points];
        if (!usable) // a control point; the end was looked at before
            piece = (struct curve){1, {piece.p[0], current}};
        if (!walk_piece(&w, &piece))
            return false;
    }
    struct curve back = {1, {current, start}};
    if (closed && !walk_piece(&w, &back))
        return false;
    return w.begun ? pen->end(pen->context) : pen->dot(pen->context, start);
}

static bool walk_path(const struct path *path, const struct path_pen *pen)
{
    const struct point *p = path->points;
    struct point start = {0, 0};
    size_t i = 0;
    while (i < path->element_count) {
        if (path->elements[i] == PATH_MOVE) {
            start = *p++;
            i++;
        }
        bool usable = within_limit(start), closed = false;
        const uint8_t *elements = path->elements + i;
        const struct point *points = p;
        size_t count = 0;
        while (i < path->element_count && path->elements[i] != PATH_MOVE && !closed) {
            int n = path_element_points[path->elements[i++]];
            closed = n == 0;
            if (!closed) {
                p += n;
                usable = usable && within_limit(p[-1]);
                count++;
            }
        }
        // A move and nothing after it paints nothing.
        if (usable && (count > 0 || closed) &&
            !walk_subpath(elements, count, points, start, closed, pen))
            return false;
    }
    return true;
}

// ---- lengths of curves ----

// The length of a curve is that of lines at most this far from it. It is a fixed distance
// whatever the matrix, and the lines are cut anew for each part that is measured: both are seen
// in where macOS puts the dashes of a curve (coregraphics/path:dash, cubic-1-1 and quad-4-2).
#define MEASURE_THRESHOLD 0.5

// Halvings of the parameter for a length, which also gives macOS's places.
enum { MEASURE_HALVINGS = 15 };

// A curve as p0 + t (c + t (b + t a)); coordinates are within PATH_TRACE_LIMIT.
struct measure {
    struct point a, b, c;
};

static struct measure measure_init(const struct curve *curve)
{
    const struct point *p = curve->p;
    struct point zero = {0, 0};
    if (curve->degree == 1)
        return (struct measure){zero, zero, {p[1].x - p[0].x, p[1].y - p[0].y}};
    if (curve->degree == 2)
        return (struct measure){zero,
                                {p[0].x - 2 * p[1].x + p[2].x, p[0].y - 2 * p[1].y + p[2].y},
                                {2 * (p[1].x - p[0].x), 2 * (p[1].y - p[0].y)}};
    return (struct measure){
        {p[3].x - p[0].x + 3 * (p[1].x - p[2].x), p[3].y - p[0].y + 3 * (p[1].y - p[2].y)},
        {3 * (p[0].x - 2 * p[1].x + p[2].x), 3 * (p[0].y - 2 * p[1].y + p[2].y)},
        {3 * (p[1].x - p[0].x), 3 * (p[1].y - p[0].y)}};
}

// The lines that measure the curve up to `t`: a power of two, by the rule of a flattened copy. The
// second differences of that part are b t^2 / 3 and that plus a t^3.
static int measure_lines(const struct measure *m, double t)
{
    double tt = t * t;
    struct point d1 = {m->b.x / 3 * tt, m->b.y / 3 * tt};
    struct point d2 = {d1.x + m->a.x * tt * t, d1.y + m->a.y * tt * t};
    double most = fmax(d1.x * d1.x + d1.y * d1.y, d2.x * d2.x + d2.y * d2.y);
    double least = MEASURE_THRESHOLD / 0.75 * (MEASURE_THRESHOLD / 0.75);
    int count = 1;
    for (; most > least && count < PATH_MAX_SEGMENTS; count *= 2)
        most /= 16;
    return count;
}

// The length of the curve up to `t`.
static double measure_to(const struct measure *m, double t)
{
    int count = measure_lines(m, t);
    double length = 0;
    struct point from = {0, 0};
    for (int i = 1; i <= count; i++) {
        double at = i < count ? t * i / count : t;
        struct point to = {at * (m->c.x + at * (m->b.x + at * m->a.x)),
                           at * (m->c.y + at * (m->b.y + at * m->a.y))};
        double dx = to.x - from.x, dy = to.y - from.y;
        length += sqrt(dx * dx + dy * dy);
        from = to;
    }
    return length;
}

// The parameter at which the curve has the given length.
static double parameter_at(const struct curve *curve, double length)
{
    struct measure m = measure_init(curve);
    double low = 0, high = 1, t = 0.5;
    for (int i = 1; i < MEASURE_HALVINGS; i++) {
        if (measure_to(&m, t) < length)
            low = t;
        else
            high = t;
        t = (low + high) / 2;
    }
    return t;
}

// The part of a piece between two lengths along it. `whole` is its full length. A part of a curve
// that ends with the curve's last dash ends where the measure does, as on macOS; `go_on` says that
// the dash does not end here, and then it ends where the curve does.
static struct curve part_of(const struct curve *piece, double whole, double from, double to,
                            bool go_on)
{
    struct curve part = *piece, before, after;
    if (piece->degree == 1) {
        struct point a = piece->p[0], b = piece->p[1];
        double f0 = from / whole, f1 = to / whole;
        if (from > 0)
            part.p[0] = (struct point){a.x + (b.x - a.x) * f0, a.y + (b.y - a.y) * f0};
        if (to < whole)
            part.p[1] = (struct point){a.x + (b.x - a.x) * f1, a.y + (b.y - a.y) * f1};
        return part;
    }
    if (from > 0) {
        curve_split(piece, parameter_at(piece, from), &before, &after);
        part = after;
    }
    if (to < whole || (from > 0 && !go_on)) {
        curve_split(&part, parameter_at(&part, to - from), &before, &after);
        part = before;
    }
    return part;
}

// ---- dashing ----

enum dash_kind dash_pattern_init(struct dash_pattern *pattern, const double *dash, size_t count,
                                 double phase)
{
    double sum = 0;
    if (!dash || count == 0 || !isfinite(phase))
        return DASH_SOLID;
    for (size_t i = 0; i < count; i++)
        sum += fabs(dash[i]); // a negative length counts as a positive one
    // An odd number of lengths: the second time round, dashes and gaps change places.
    double period = count % 2 ? 2 * sum : sum;
    if (!isfinite(period))
        return DASH_SOLID;
    if (!(sum > 0))
        return DASH_NOTHING;
    double left = fmod(phase, period);
    if (left < 0)
        left += period;
    *pattern = (struct dash_pattern){dash, count, 0, fabs(dash[0]), true};
    for (size_t round = 0; round < 2; round++) {
        for (size_t i = 0; i < count; i++) {
            double length = fabs(dash[i]);
            // A length of 0 is met when the phase is exactly there.
            if (left < length || (left == 0 && length == 0)) {
                pattern->first = i;
                pattern->first_left = length - left;
                pattern->first_is_dash = (round * count + i) % 2 == 0;
                return DASH_PATTERN;
            }
            left -= length;
        }
    }
    return DASH_PATTERN; // rounding led past the end, which is the beginning again
}

struct dasher {
    const struct dash_pattern *pattern;
    const struct path_pen *pen; // gets the dashes

    size_t index;
    double left;  // of this dash or gap
    double extra; // of this dash beyond its length in the pattern
    bool is_dash;
    bool begun; // `pen` has the start of this dash
    int dashes;
    double travelled;
    // A piece is kept until it is known whether another follows.
    struct curve kept;
    bool keeps;
};

static void dasher_take(struct dasher *d, size_t index, double left, bool is_dash)
{
    d->index = index;
    d->is_dash = is_dash;
    d->extra = is_dash && d->pattern->lengths[index] == 0 ? SHORTEST_DASH : 0;
    d->left = left + d->extra;
}

static void dasher_next(struct dasher *d)
{
    // A longer dash takes its length from the gap after it.
    double taken = d->extra;
    size_t index = (d->index + 1) % d->pattern->count;
    dasher_take(d, index, fabs(d->pattern->lengths[index]), !d->is_dash);
    d->left = fmax(d->left - taken, 0);
    if (d->is_dash && d->dashes >= MAX_DASHES)
        d->left = INFINITY;
}

static bool dasher_begin(void *context, bool closed)
{
    struct dasher *d = context;
    (void)closed; // a dash is open also where it covers everything or meets its own start
    dasher_take(d, d->pattern->first, d->pattern->first_left, d->pattern->first_is_dash);
    d->begun = d->keeps = false;
    d->dashes = 0;
    d->travelled = 0;
    return true;
}

static bool send_part(struct dasher *d, const struct curve *piece, double whole, double from,
                      double to, bool go_on)
{
    const struct path_pen *pen = d->pen;
    struct curve part = part_of(piece, whole, from, to, go_on);
    if (!d->begun && !pen->begin(pen->context, false))
        return false;
    d->begun = true;
    return pen->piece(pen->context, &part);
}

static bool finish_dash(struct dasher *d)
{
    bool begun = d->begun;
    d->begun = false;
    return !begun || d->pen->end(d->pen->context);
}

static bool dash_piece(struct dasher *d, const struct curve *piece, bool last)
{
    struct measure m = measure_init(piece);
    double whole = measure_to(&m, 1), done = 0;
    int cost = measure_lines(&m, 1);
    d->travelled += whole;
    double slack = d->travelled * LENGTH_ROUNDING;
    // A change that rounding puts next to the piece's end is at the end: neither a corner nor the
    // end of the path gets a sliver of a dash.
    while (d->left <= whole - done + slack) {
        double next = d->left >= whole - done - slack ? whole : done + d->left;
        if (d->is_dash) {
            if (next > done && !send_part(d, piece, whole, done, next, false))
                return false;
            if (!finish_dash(d))
                return false;
            d->dashes += cost;
        }
        done = next;
        dasher_next(d);
        if (whole - done <= slack)
            return true;
    }
    d->left -= whole - done;
    return !d->is_dash || send_part(d, piece, whole, done, whole, !last);
}

static bool dasher_piece(void *context, const struct curve *piece)
{
    struct dasher *d = context;
    if (d->keeps && !dash_piece(d, &d->kept, false))
        return false;
    d->kept = *piece;
    d->keeps = true;
    return true;
}

static bool dasher_end(void *context)
{
    struct dasher *d = context;
    return dash_piece(d, &d->kept, true) && finish_dash(d);
}

static bool dasher_dot(void *context, struct point p)
{
    struct dasher *d = context;
    return !d->pattern->first_is_dash || d->pen->dot(d->pen->context, p);
}

bool path_trace(const struct path *path, const struct dash_pattern *pattern,
                const struct path_pen *pen)
{
    struct dasher d = {.pattern = pattern, .pen = pen};
    struct path_pen dashes = {&d, dasher_begin, dasher_piece, dasher_end, dasher_dot};
    return walk_path(path, pattern ? &dashes : pen);
}

// ---- dashes as a path ----

struct dash_writer {
    const struct affine *m;
    struct path_sink sink;
    struct path *to;
    bool moved; // the dash has its first point
};

static bool write_begin(void *context, bool closed)
{
    struct dash_writer *w = context;
    (void)closed;
    w->moved = false;
    return true;
}

static bool write_piece(void *context, const struct curve *piece)
{
    struct dash_writer *w = context;
    struct point p[4] = {{0, 0}};
    for (int i = 0; i <= piece->degree; i++)
        p[i] = point_map(w->m, piece->p[i]);
    if (!w->moved && !w->sink.move(w->to, p[0]))
        return false;
    w->moved = true;
    if (piece->degree == 1)
        return w->sink.line(w->to, p[1]);
    if (piece->degree == 2)
        return path_quad(w->to, NULL, p[1].x, p[1].y, p[2].x, p[2].y);
    return w->sink.cubic(w->to, p[1], p[2], p[3]);
}

static bool write_end(void *context)
{
    (void)context;
    return true;
}

// A dash of no length is a line to its own start, so that a stroke of it paints caps.
static bool write_dot(void *context, struct point p)
{
    struct dash_writer *w = context;
    p = point_map(w->m, p);
    return w->sink.move(w->to, p) && w->sink.line(w->to, p);
}

bool path_dash(struct path *to, const struct path *path, const double *dash, size_t dash_count,
               double phase, const struct affine *m)
{
    struct dash_pattern pattern;
    switch (dash_pattern_init(&pattern, dash, dash_count, phase)) {
    case DASH_SOLID:
        return path_append(to, m, path);
    case DASH_NOTHING:
        return true;
    default:
        break;
    }
    struct dash_writer writer = {m, path_sink_to(to), to, false};
    struct path_pen pen = {&writer, write_begin, write_piece, write_end, write_dot};
    return path_trace(path, &pattern, &pen);
}
