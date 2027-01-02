// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// The stroker. It walks along the path, sends the left side of the stroke as it goes and keeps the
// right side, which it sends backwards at the end. The order of the points is that of
// coregraphics/path:stroke and of CGContextReplacePathWithStrokedPath in
// coregraphics/stroke:replace.
//
// A side of a curve is one cubic (coregraphics/path:stroke, quad-butt): its ends are moved out by
// half the width, and its handles are made longer or shorter by what an arc of that radius over
// the curve's whole turn would need. For a symmetric curve its middle is then exactly half the
// width away. Where the cubic is too far off, the curve is halved first.
//
// Joins and the places between a curve's parts treat both sides alike: a line, or the join, leads
// from the end of one piece's side to the start of the next one's, never through the corner point.

#include "path_internal.h"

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
    double tolerance; // of lines, after the matrix
    double most_off;  // how far a side may be from half the width
    enum stroke_cap cap;
    enum stroke_join join;
    double miter_limit;

    bool closed;
    bool stepped;
    struct point start, at;
    struct point first, last;         // directions, of unit length, at the start and at `at`
    double first_length, last_length; // of the pieces there, 0 for a curve
    struct point sent;                // the last point of the left side, as it was sent

    struct side_point *right;
    size_t right_count, right_capacity;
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

static double dot(struct point a, struct point b)
{
    return a.x * b.x + a.y * b.y;
}

static double cross(struct point a, struct point b)
{
    return a.x * b.y - a.y * b.x;
}

// 4/3 tan(angle / 4), the control distance of a cubic for an arc of radius 1, from the cosine and
// sine of the angle. It is exact for a half turn.
static double arc_control(double c, double s)
{
    double half_cos = sqrt(fmax(1 + c, 0) / 2);
    double half_sin = c >= 0 ? s / (2 * half_cos) : copysign(sqrt((1 - c) / 2), s);
    return 4.0 / 3.0 * (half_sin / (1 + half_cos));
}

// ---- output ----

static bool send_move(struct stroker *s, struct point p)
{
    s->sent = p;
    return s->sink->move(s->sink->context, p);
}

static bool send_line(struct stroker *s, struct point p)
{
    s->sent = p;
    return s->sink->line(s->sink->context, p);
}

static bool send_cubic(struct stroker *s, struct point c1, struct point c2, struct point p)
{
    struct curve curve = {3, {s->sent, c1, c2, p}};
    s->sent = p;
    if (s->sink->cubic)
        return s->sink->cubic(s->sink->context, c1, c2, p);
    return curve_lines(&curve, s->tolerance, s->sink->line, s->sink->context);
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

static bool put_line(struct stroker *s, int side, struct point p)
{
    p = point_map(s->m, p);
    return side == LEFT ? send_line(s, p) : keep_point(s, p, false);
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

// Sends the right side from its end to its start. Its first point is sent as a move, or as a line
// unless the outline is `there` already.
static bool send_right(struct stroker *s, bool move, bool there)
{
    const struct side_point *q = s->right;
    size_t i = s->right_count - 1;
    if (!there && !(move ? send_move(s, q[i].p) : send_line(s, q[i].p)))
        return false;
    while (i > 0) {
        if (q[i - 1].control) {
            if (!send_cubic(s, q[i - 1].p, q[i - 2].p, q[i - 3].p))
                return false;
            i -= 3;
        }
        else if (!send_line(s, q[--i].p))
            return false;
    }
    s->right_count = 0;
    return true;
}

static bool send_close(struct stroker *s)
{
    return s->sink->close(s->sink->context);
}

// ---- joins ----

// One side at a corner: from square to the direction `d1` to square to `d2`.
static bool put_join_side(struct stroker *s, int side, struct point p, struct point d1,
                          struct point d2, double shorter)
{
    double c = dot(d1, d2), turn = cross(d1, d2);
    struct point n1 = left_of(d1), n2 = left_of(d2);
    struct point to = offset(p, side * s->half, n2);
    // On a line that goes straight back the outer side is the right one.
    bool outer = side == (turn < 0 ? LEFT : RIGHT);
    double limit = s->miter_limit;
    if (outer && s->join == STROKE_JOIN_ROUND) {
        double k = s->half * arc_control(c, fabs(turn));
        struct point from = offset(p, side * s->half, n1);
        return put_cubic(s, side, offset(from, k, d1), offset(to, -k, d2), to);
    }
    // The ratio of mitre length to width is 1 / sin(half the angle between the lines), which is
    // 1 / cos(half the turn). Rounding must not turn a mitre at the limit into a bevel.
    if (outer && s->join == STROKE_JOIN_MITER && limit > 0 && c > -1 &&
        limit * limit * (1 + c) >= 2 * (1 - 1e-12)) {
        struct point tip =
            offset(p, side * s->half / (1 + c), (struct point){n1.x + n2.x, n1.y + n2.y});
        // Far out, the division by a turn of nearly a half must not overflow.
        if (point_is_finite(tip) && !put_line(s, side, tip))
            return false;
    }
    // The inner sides of two pieces cross, and what lies beyond does not show. Where a piece ends
    // before that, only the way through the corner keeps the whole stroke inside
    // (coregraphics/stroke:dash, closed-square-5-3-phase0-w3-miter).
    if (!outer && s->half * fabs(turn) > shorter * (1 + c) && !put_line(s, side, p))
        return false;
    return put_line(s, side, to);
}

// `shorter` is the length of the shorter piece.
static bool put_join(struct stroker *s, struct point p, struct point d1, struct point d2,
                     double shorter)
{
    // Straight on, both pieces' sides meet in one point.
    if (dot(d1, d2) > 0 && fabs(cross(d1, d2)) < 1e-12)
        return true;
    return put_join_side(s, LEFT, p, d1, d2, shorter) &&
           put_join_side(s, RIGHT, p, d1, d2, shorter);
}

// ---- curves ----

// The unit tangent at an end of a cubic: towards the first control point that is not, but for
// rounding, the end itself. `toward` is 1 at the start and -1 at the end.
static bool end_tangent(const struct curve *curve, int toward, struct point *tangent)
{
    const struct point *end = toward > 0 ? &curve->p[0] : &curve->p[curve->degree];
    double longest = 0, squares[3];
    for (int i = 0; i < curve->degree; i++) {
        const struct point *q = end + toward * (i + 1);
        struct point d = {q->x - end->x, q->y - end->y};
        squares[i] = dot(d, d);
        longest = squares[i] > longest ? squares[i] : longest;
    }
    for (int i = 0; i < curve->degree; i++) {
        const struct point *q = end + toward * (i + 1);
        if (squares[i] <= 1e-18 * longest && longest > 0)
            continue;
        if (toward > 0 ? unit_between(*end, *q, tangent) : unit_between(*q, *end, tangent))
            return true;
    }
    return false;
}

// A cubic's side: the distance is positive on the left.
static struct curve side_of(const struct curve *c, struct point d0, struct point d1,
                            double distance)
{
    double k = distance * arc_control(dot(d0, d1), cross(d0, d1));
    struct point a = offset(c->p[0], distance, left_of(d0));
    struct point b = offset(c->p[3], distance, left_of(d1));
    struct point h0 = {c->p[1].x - c->p[0].x, c->p[1].y - c->p[0].y};
    struct point h1 = {c->p[2].x - c->p[3].x, c->p[2].y - c->p[3].y};
    struct point c0 = offset((struct point){a.x + h0.x, a.y + h0.y}, -k, d0);
    struct point c1 = offset((struct point){b.x + h1.x, b.y + h1.y}, k, d1);
    return (struct curve){3, {a, c0, c1, b}};
}

// What is asked of a curve at one of the places where its sides are checked. Nothing is divided:
// this is done nine times for every part of a curve. Coordinates are within PATH_TRACE_LIMIT, so
// that the cube of the speed is finite.
struct place {
    struct point p, left; // on the curve; to its left, as long as `speed`
    double speed;         // the length of the first derivative
    double turn;          // the cross product of the first two derivatives
};

// The places are at the eighths of the parameter, both ends with them.
enum { PLACES = 9 };

static void look_at(const struct curve *c, struct place at[PLACES])
{
    const struct point *p = c->p;
    struct point a = {p[1].x - p[0].x, p[1].y - p[0].y};
    struct point b = {p[2].x - p[1].x, p[2].y - p[1].y};
    struct point e = {p[3].x - p[2].x, p[3].y - p[2].y};
    for (int i = 0; i < PLACES; i++) {
        double t = i / 8.0, r = 1 - t;
        double w0 = r * r, w1 = 2 * r * t, w2 = t * t;
        struct point d1 = {3 * (w0 * a.x + w1 * b.x + w2 * e.x),
                           3 * (w0 * a.y + w1 * b.y + w2 * e.y)};
        struct point d2 = {6 * (r * (b.x - a.x) + t * (e.x - b.x)),
                           6 * (r * (b.y - a.y) + t * (e.y - b.y))};
        at[i].speed = sqrt(dot(d1, d1));
        at[i].left = left_of(d1);
        at[i].turn = cross(d1, d2);
        at[i].p = (struct point){
            p[0].x + t * (3 * w0 * a.x + 3 * r * t * (a.x + b.x) + w2 * (a.x + b.x + e.x)),
            p[0].y + t * (3 * w0 * a.y + 3 * r * t * (a.y + b.y) + w2 * (a.y + b.y + e.y))};
    }
}

// Whether a side is as far from its curve as it should be, seen square to the curve.
static bool side_fits(const struct stroker *s, const struct place at[PLACES],
                      const struct curve *side, double distance)
{
    const struct point *p = side->p;
    for (int i = 1; i < PLACES - 1; i++) {
        double t = i / 8.0, r = 1 - t;
        double w0 = r * r * r, w1 = 3 * r * r * t, w2 = 3 * r * t * t, w3 = t * t * t;
        struct point q = {w0 * p[0].x + w1 * p[1].x + w2 * p[2].x + w3 * p[3].x - at[i].p.x,
                          w0 * p[0].y + w1 * p[1].y + w2 * p[2].y + w3 * p[3].y - at[i].p.y};
        if (fabs(dot(q, at[i].left) - distance * at[i].speed) > s->most_off * at[i].speed)
            return false;
    }
    return true;
}

// The sum of the turns of the control polygon: no part of the curve turns further.
static double polygon_turn(const struct curve *c)
{
    struct point d[3];
    int count = 0;
    double sum = 0;
    for (int i = 0; i < 3; i++)
        count += unit_between(c->p[i], c->p[i + 1], &d[count]);
    for (int i = 1; i < count; i++)
        sum += fabs(atan2(cross(d[i - 1], d[i]), dot(d[i - 1], d[i])));
    return sum;
}

// Whether the curve bends around a centre nearer than half the width. There its inner side runs
// backwards, and would cut a hole into the stroke.
static bool is_tight(const struct place at[PLACES], double half)
{
    for (int i = 0; i < PLACES; i++) {
        // The curvature is the cross product over the cube of the speed.
        if (half * fabs(at[i].turn) > at[i].speed * at[i].speed * at[i].speed)
            return true;
    }
    return false;
}

enum { MAX_DEPTH = 10 };

// Halving stops at a turn this small, which also ends it where an offset is many times the
// curve's own size.
#define SLIGHT_TURN 0.01

// A tight part is halved to this turn: half the width times half of it is how far the stroke may
// then be wrong.
#define TIGHT_TURN 0.0625

// The sides of a short part that bends tightly: the inner one leads from the curve around a
// rectangle on the part's chord and back, so that it runs forwards all along.
static bool put_tight(struct stroker *s, const struct curve *c, struct point d0, struct point d1)
{
    int inner = cross(d0, d1) > 0 ? LEFT : RIGHT;
    struct curve side = side_of(c, d0, d1, -inner * s->half);
    struct point p = c->p[0], q = c->p[3], chord;
    if (!put_cubic(s, -inner, side.p[1], side.p[2], side.p[3]))
        return false;
    if (unit_between(p, q, &chord)) {
        struct point n = left_of(chord);
        if (!put_line(s, inner, p) || !put_line(s, inner, offset(p, inner * s->half, n)) ||
            !put_line(s, inner, offset(q, inner * s->half, n)))
            return false;
    }
    return put_line(s, inner, q) && put_line(s, inner, offset(q, inner * s->half, left_of(d1)));
}

// Both sides of a curve that starts where the last piece ended, whose direction may be another.
static bool put_curve(struct stroker *s, const struct curve *c, int depth)
{
    struct point d0, d1;
    if (!end_tangent(c, 1, &d0) || !end_tangent(c, -1, &d1))
        return true;
    double turn = polygon_turn(c);
    struct place at[PLACES];
    look_at(c, at);
    bool tight = is_tight(at, s->half);
    struct curve left = side_of(c, d0, d1, s->half);
    struct curve right = side_of(c, d0, d1, -s->half);
    // A turn of 3/4 of a half was seen in one cubic; near a half its handles have no end.
    bool fits = turn < SLIGHT_TURN || !isfinite(s->half) || (tight && turn < TIGHT_TURN) ||
                (!tight && turn < 2.6 && side_fits(s, at, &left, s->half) &&
                 side_fits(s, at, &right, -s->half));
    if (!fits && depth < MAX_DEPTH) {
        struct curve first, second;
        curve_split(c, 0.5, &first, &second);
        return put_curve(s, &first, depth + 1) && put_curve(s, &second, depth + 1);
    }
    // At a cusp the sides change places, as with a bevel join whatever the join is
    // (coregraphics/stroke:curve, cubic-cusp-w3).
    if (dot(s->last, d0) < 0.999) {
        enum stroke_join join = s->join;
        s->join = STROKE_JOIN_BEVEL;
        bool joined = put_join(s, c->p[0], s->last, d0, 0);
        s->join = join;
        if (!joined)
            return false;
    }
    s->last = d1;
    if (tight)
        return put_tight(s, c, d0, d1);
    return put_cubic(s, LEFT, left.p[1], left.p[2], left.p[3]) &&
           put_cubic(s, RIGHT, right.p[1], right.p[2], right.p[3]);
}

// ---- caps ----

// What lies between the two sides at an end of the path, outwards along `d`. A round cap ends on
// the other side; after the other caps a line leads to it.
static bool send_cap(struct stroker *s, struct point p, struct point d)
{
    struct point n = left_of(d);
    double h = s->half, k = h * arc_control(0, 1);
    struct point a = offset(p, h, n), b = offset(p, -h, n), tip = offset(p, h, d);
    if (s->cap == STROKE_CAP_ROUND)
        return put_cubic(s, LEFT, offset(a, k, d), offset(tip, k, n), tip) &&
               put_cubic(s, LEFT, offset(tip, -k, n), offset(b, k, d), b);
    if (s->cap == STROKE_CAP_SQUARE)
        return put_line(s, LEFT, offset(a, h, d)) && put_line(s, LEFT, offset(b, h, d));
    return true;
}

// ---- the walk ----

static bool stroke_begin(void *context, bool closed)
{
    struct stroker *s = context;
    s->closed = closed;
    s->stepped = false;
    s->right_count = 0;
    return true;
}

static bool stroke_piece(void *context, const struct curve *piece)
{
    struct stroker *s = context;
    struct curve cubic = curve_as_cubic(piece);
    const struct curve *c = piece->degree == 1 ? piece : &cubic;
    struct point from = c->p[0], to = c->p[c->degree], d;
    double length = piece->degree == 1 ? hypot(to.x - from.x, to.y - from.y) : 0;
    if (!end_tangent(c, 1, &d))
        return true;
    if (!s->stepped) {
        s->stepped = true;
        s->start = from;
        s->first = d;
        s->first_length = length;
        if (!send_move(s, point_map(s->m, offset(from, s->half, left_of(d)))) ||
            !put_line(s, RIGHT, offset(from, -s->half, left_of(d))))
            return false;
    }
    else if (!put_join(s, from, s->last, d, fmin(s->last_length, length)))
        return false;
    s->at = to;
    s->last = d;
    s->last_length = length;
    if (piece->degree == 1)
        return put_line(s, LEFT, offset(to, s->half, left_of(d))) &&
               put_line(s, RIGHT, offset(to, -s->half, left_of(d)));
    return put_curve(s, c, 0);
}

static bool stroke_dot(void *context, struct point p)
{
    struct stroker *s = context;
    struct point d = {sqrt(0.5), sqrt(0.5)}, n = left_of(d), back = negative(d);
    struct point a = offset(p, s->half, n), b = offset(p, -s->half, n);
    if (s->cap == STROKE_CAP_ROUND)
        return send_move(s, point_map(s->m, a)) && send_cap(s, p, d) && send_cap(s, p, back) &&
               send_close(s);
    if (s->cap == STROKE_CAP_SQUARE)
        return send_move(s, point_map(s->m, offset(a, -s->half, d))) && send_cap(s, p, d) &&
               put_line(s, LEFT, offset(b, -s->half, d)) && send_close(s);
    return true;
}

static bool stroke_end(void *context)
{
    struct stroker *s = context;
    if (!s->stepped)
        return true;
    if (s->closed)
        return put_join(s, s->start, s->last, s->first, fmin(s->last_length, s->first_length)) &&
               send_close(s) && send_right(s, true, false) && send_close(s);
    bool round = s->cap == STROKE_CAP_ROUND;
    return send_cap(s, s->at, s->last) && send_right(s, false, round) &&
           send_cap(s, s->start, negative(s->first)) &&
           (round || put_line(s, LEFT, offset(s->start, s->half, left_of(s->first)))) &&
           send_close(s);
}

// A pattern that begins again after this many pixels or fewer is painted as a solid line: dashes
// and gaps of 1/200 pixel and less are on macOS (coregraphics/dashes:stroke, fine). Where between
// that and a whole pixel it ends there is not measured.
static const double fine_period = 0.01;
// The same for a stroke at most one pixel wide: 1/50 is a line with its share of the ink, and with
// a whole pixel each dash is painted (coregraphics/hairline:dash, 0.01-0.01 and 0.5-0.5). Between
// the two it is not measured.
static const double thin_period = 0.045;

// The dashes of a line that is painted through `m`. Without a matrix nothing says how large a pixel
// is, and the pattern stays; so it does in a dashed copy of a path.
static enum dash_kind pattern_on(const struct affine *m, const struct stroke_style *style,
                                 double finest, struct dash_pattern *pattern)
{
    enum dash_kind kind =
        dash_pattern_init(pattern, style->dash, style->dash_count, style->dash_phase);

    if (kind != DASH_PATTERN || m == NULL)
        return kind;

    double scale = fmax(sqrt(m->a * m->a + m->b * m->b), sqrt(m->c * m->c + m->d * m->d));
    double period = 0;

    for (size_t i = 0; i < pattern->count; i++)
        period += fabs(pattern->lengths[i]) * scale;
    // With an odd number of lengths it begins again only after the second time through them.
    period *= pattern->count % 2 == 0 ? 1 : 2;
    return period <= finest * (1 + 1e-9) ? DASH_SOLID : kind;
}

double path_stroke_share(const struct stroke_style *style, const struct affine *m)
{
    struct dash_pattern pattern;
    double on = 0, period = 0;

    if (dash_pattern_init(&pattern, style->dash, style->dash_count, style->dash_phase) !=
            DASH_PATTERN ||
        pattern_on(m, style, thin_period, &pattern) != DASH_SOLID)
        return 1;
    if (pattern.count % 2 != 0)
        return 0.5;
    for (size_t i = 0; i < pattern.count; i++) {
        on += i % 2 == 0 ? fabs(pattern.lengths[i]) : 0;
        period += fabs(pattern.lengths[i]);
    }
    return on / period;
}

bool path_stroke(const struct path *path, const struct stroke_style *style, const struct affine *m,
                 double tolerance, const struct path_sink *sink)
{
    struct stroker s;
    s.m = m;
    s.sink = sink;
    s.half = fabs(style->width) / 2;
    s.tolerance = tolerance;
    s.most_off = s.half / 16;
    // A pen without a width has no caps of its own (coregraphics/path:stroke, line-width-0-round).
    s.cap = s.half == 0 ? STROKE_CAP_BUTT : style->cap;
    s.join = style->join;
    s.miter_limit = style->miter_limit;
    s.right = s.own;
    s.right_count = 0;
    s.right_capacity = FIRST_CAPACITY;

    struct dash_pattern pattern;
    enum dash_kind kind = pattern_on(m, style, fine_period, &pattern);
    struct path_pen pen = {&s, stroke_begin, stroke_piece, stroke_end, stroke_dot};
    bool sent =
        kind == DASH_NOTHING || path_trace(path, kind == DASH_PATTERN ? &pattern : NULL, &pen);
    if (s.right != s.own)
        free(s.right);
    return sent;
}

// ---- the line the pen follows ----

struct follower {
    const struct affine *m;
    const struct path_sink *sink;
    double tolerance;
    bool closed, stepped;
};

static bool follow_begin(void *context, bool closed)
{
    struct follower *f = context;
    f->closed = closed;
    f->stepped = false;
    return true;
}

static bool follow_piece(void *context, const struct curve *piece)
{
    struct follower *f = context;
    struct curve c = *piece;
    for (int i = 0; i <= c.degree; i++)
        c.p[i] = point_map(f->m, c.p[i]);
    if (!f->stepped && !f->sink->move(f->sink->context, c.p[0]))
        return false;
    f->stepped = true;
    if (c.degree == 1)
        return f->sink->line(f->sink->context, c.p[1]);
    return curve_lines(&c, f->tolerance, f->sink->line, f->sink->context);
}

static bool follow_end(void *context)
{
    struct follower *f = context;
    return !f->closed || !f->stepped || f->sink->close(f->sink->context);
}

static bool follow_dot(void *context, struct point p)
{
    struct follower *f = context;
    struct point at = f->m != NULL ? affine_apply(f->m, p) : p;
    return f->sink->move(f->sink->context, at) && f->sink->line(f->sink->context, at);
}

bool path_stroke_center(const struct path *path, const struct stroke_style *style,
                        const struct affine *m, double tolerance, const struct path_sink *sink)
{
    struct follower f = {.m = m, .sink = sink, .tolerance = tolerance};
    struct dash_pattern pattern;
    enum dash_kind kind = pattern_on(m, style, thin_period, &pattern);
    struct path_pen pen = {&f, follow_begin, follow_piece, follow_end, follow_dot};
    return kind == DASH_NOTHING || path_trace(path, kind == DASH_PATTERN ? &pattern : NULL, &pen);
}
