// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// Questions about a path: its boxes, whether it is a rectangle, and the winding number.

#include "path_internal.h"

#include <limits.h>

static void box_add(struct box *box, bool *any, struct point p)
{
    if (!point_is_finite(p))
        return;
    if (!*any) {
        *box = (struct box){p.x, p.y, p.x, p.y};
        *any = true;
        return;
    }
    box->x0 = p.x < box->x0 ? p.x : box->x0;
    box->y0 = p.y < box->y0 ? p.y : box->y0;
    box->x1 = p.x > box->x1 ? p.x : box->x1;
    box->y1 = p.y > box->y1 ? p.y : box->y1;
}

bool path_control_box(const struct path *path, struct box *box)
{
    bool any = false;
    for (size_t i = 0; i < path->point_count; i++)
        box_add(box, &any, path->points[i]);
    return any;
}

// Where one coordinate of a curve, with the control values `v`, has an extremum strictly
// between its ends: up to two parameters, in order.
static int extrema(const double v[4], int degree, double t[2])
{
    // Only the ratios matter, and scaled values cannot overflow.
    double big = 0;
    for (int i = 0; i <= degree; i++)
        big = fmax(big, fabs(v[i]));
    if (!(big > 0))
        return 0;
    double d0 = v[1] / big - v[0] / big;
    double d1 = v[2] / big - v[1] / big;
    double found[2];
    int count = 0;
    if (degree == 2) {
        // The derivative is 2 (d0 (1 - t) + d1 t).
        found[count++] = d0 / (d0 - d1);
    }
    else {
        // 3 (a t^2 + 2 b t + c), and the two forms of the root that do not cancel
        double d2 = v[3] / big - v[2] / big;
        double a = d0 - 2 * d1 + d2, b = d1 - d0, c = d0;
        double disc = b * b - a * c;
        if (disc < 0)
            return 0;
        double q = -(b + copysign(sqrt(disc), b));
        found[count++] = q / a;
        found[count++] = c / q;
    }
    int n = 0;
    for (int i = 0; i < count; i++) {
        if (found[i] > 0 && found[i] < 1)
            t[n++] = found[i];
    }
    if (n == 2 && t[0] > t[1]) {
        double swap = t[0];
        t[0] = t[1];
        t[1] = swap;
    }
    if (n == 2 && t[0] == t[1])
        n = 1;
    return n;
}

static double mix(double a, double b, double t)
{
    return a * (1 - t) + b * t;
}

// The two parts of a curve, before and after `t`.
static void split(const struct curve *curve, double t, struct curve *first, struct curve *second)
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

static struct box hull(const struct curve *curve)
{
    struct box box = {0, 0, 0, 0};
    bool any = false;
    for (int i = 0; i <= curve->degree; i++)
        box_add(&box, &any, curve->p[i]);
    return box;
}

static double limit(double v, double low, double high)
{
    return v < low ? low : v > high ? high : v;
}

static void box_add_curve(struct box *box, bool *any, const struct curve *curve)
{
    struct point end = curve->p[curve->degree];
    struct box all = hull(curve);
    struct box ends = {fmin(curve->p[0].x, end.x), fmin(curve->p[0].y, end.y),
                       fmax(curve->p[0].x, end.x), fmax(curve->p[0].y, end.y)};
    box_add(box, any, end);
    if (all.x0 >= ends.x0 && all.x1 <= ends.x1 && all.y0 >= ends.y0 && all.y1 <= ends.y1)
        return;
    const struct point *p = curve->p;
    double xs[4] = {p[0].x, p[1].x, p[2].x, p[3].x}, ys[4] = {p[0].y, p[1].y, p[2].y, p[3].y};
    double t[4];
    int count = extrema(xs, curve->degree, t);
    count += extrema(ys, curve->degree, t + count);
    for (int i = 0; i < count; i++) {
        struct curve first, second;
        split(curve, t[i], &first, &second);
        // Rounding must not put the tight box outside the box of the control points.
        struct point q = {limit(second.p[0].x, all.x0, all.x1),
                          limit(second.p[0].y, all.y0, all.y1)};
        box_add(box, any, q);
    }
}

// Reads the curve element at `p` that starts at `from`. False when a point is not finite: such
// a curve counts as a line to its end.
static bool read_curve(struct curve *curve, int degree, struct point from, const struct point *p)
{
    bool finite = point_is_finite(from);
    *curve = (struct curve){.degree = degree, .p = {from}};
    for (int i = 0; i < degree; i++) {
        curve->p[i + 1] = p[i];
        finite = finite && point_is_finite(p[i]);
    }
    return finite;
}

bool path_tight_box(const struct path *path, struct box *box)
{
    const struct point *p = path->points;
    struct point start = {0, 0}, current = {0, 0};
    bool any = false;
    for (size_t i = 0; i < path->element_count; i++) {
        enum path_element element = path->elements[i];
        int points = path_element_points[element];
        struct curve curve;
        if (element == PATH_CLOSE) {
            current = start;
            continue;
        }
        if (points > 1 && read_curve(&curve, points, current, p))
            box_add_curve(box, &any, &curve);
        else
            box_add(box, &any, p[points - 1]);
        current = p[points - 1];
        if (element == PATH_MOVE)
            start = current;
        p += points;
    }
    return any;
}

bool path_is_rect(const struct path *path, struct box *box)
{
    static const uint8_t elements[6] = {PATH_MOVE, PATH_LINE, PATH_LINE,
                                        PATH_LINE, PATH_LINE, PATH_CLOSE};
    const struct point *p = path->points;
    size_t count = path->element_count, points = path->point_count;
    if (points < 4 || points > 5 || count < points || count > points + 1)
        return false;
    for (size_t i = 0; i < points; i++) {
        if (path->elements[i] != elements[i] || !point_is_finite(p[i]))
            return false;
    }
    if (count > points && path->elements[points] != PATH_CLOSE)
        return false;
    // Three sides and no close leave the fourth side open.
    if (points == 4 && count == 4)
        return false;
    if (points == 5 && (p[4].x != p[0].x || p[4].y != p[0].y))
        return false;
    bool x_first = p[0].y == p[1].y && p[1].x == p[2].x && p[2].y == p[3].y && p[3].x == p[0].x;
    bool y_first = p[0].x == p[1].x && p[1].y == p[2].y && p[2].x == p[3].x && p[3].y == p[0].y;
    if (!x_first && !y_first)
        return false;
    bool any = false;
    struct box found;
    box_add(&found, &any, p[0]);
    box_add(&found, &any, p[2]);
    if (box)
        *box = found;
    return true;
}

// ---- winding ----
//
// The crossings of a ray from p to the right, upwards 1 and downwards -1. A point on the path
// is answered as if it lay at (x + e^(3/4), y + e) for a vanishing e. That gives a sloped or
// vertical edge's points to the side of larger x, and those of a horizontal edge, or of the
// place where a curve runs horizontally, to the side of larger y. Being one shift for all
// edges, it is consistent at every vertex.

// Whether a part that goes from y0 to y1 crosses the ray's height, and which way.
static int direction(double y0, double y1, double y)
{
    if (y0 <= y && y < y1)
        return 1;
    if (y1 <= y && y < y0)
        return -1;
    return 0;
}

static int line_winding(struct point a, struct point b, struct point p)
{
    int way = direction(a.y, b.y, p.y);
    if (way == 0 || (p.x >= a.x && p.x >= b.x))
        return 0;
    if (p.x < a.x && p.x < b.x)
        return way;
    // Keeps the products below in range. A power of two changes no digit.
    double big = fmax(fmax(fmax(fabs(a.x), fabs(a.y)), fmax(fabs(b.x), fabs(b.y))), fabs(p.x));
    double scale = big > 0x1p300 ? 0x1p-700 : big < 0x1p-300 ? 0x1p700 : 1;
    double ax = a.x * scale, ay = a.y * scale;
    double dx = b.x * scale - ax, dy = b.y * scale - ay;
    double side = dx * (p.y * scale - ay) - (p.x * scale - ax) * dy;
    return (way > 0 ? side > 0 : side < 0) ? way : 0;
}

// For p at the height of a monotone part's lower end: whether the part, just above that end,
// is to the right of p. `toward` is 1 when the lower end is p[0], else -1.
static bool right_of_lower_end(const struct curve *curve, int toward, struct point p)
{
    const struct point *end = toward > 0 ? &curve->p[0] : &curve->p[curve->degree];
    if (end->x != p.x)
        return end->x > p.x;
    // The first control value that differs tells how fast a coordinate leaves the end. Only
    // where x is faster than y does the curve run horizontally there.
    for (int i = 1; i <= curve->degree; i++) {
        const struct point *q = end + toward * i;
        if (q->y != end->y)
            return false;
        if (q->x != end->x)
            return q->x > end->x;
    }
    return false;
}

// A part whose y only rises or only falls is halved until the box of its control points lies
// on one side of p.
static int monotone_winding(struct curve curve, struct point p)
{
    int degree = curve.degree;
    int way = direction(curve.p[0].y, curve.p[degree].y, p.y);
    if (way == 0)
        return 0;
    for (int round = 0; round < 80; round++) {
        struct box box = hull(&curve);
        if (p.x < box.x0)
            return way;
        if (p.x > box.x1)
            return 0;
        if (curve.p[way > 0 ? 0 : degree].y == p.y)
            return right_of_lower_end(&curve, way, p) ? way : 0;
        struct curve first, second;
        split(&curve, 0.5, &first, &second);
        curve = direction(first.p[0].y, first.p[degree].y, p.y) ? first : second;
    }
    // Both ends are the same but for the last digits.
    return curve.p[0].x > p.x ? way : 0;
}

static int curve_winding(const struct curve *curve, struct point p)
{
    int degree = curve->degree;
    struct box box = hull(curve);
    if (p.y < box.y0 || p.y > box.y1 || p.x > box.x1)
        return 0;
    if (p.x < box.x0)
        return direction(curve->p[0].y, curve->p[degree].y, p.y);
    double ys[4] = {curve->p[0].y, curve->p[1].y, curve->p[2].y, curve->p[3].y};
    double t[2];
    int count = extrema(ys, degree, t);
    int winding = 0;
    double done = 0;
    struct curve rest = *curve;
    for (int i = 0; i < count; i++) {
        struct curve first, second;
        split(&rest, (t[i] - done) / (1 - done), &first, &second);
        // Exactly horizontal at the extremum, whatever rounding did.
        first.p[degree - 1].y = second.p[1].y = second.p[0].y;
        winding += monotone_winding(first, p);
        rest = second;
        done = t[i];
    }
    return winding + monotone_winding(rest, p);
}

int path_winding(const struct path *path, const struct affine *m, struct point p)
{
    p = point_map(m, p);
    if (!point_is_finite(p))
        return 0;
    const struct point *q = path->points;
    struct point start = {0, 0}, current = {0, 0};
    long long total = 0, subpath = 0;
    bool finite = true; // the subpath has no point that is not; otherwise it counts as empty
    for (size_t i = 0; i < path->element_count; i++) {
        enum path_element element = path->elements[i];
        int points = path_element_points[element];
        if (element == PATH_MOVE || element == PATH_CLOSE) {
            subpath += line_winding(current, start, p);
            total += finite ? subpath : 0;
            subpath = 0;
            if (element == PATH_MOVE)
                start = *q;
            current = start;
            finite = point_is_finite(start);
        }
        else {
            struct curve curve;
            struct point end = q[points - 1];
            if (points > 1 && read_curve(&curve, points, current, q))
                subpath += curve_winding(&curve, p);
            else
                subpath += line_winding(current, end, p);
            finite = finite && point_is_finite(end);
            current = end;
        }
        q += points;
    }
    subpath += line_winding(current, start, p);
    total += finite ? subpath : 0;
    return total > INT_MAX ? INT_MAX : total < -INT_MAX ? -INT_MAX : (int)total;
}
