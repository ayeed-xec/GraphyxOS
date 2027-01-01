// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// Questions about a path: its boxes, whether it is a rectangle, and the winding number.

#include "path_internal.h"

#include <limits.h>

// The box as path.h describes it. `box` is made of points that were all included in box_nothing.
static void box_finish(struct box *box)
{
    bool x = box->x0 <= box->x1, y = box->y0 <= box->y1;
    if (x && !y)
        box->y0 = box->y1 = 0;
    if (y && !x)
        box->x0 = box->x1 = 0;
}

bool path_control_box(const struct path *path, struct box *box)
{
    size_t count = path->element_count;
    if (count == 0 && !path->derived)
        return false;
    *box = path->box;
    if (count > 0 && path->elements[count - 1] == PATH_MOVE)
        box_include(box, path->points[path->point_count - 1]);
    box_finish(box);
    return true;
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

static struct box hull(const struct curve *curve)
{
    struct box box = box_nothing;
    for (int i = 0; i <= curve->degree; i++)
        box_include(&box, curve->p[i]);
    return box;
}

// Widens a range to one coordinate of a curve, whose end points it has already. A coordinate that
// is not finite somewhere has only those.
static void range_add_curve(double *low, double *high, const double v[4], int degree)
{
    double least = v[0], most = v[0], t[2];
    for (int i = 0; i <= degree; i++) {
        if (!isfinite(v[i]))
            return;
        least = fmin(least, v[i]);
        most = fmax(most, v[i]);
    }
    if (least >= *low && most <= *high)
        return;
    int count = extrema(v, degree, t);
    for (int i = 0; i < count; i++) {
        double q[4] = {v[0], v[1], v[2], v[3]};
        for (int n = degree; n > 0; n--) {
            for (int j = 0; j < n; j++)
                q[j] = mix(q[j], q[j + 1], t[i]);
        }
        *low = fmin(*low, q[0]);
        *high = fmax(*high, q[0]);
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
    if (path->element_count == 0 && !path->derived)
        return false;
    *box = box_nothing;
    for (size_t i = 0; i < path->element_count; i++) {
        enum path_element element = path->elements[i];
        int points = path_element_points[element];
        if (element == PATH_CLOSE) {
            current = start;
            continue;
        }
        struct point end = p[points - 1];
        box_include(box, end);
        if (points > 1) {
            struct point q[4] = {current, p[0], p[1], points > 2 ? p[2] : p[1]};
            double xs[4] = {q[0].x, q[1].x, q[2].x, q[3].x};
            double ys[4] = {q[0].y, q[1].y, q[2].y, q[3].y};
            range_add_curve(&box->x0, &box->x1, xs, points);
            range_add_curve(&box->y0, &box->y1, ys, points);
        }
        current = end;
        if (element == PATH_MOVE)
            start = current;
        p += points;
    }
    // Rounding must not put it outside the box of the control points.
    struct box all;
    (void)path_control_box(path, &all);
    box->x0 = fmax(box->x0, all.x0);
    box->y0 = fmax(box->y0, all.y0);
    box->x1 = fmin(box->x1, all.x1);
    box->y1 = fmin(box->y1, all.y1);
    box_finish(box);
    return true;
}

// The elements must be a move, three lines and a close, or a fourth line back to the start
// before the close: without the close it is none (coregraphics/path:is-rect, four-lines-back).
// Nor is a rectangle that was added right after a move (case move-rect).
bool path_is_rect(const struct path *path, struct box *box)
{
    const struct point *p = path->points;
    size_t points = path->point_count;
    if (path->is_rect) {
        struct point q = path->rect_origin, size = path->rect_size;
        if (box)
            *box = (struct box){q.x, q.y, q.x + size.x, q.y + size.y};
        return true;
    }
    if (points < 4 || points > 5 || path->element_count != points + 1 || path->rect_after_move)
        return false;
    for (size_t i = 0; i <= points; i++) {
        enum path_element want = i == 0 ? PATH_MOVE : i < points ? PATH_LINE : PATH_CLOSE;
        if (path->elements[i] != want || (i < points && !point_is_finite(p[i])))
            return false;
    }
    if (points == 5 && (p[4].x != p[0].x || p[4].y != p[0].y))
        return false;
    bool x_first = p[0].y == p[1].y && p[1].x == p[2].x && p[2].y == p[3].y && p[3].x == p[0].x;
    bool y_first = p[0].x == p[1].x && p[1].y == p[2].y && p[2].x == p[3].x && p[3].y == p[0].y;
    // One without an area is a rectangle only when it was added as one.
    if ((!x_first && !y_first) || p[0].x == p[2].x || p[0].y == p[2].y)
        return false;
    if (box) {
        *box = box_nothing;
        box_include(box, p[0]);
        box_include(box, p[2]);
    }
    return true;
}

// ---- winding ----
//
// The crossings of a ray from p to the right, upwards 1 and downwards -1. A part has its lower
// end and not its upper one. A point on the path itself is found on the way.

// Whether a part that goes from y0 to y1 crosses the ray's height, and which way.
static int direction(double y0, double y1, double y)
{
    if (y0 <= y && y < y1)
        return 1;
    if (y1 <= y && y < y0)
        return -1;
    return 0;
}

static int line_winding(struct point a, struct point b, struct point p, bool *on_edge)
{
    if (p.y < fmin(a.y, b.y) || p.y > fmax(a.y, b.y) || p.x > fmax(a.x, b.x))
        return 0;
    int way = direction(a.y, b.y, p.y);
    if (p.x < a.x && p.x < b.x)
        return way;
    // Keeps the products below in range. A power of two changes no digit.
    double big = fmax(fmax(fmax(fabs(a.x), fabs(a.y)), fmax(fabs(b.x), fabs(b.y))), fabs(p.x));
    double scale = big > 0x1p300 ? 0x1p-700 : big < 0x1p-300 ? 0x1p700 : 1;
    double ax = a.x * scale, ay = a.y * scale;
    double dx = b.x * scale - ax, dy = b.y * scale - ay;
    double side = dx * (p.y * scale - ay) - (p.x * scale - ax) * dy;
    if (side == 0)
        *on_edge = true;
    return (way > 0 ? side > 0 : side < 0) ? way : 0;
}

// A part whose y only rises or only falls is halved until the box of its control points lies
// on one side of p.
static int monotone_winding(struct curve curve, struct point p, bool *on_edge)
{
    int degree = curve.degree;
    for (int round = 0; round < 80; round++) {
        struct box box = hull(&curve);
        if (p.x > box.x1 || p.y < box.y0 || p.y > box.y1)
            return 0;
        struct point a = curve.p[0], b = curve.p[degree];
        int way = direction(a.y, b.y, p.y);
        if (p.x < box.x0)
            return way;
        if (same_point(a, p) || same_point(b, p)) {
            *on_edge = true;
            return 0;
        }
        // At the height of the upper end nothing is crossed, and the lower end decides alone.
        if (a.y != b.y && way == 0)
            return 0;
        if (way != 0 && (way > 0 ? a.y : b.y) == p.y)
            return (way > 0 ? a.x : b.x) > p.x ? way : 0;
        struct curve first, second;
        curve_split(&curve, 0.5, &first, &second);
        // A level part is searched along x, for a point on it only.
        bool in_first = way != 0 ? direction(first.p[0].y, first.p[degree].y, p.y) != 0
                                 : (p.x <= first.p[degree].x) == (a.x <= b.x);
        curve = in_first ? first : second;
    }
    // Both ends are the same as p but for the last digits.
    *on_edge = true;
    return 0;
}

static int curve_winding(const struct curve *curve, struct point p, bool *on_edge)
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
        curve_split(&rest, (t[i] - done) / (1 - done), &first, &second);
        // Exactly horizontal at the extremum, whatever rounding did.
        first.p[degree - 1].y = second.p[1].y = second.p[0].y;
        winding += monotone_winding(first, p, on_edge);
        rest = second;
        done = t[i];
    }
    return winding + monotone_winding(rest, p, on_edge);
}

int path_winding(const struct path *path, const struct affine *m, struct point p)
{
    p = point_map(m, p);
    if (!point_is_finite(p) || path->element_count == 0)
        return 0;
    const struct point *q = path->points;
    struct point start = path->points[0], current = start;
    long long total = 0, subpath = 0;
    bool on_edge = false, touched = false;
    bool finite = true; // the subpath has no point that is not; otherwise it counts as empty
    for (size_t i = 0; i < path->element_count; i++) {
        enum path_element element = path->elements[i];
        int points = path_element_points[element];
        if (element == PATH_MOVE || element == PATH_CLOSE) {
            subpath += line_winding(current, start, p, &touched);
            total += finite ? subpath : 0;
            on_edge = on_edge || (finite && touched);
            subpath = 0;
            touched = false;
            if (element == PATH_MOVE)
                start = *q;
            current = start;
            finite = point_is_finite(start);
        }
        else {
            struct curve curve;
            struct point end = q[points - 1];
            if (points > 1 && read_curve(&curve, points, current, q))
                subpath += curve_winding(&curve, p, &touched);
            else
                subpath += line_winding(current, end, p, &touched);
            finite = finite && point_is_finite(end);
            current = end;
        }
        q += points;
    }
    subpath += line_winding(current, start, p, &touched);
    total += finite ? subpath : 0;
    if (on_edge || (finite && touched))
        return 1;
    return total > INT_MAX ? INT_MAX : total < -INT_MAX ? -INT_MAX : (int)total;
}
