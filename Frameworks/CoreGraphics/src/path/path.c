// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// Storage and builders. A builder that adds several elements first makes room for all of
// them, so a failed allocation leaves the path as it was.

#include "path_internal.h"

#include <float.h>
#include <stdlib.h>
#include <string.h>

#define HALF_PI 1.57079632679489661923
#define TWO_PI 6.28318530717958647693
// 4/3 tan(pi/8): the control distance of a cubic for a quarter of the unit circle.
#define QUARTER_CONTROL 0.55228474983079339840

const uint8_t path_element_points[5] = {1, 1, 2, 3, 0};

void path_init(struct path *path)
{
    memset(path, 0, sizeof *path);
}

void path_destroy(struct path *path)
{
    free(path->elements);
    free(path->points);
    path_init(path);
}

void path_reset(struct path *path)
{
    path->element_count = 0;
    path->point_count = 0;
    path->start = path->current = (struct point){0, 0};
    path->has_current = false;
}

// The capacity for `count + more` items of `size` bytes: doubled, or 0 when it overflows.
static size_t grown_capacity(size_t capacity, size_t count, size_t more, size_t size)
{
    size_t most = SIZE_MAX / size;
    if (more > most || count > most - more)
        return 0;
    size_t need = count + more;
    size_t next = capacity > most / 2 ? most : capacity * 2;
    if (next < 16)
        next = 16;
    return next < need ? need : next;
}

static bool reserve(struct path *path, size_t elements, size_t points)
{
    if (elements > path->element_capacity - path->element_count) {
        size_t n = grown_capacity(path->element_capacity, path->element_count, elements, 1);
        uint8_t *grown = n ? realloc(path->elements, n) : NULL;
        if (!grown)
            return false;
        path->elements = grown;
        path->element_capacity = n;
    }
    if (points > path->point_capacity - path->point_count) {
        size_t n =
            grown_capacity(path->point_capacity, path->point_count, points, sizeof(struct point));
        struct point *grown = n ? realloc(path->points, n * sizeof *grown) : NULL;
        if (!grown)
            return false;
        path->points = grown;
        path->point_capacity = n;
    }
    return true;
}

// ---- adding where there is room ----

static void put_element(struct path *path, enum path_element element)
{
    path->elements[path->element_count++] = (uint8_t)element;
}

static void put_point(struct path *path, const struct affine *m, double x, double y)
{
    path->current = point_map(m, (struct point){x, y});
    path->points[path->point_count++] = path->current;
}

static void put_move(struct path *path, const struct affine *m, double x, double y)
{
    put_element(path, PATH_MOVE);
    put_point(path, m, x, y);
    path->start = path->current;
    path->has_current = true;
}

static bool last_is_close(const struct path *path)
{
    return path->element_count > 0 && path->elements[path->element_count - 1] == PATH_CLOSE;
}

// After a close, the move that starts the next subpath. It needs room for one more element
// and point, which every builder reserves.
static void put_restart(struct path *path)
{
    if (last_is_close(path))
        put_move(path, NULL, path->start.x, path->start.y);
}

static void put_line(struct path *path, const struct affine *m, double x, double y)
{
    put_restart(path);
    put_element(path, PATH_LINE);
    put_point(path, m, x, y);
}

static void put_cubic(struct path *path, const struct affine *m, struct point c1, struct point c2,
                      struct point p)
{
    put_restart(path);
    put_element(path, PATH_CUBIC);
    put_point(path, m, c1.x, c1.y);
    put_point(path, m, c2.x, c2.y);
    put_point(path, m, p.x, p.y);
}

static void put_close(struct path *path)
{
    put_element(path, PATH_CLOSE);
    path->current = path->start;
}

// ---- builders ----

bool path_move(struct path *path, const struct affine *m, double x, double y)
{
    if (!reserve(path, 1, 1))
        return false;
    put_move(path, m, x, y);
    return true;
}

bool path_line(struct path *path, const struct affine *m, double x, double y)
{
    if (!path->has_current)
        return true;
    if (!reserve(path, 2, 2))
        return false;
    put_line(path, m, x, y);
    return true;
}

bool path_quad(struct path *path, const struct affine *m, double cx, double cy, double x, double y)
{
    if (!path->has_current)
        return true;
    if (!reserve(path, 2, 3))
        return false;
    put_restart(path);
    put_element(path, PATH_QUAD);
    put_point(path, m, cx, cy);
    put_point(path, m, x, y);
    return true;
}

bool path_cubic(struct path *path, const struct affine *m, double c1x, double c1y, double c2x,
                double c2y, double x, double y)
{
    if (!path->has_current)
        return true;
    if (!reserve(path, 2, 4))
        return false;
    put_cubic(path, m, (struct point){c1x, c1y}, (struct point){c2x, c2y}, (struct point){x, y});
    return true;
}

// Closing a closed subpath again, or an empty path, does nothing.
bool path_close(struct path *path)
{
    if (!path->has_current || last_is_close(path))
        return true;
    if (!reserve(path, 1, 0))
        return false;
    put_close(path);
    return true;
}

static void make_positive(double *origin, double *size)
{
    if (*size < 0) {
        *origin += *size;
        *size = -*size;
    }
}

bool path_rect(struct path *path, const struct affine *m, double x, double y, double w, double h)
{
    if (!reserve(path, 5, 4))
        return false;
    make_positive(&x, &w);
    make_positive(&y, &h);
    put_move(path, m, x, y);
    put_line(path, m, x + w, y);
    put_line(path, m, x + w, y + h);
    put_line(path, m, x, y + h);
    put_close(path);
    return true;
}

bool path_ellipse(struct path *path, const struct affine *m, double x, double y, double w, double h)
{
    if (!reserve(path, 6, 13))
        return false;
    make_positive(&x, &w);
    make_positive(&y, &h);
    double x1 = x + w, y1 = y + h;
    double cx = x + w / 2, cy = y + h / 2;
    double kx = w / 2 * QUARTER_CONTROL, ky = h / 2 * QUARTER_CONTROL;
    put_move(path, m, x1, cy);
    put_cubic(path, m, (struct point){x1, cy + ky}, (struct point){cx + kx, y1},
              (struct point){cx, y1});
    put_cubic(path, m, (struct point){cx - kx, y1}, (struct point){x, cy + ky},
              (struct point){x, cy});
    put_cubic(path, m, (struct point){x, cy - ky}, (struct point){cx - kx, y},
              (struct point){cx, y});
    put_cubic(path, m, (struct point){cx + kx, y}, (struct point){x1, cy - ky},
              (struct point){x1, cy});
    put_close(path);
    return true;
}

// Starts after the minimum corner, on the side of minimum y, and runs as a rectangle does.
bool path_round_rect(struct path *path, const struct affine *m, double x, double y, double w,
                     double h, double corner_w, double corner_h)
{
    if (!(corner_w > 0) || !(corner_h > 0))
        return path_rect(path, m, x, y, w, h);
    if (!reserve(path, 10, 17))
        return false;
    make_positive(&x, &w);
    make_positive(&y, &h);
    double rx = corner_w > w / 2 ? w / 2 : corner_w;
    double ry = corner_h > h / 2 ? h / 2 : corner_h;
    double x1 = x + w, y1 = y + h;
    // From a corner of the box to its control points.
    double kx = rx * (1 - QUARTER_CONTROL), ky = ry * (1 - QUARTER_CONTROL);
    put_move(path, m, x + rx, y);
    put_line(path, m, x1 - rx, y);
    put_cubic(path, m, (struct point){x1 - kx, y}, (struct point){x1, y + ky},
              (struct point){x1, y + ry});
    put_line(path, m, x1, y1 - ry);
    put_cubic(path, m, (struct point){x1, y1 - ky}, (struct point){x1 - kx, y1},
              (struct point){x1 - rx, y1});
    put_line(path, m, x + rx, y1);
    put_cubic(path, m, (struct point){x + kx, y1}, (struct point){x, y1 - ky},
              (struct point){x, y1 - ry});
    put_line(path, m, x, y + ry);
    put_cubic(path, m, (struct point){x, y + ky}, (struct point){x + kx, y},
              (struct point){x + rx, y});
    put_close(path);
    return true;
}

// ---- arcs ----

// The unit vector at an angle. Whole quarter turns, as near as a double can name them, are
// exact; the library's cos(pi/2) is 6e-17.
static struct point unit_at(double angle)
{
    double quarters = angle / HALF_PI;
    if (fabs(quarters) <= 4096) {
        double whole = floor(quarters + 0.5);
        if (fabs(angle - whole * HALF_PI) <= 4 * DBL_EPSILON * fabs(angle)) {
            switch ((int)whole & 3) {
            case 0:
                return (struct point){1, 0};
            case 1:
                return (struct point){0, 1};
            case 2:
                return (struct point){-1, 0};
            default:
                return (struct point){0, -1};
            }
        }
    }
    return (struct point){cos(angle), sin(angle)};
}

// `u` turned a quarter, towards +y from +x when `side` is 1 and the other way when it is -1.
static struct point quarter_turn(struct point u, double side)
{
    return (struct point){-u.y * side, u.x * side};
}

static struct point around(struct point centre, double radius, struct point u)
{
    return (struct point){centre.x + radius * u.x, centre.y + radius * u.y};
}

// One cubic about `centre` from the direction `u` to `v`, at most about a quarter turn apart.
static void put_arc_piece(struct path *path, const struct affine *m, struct point centre,
                          double radius, struct point u, struct point v, double side, double k)
{
    struct point pu = quarter_turn(u, side), pv = quarter_turn(v, side);
    struct point c1 = {u.x + k * pu.x, u.y + k * pu.y};
    struct point c2 = {v.x - k * pv.x, v.y - k * pv.y};
    put_cubic(path, m, around(centre, radius, c1), around(centre, radius, c2),
              around(centre, radius, v));
}

// Whole quarter turns from `u`, then the rest up to `v`. `quarters` is their number.
static void put_arc(struct path *path, const struct affine *m, struct point centre, double radius,
                    struct point u, struct point v, double side, int quarters)
{
    for (int i = 0; i < quarters; i++) {
        struct point next = quarter_turn(u, side);
        put_arc_piece(path, m, centre, radius, u, next, side, QUARTER_CONTROL);
        u = next;
    }
    if (u.x == v.x && u.y == v.y)
        return;
    // 4/3 tan(angle/4) from the cosine and sine of the angle, with no function but sqrt.
    double c = u.x * v.x + u.y * v.y;
    double s = (u.x * v.y - u.y * v.x) * side;
    double half_c = sqrt((1 + c) / 2);
    double half_s = s / (2 * half_c);
    put_arc_piece(path, m, centre, radius, u, v, side, 4.0 / 3.0 * (half_s / (1 + half_c)));
}

// `turn` is how far the arc goes, 0 to a full turn.
static bool add_arc(struct path *path, const struct affine *m, double x, double y, double radius,
                    double start, double end, double turn, double side)
{
    if (!reserve(path, 7, 17))
        return false;
    struct point centre = {x, y};
    struct point u = unit_at(start);
    struct point first = around(centre, radius, u);
    if (path->has_current)
        put_line(path, m, first.x, first.y);
    else
        put_move(path, m, first.x, first.y);
    if (turn == 0)
        return true;
    if (isnan(turn)) {
        // An angle that is not a number: one curve of such points.
        put_arc_piece(path, m, centre, radius, u, (struct point){NAN, NAN}, side, 0);
        return true;
    }
    if (turn >= TWO_PI) {
        put_arc(path, m, centre, radius, u, u, side, 4);
        return true;
    }
    // A sweep that is a whole number of quarters but for rounding gets that many cubics; the
    // last one then ends at `end`, not at the quarter.
    double pieces = ceil(turn / HALF_PI - 1e-9);
    int quarters = pieces < 1 ? 0 : (int)pieces - 1;
    struct point v = unit_at(end);
    put_arc(path, m, centre, radius, u, v, side, quarters);
    return true;
}

bool path_arc(struct path *path, const struct affine *m, double x, double y, double radius,
              double start, double end, bool clockwise)
{
    double turn = clockwise ? start - end : end - start;
    if (turn >= TWO_PI)
        turn = TWO_PI;
    else {
        turn = fmod(turn, TWO_PI);
        if (turn < 0)
            turn += TWO_PI;
    }
    return add_arc(path, m, x, y, radius, start, end, turn, clockwise ? -1 : 1);
}

bool path_relative_arc(struct path *path, const struct affine *m, double x, double y, double radius,
                       double start, double delta)
{
    double turn = fabs(delta);
    if (turn >= TWO_PI)
        turn = TWO_PI;
    return add_arc(path, m, x, y, radius, start, start + delta, turn, delta < 0 ? -1 : 1);
}

// The unit vector from `a` to `b`. False when there is none.
static bool unit_between(struct point a, struct point b, struct point *u)
{
    double dx = b.x - a.x, dy = b.y - a.y;
    double big = fmax(fabs(dx), fabs(dy));
    if (!(big > 0) || !isfinite(dx) || !isfinite(dy))
        return false;
    dx /= big;
    dy /= big;
    double length = sqrt(dx * dx + dy * dy);
    *u = (struct point){dx / length, dy / length};
    return true;
}

// The point that `m` maps to `p`. False when there is none or many.
static bool unmap(const struct affine *m, struct point p, struct point *q)
{
    if (!m) {
        *q = p;
        return true;
    }
    double det = m->a * m->d - m->b * m->c;
    if (!isfinite(det) || det == 0)
        return false;
    double x = p.x - m->tx, y = p.y - m->ty;
    *q = (struct point){(m->d * x - m->c * y) / det, (m->a * y - m->b * x) / det};
    return true;
}

// The arc that touches the lines from the current point to (x1, y1) and from there to (x2, y2).
// Where there is no such arc (coincident or collinear points, no radius), a line to (x1, y1).
bool path_arc_to(struct path *path, const struct affine *m, double x1, double y1, double x2,
                 double y2, double radius)
{
    if (!path->has_current)
        return true;
    struct point from, corner = {x1, y1}, u, v;
    if (!(radius > 0) || !isfinite(radius) || !unmap(m, path->current, &from) ||
        !unit_between(from, corner, &u) || !unit_between(corner, (struct point){x2, y2}, &v))
        return path_line(path, m, x1, y1);
    double c = u.x * v.x + u.y * v.y;
    double s = u.x * v.y - u.y * v.x; // of the turn at the corner
    if (fabs(s) < 1e-12)
        return path_line(path, m, x1, y1);
    if (!reserve(path, 5, 11))
        return false;
    double side = s < 0 ? -1 : 1;
    // radius * tan(turn / 2), without cancellation for either sign of the cosine
    double distance = radius * (c > 0 ? fabs(s) / (1 + c) : (1 - c) / fabs(s));
    struct point first = {corner.x - u.x * distance, corner.y - u.y * distance};
    struct point inward = quarter_turn(u, side);
    struct point centre = around(first, radius, inward);
    struct point nu = {-inward.x, -inward.y};
    struct point nv = quarter_turn(v, -side);
    put_line(path, m, first.x, first.y);
    put_arc(path, m, centre, radius, nu, nv, side, c < -1e-9 ? 1 : 0);
    return true;
}

bool path_append(struct path *path, const struct affine *m, const struct path *other)
{
    size_t elements = other->element_count, points = other->point_count;
    if (elements == 0)
        return true;
    if (!reserve(path, elements, points))
        return false;
    // `other` may be `path` itself, so everything of it is read after the growth.
    memcpy(path->elements + path->element_count, other->elements, elements);
    for (size_t i = 0; i < points; i++)
        path->points[path->point_count + i] = point_map(m, other->points[i]);
    path->start = point_map(m, other->start);
    path->current = point_map(m, other->current);
    path->has_current = other->has_current;
    path->element_count += elements;
    path->point_count += points;
    return true;
}

bool path_copy(struct path *to, const struct path *from, const struct affine *m)
{
    if (to == from) {
        for (size_t i = 0; i < to->point_count; i++)
            to->points[i] = point_map(m, to->points[i]);
        to->start = point_map(m, to->start);
        to->current = point_map(m, to->current);
        return true;
    }
    // Room is made behind the old contents, which are only given up once it is there.
    size_t elements = from->element_count, points = from->point_count;
    if (!reserve(to, elements > to->element_count ? elements - to->element_count : 0,
                 points > to->point_count ? points - to->point_count : 0))
        return false;
    path_reset(to);
    return path_append(to, m, from);
}

static bool same_number(double a, double b)
{
    return a == b || (isnan(a) && isnan(b));
}

// A copy equals its original, so two coordinates that are not numbers are the same.
bool path_equal(const struct path *a, const struct path *b)
{
    if (a->element_count != b->element_count || a->point_count != b->point_count)
        return false;
    if (a->element_count > 0 && memcmp(a->elements, b->elements, a->element_count) != 0)
        return false;
    for (size_t i = 0; i < a->point_count; i++) {
        if (!same_number(a->points[i].x, b->points[i].x) ||
            !same_number(a->points[i].y, b->points[i].y))
            return false;
    }
    return true;
}

// ---- a path as a sink ----

static bool sink_move(void *context, struct point p)
{
    return path_move(context, NULL, p.x, p.y);
}

static bool sink_line(void *context, struct point p)
{
    return path_line(context, NULL, p.x, p.y);
}

static bool sink_cubic(void *context, struct point c1, struct point c2, struct point p)
{
    return path_cubic(context, NULL, c1.x, c1.y, c2.x, c2.y, p.x, p.y);
}

static bool sink_close(void *context)
{
    return path_close(context);
}

struct path_sink path_sink_to(struct path *path)
{
    return (struct path_sink){path, sink_move, sink_line, sink_cubic, sink_close};
}
