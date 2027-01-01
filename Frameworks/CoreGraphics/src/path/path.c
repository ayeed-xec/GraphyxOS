// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// Storage and builders. A builder that adds several elements first makes room for all of
// them, so a failed allocation leaves the path as it was.

#include "path_internal.h"

#include <stdlib.h>
#include <string.h>

#define HALF_PI 1.57079632679489661923
#define PI 3.14159265358979323846
#define TWO_PI 6.28318530717958647693
// The control distance of a cubic for a quarter of the unit circle, 4/3 tan(pi/8), to the ten
// digits that macOS has (coregraphics/path:build, case ellipse-square).
#define QUARTER_CONTROL 0.5522847498
// An arc's sweep beyond this many quarters loses its whole turns but one.
#define MAX_QUARTERS 4096

const uint8_t path_element_points[5] = {1, 1, 2, 3, 0};

void path_init(struct path *path)
{
    memset(path, 0, sizeof *path);
    path->box = box_nothing;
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
    path->has_current = path->derived = false;
    path->is_rect = path->rect_after_move = false;
    path->box = box_nothing;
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

static bool last_is(const struct path *path, enum path_element element)
{
    return path->element_count > 0 && path->elements[path->element_count - 1] == element;
}

// A move's point counts for the box once something follows it, for until then another move
// replaces it.
static void put_element(struct path *path, enum path_element element)
{
    if (last_is(path, PATH_MOVE))
        box_include(&path->box, path->points[path->point_count - 1]);
    path->elements[path->element_count++] = (uint8_t)element;
    path->is_rect = path->rect_after_move = false;
}

static void put_point(struct path *path, struct point p)
{
    path->points[path->point_count++] = p;
    path->current = p;
    box_include(&path->box, p);
}

// A move right after a move replaces it.
static void put_move(struct path *path, struct point p)
{
    if (last_is(path, PATH_MOVE)) {
        path->element_count--;
        path->point_count--;
    }
    put_element(path, PATH_MOVE);
    path->points[path->point_count++] = p;
    path->start = path->current = p;
    path->has_current = true;
}

static void put_line(struct path *path, struct point p)
{
    put_element(path, PATH_LINE);
    put_point(path, p);
}

static void put_cubic(struct path *path, const struct affine *m, struct point c1, struct point c2,
                      struct point p)
{
    put_element(path, PATH_CUBIC);
    put_point(path, point_map(m, c1));
    put_point(path, point_map(m, c2));
    put_point(path, point_map(m, p));
}

static void put_close(struct path *path)
{
    put_element(path, PATH_CLOSE);
    path->current = path->start;
}

// ---- builders ----

// An element whose end is not finite is not added. Control points may be anything.

bool path_move(struct path *path, const struct affine *m, double x, double y)
{
    struct point p = point_map(m, (struct point){x, y});
    if (!point_is_finite(p))
        return true;
    if (!reserve(path, 1, 1))
        return false;
    put_move(path, p);
    return true;
}

bool path_line(struct path *path, const struct affine *m, double x, double y)
{
    struct point p = point_map(m, (struct point){x, y});
    if (!path->has_current || !point_is_finite(p))
        return true;
    if (!reserve(path, 1, 1))
        return false;
    put_line(path, p);
    return true;
}

bool path_quad(struct path *path, const struct affine *m, double cx, double cy, double x, double y)
{
    struct point p = point_map(m, (struct point){x, y});
    if (!path->has_current || !point_is_finite(p))
        return true;
    if (!reserve(path, 1, 2))
        return false;
    put_element(path, PATH_QUAD);
    put_point(path, point_map(m, (struct point){cx, cy}));
    put_point(path, p);
    return true;
}

bool path_cubic(struct path *path, const struct affine *m, double c1x, double c1y, double c2x,
                double c2y, double x, double y)
{
    if (!path->has_current || !point_is_finite(point_map(m, (struct point){x, y})))
        return true;
    if (!reserve(path, 1, 3))
        return false;
    put_cubic(path, m, (struct point){c1x, c1y}, (struct point){c2x, c2y}, (struct point){x, y});
    return true;
}

// Closing a closed subpath again, or an empty path, does nothing.
bool path_close(struct path *path)
{
    if (!path->has_current || last_is(path, PATH_CLOSE))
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

static bool affine_is_number(const struct affine *m)
{
    return !(isnan(m->a) || isnan(m->b) || isnan(m->c) || isnan(m->d) || isnan(m->tx) ||
             isnan(m->ty));
}

static struct point sum(struct point a, struct point b)
{
    return (struct point){a.x + b.x, a.y + b.y};
}

// Records that the path is one rectangle with this corner and these two sides, if they lie along
// the axes. Its size is kept because corners that are not finite do not give it.
static void note_rect(struct path *path, struct point p, struct point w, struct point h)
{
    bool turned = w.x == 0 && h.y == 0;
    struct point size = turned ? (struct point){h.x, w.y} : (struct point){w.x, h.y};
    if (!(turned || (w.y == 0 && h.x == 0)) || isnan(size.x) || isnan(size.y))
        return;
    make_positive(&p.x, &size.x);
    make_positive(&p.y, &size.y);
    path->is_rect = true;
    path->rect_origin = p;
    path->rect_size = size;
}

// A side of a rectangle without the matrix's translation, and without the products by 0, which an
// infinite length would turn into NaN.
static struct point map_side(const struct affine *m, struct point side)
{
    if (!m)
        return side;
    if (side.y == 0)
        return (struct point){m->a == 0 ? 0 : m->a * side.x, m->b == 0 ? 0 : m->b * side.x};
    return (struct point){m->c == 0 ? 0 : m->c * side.y, m->d == 0 ? 0 : m->d * side.y};
}

// The corner and the sides are mapped, and the other corners are sums of these.
bool path_rect(struct path *path, const struct affine *m, double x, double y, double w, double h)
{
    bool only = path->element_count == 0;
    if (m && !affine_is_number(m))
        return true;
    if (!reserve(path, 5, 4))
        return false;
    make_positive(&x, &w);
    make_positive(&y, &h);
    struct point p = point_map(m, (struct point){x, y});
    struct point along = map_side(m, (struct point){w, 0}), up = map_side(m, (struct point){0, h});
    put_move(path, p);
    put_line(path, sum(p, along));
    put_line(path, sum(sum(p, along), up));
    put_line(path, sum(p, up));
    put_close(path);
    if (only)
        note_rect(path, p, along, up);
    else
        path->rect_after_move = path->element_count == 5;
    return true;
}

bool path_ellipse(struct path *path, const struct affine *m, double x, double y, double w, double h)
{
    if (!reserve(path, 6, 13))
        return false;
    make_positive(&x, &w);
    make_positive(&y, &h);
    double cx = x + w / 2, cy = y + h / 2;
    double x0 = cx - w / 2, y0 = cy - h / 2, x1 = cx + w / 2, y1 = cy + h / 2;
    double kx = w / 2 * QUARTER_CONTROL, ky = h / 2 * QUARTER_CONTROL;
    put_move(path, point_map(m, (struct point){x1, cy}));
    put_cubic(path, m, (struct point){x1, cy + ky}, (struct point){cx + kx, y1},
              (struct point){cx, y1});
    put_cubic(path, m, (struct point){cx - kx, y1}, (struct point){x0, cy + ky},
              (struct point){x0, cy});
    put_cubic(path, m, (struct point){x0, cy - ky}, (struct point){cx - kx, y0},
              (struct point){cx, y0});
    put_cubic(path, m, (struct point){cx + kx, y0}, (struct point){x1, cy - ky},
              (struct point){x1, cy});
    put_close(path);
    return true;
}

// ---- arcs ----

static struct point offset(struct point p, double k, struct point v)
{
    return (struct point){p.x + k * v.x, p.y + k * v.y};
}

// The cubics of an arc about `centre` from `angle`, over `sweep`, which is negative for
// clockwise: one for each quarter and one for the rest, if there is a rest. The order of the sums
// gives the last digits of macOS's points (coregraphics/path:arc and build). Returns the end
// before it is mapped.
static struct point put_arc(struct path *path, const struct affine *m, struct point centre,
                            double radius, double angle, double sweep)
{
    double side = sweep < 0 ? -1 : 1, turn = fabs(sweep);
    double quarters = floor(turn / HALF_PI), rest = turn - quarters * HALF_PI;
    double c = radius * cos(angle), s = radius * sin(angle);
    // From the centre to where the arc is, and to where it is a quarter later.
    struct point u = {c, s}, v = {-side * s, side * c};
    if (HALF_PI - rest < 1e-9) { // a whole quarter but for rounding
        quarters++;
        rest = 0;
    }
    for (int i = 0; i < (int)quarters; i++) {
        struct point to = offset(centre, 1, v);
        put_cubic(path, m, offset(offset(centre, 1, u), QUARTER_CONTROL, v),
                  offset(to, QUARTER_CONTROL, u), to);
        struct point back = {-u.x, -u.y};
        u = v;
        v = back;
    }
    // A sweep of 1e-9 gives no curve, one of 0.01 does; nothing between them was measured.
    if (!(rest > 1e-8))
        return offset(centre, 1, u);
    // The last end comes from its own angle and not from `rest`.
    double k = 4.0 / 3.0 * tan(rest / 4);
    struct point w = {radius * cos(angle + sweep), radius * sin(angle + sweep)};
    struct point end = offset(centre, 1, w), back = {side * w.y, -side * w.x};
    put_cubic(path, m, offset(offset(centre, 1, u), k, v), offset(end, k, back), end);
    return end;
}

static struct point on_circle(struct point centre, double radius, double angle)
{
    return (struct point){centre.x + radius * cos(angle), centre.y + radius * sin(angle)};
}

// The points of an arc may be anything, so they are added without a look at them.
static bool add_arc(struct path *path, const struct affine *m, struct point centre, double radius,
                    double start, double sweep)
{
    bool first = !path->has_current;
    if (isinf(sweep))
        return true;
    if (fabs(sweep) > MAX_QUARTERS * HALF_PI)
        sweep = fmod(sweep, TWO_PI) + copysign(TWO_PI, sweep);
    size_t most = isnan(sweep) ? 0 : (size_t)(fabs(sweep) / HALF_PI) + 2;
    if (!reserve(path, 1 + most, 1 + 3 * most))
        return false;
    struct point from = point_map(m, on_circle(centre, radius, start));
    if (first)
        put_move(path, from);
    else
        put_line(path, from);
    // An angle that is not a number gives no curve.
    if (isnan(sweep) || isnan(start))
        return true;
    (void)put_arc(path, m, centre, radius, start, sweep);
    return true;
}

// The current point after an arc that began the path: made from the end angle, which the last
// cubic's end equals but for rounding.
static void set_arc_end(struct path *path, const struct affine *m, struct point centre,
                        double radius, double end)
{
    struct point p = point_map(m, on_circle(centre, radius, end));
    if (point_is_finite(p))
        path->current = p;
}

// The number of full turns that is at least `angle`, which is not negative.
static double turns_over(double angle)
{
    return ceil(angle / TWO_PI);
}

bool path_arc(struct path *path, const struct affine *m, double x, double y, double radius,
              double start, double end, bool clockwise)
{
    struct point centre = {x, y};
    double sweep = end - start;
    bool first = !path->has_current;
    bool from_end = first && sweep < TWO_PI; // see set_arc_end
    if (isfinite(sweep)) {
        // The end goes round until it lies ahead; clockwise it is the start that does.
        if (clockwise && sweep == TWO_PI)
            sweep = -TWO_PI;
        else if (clockwise && sweep > 0) {
            start += turns_over(sweep) * TWO_PI;
            sweep = fmin(end - start, 0);
            from_end = first;
        }
        else if (!clockwise && sweep < 0) {
            end += turns_over(-sweep) * TWO_PI;
            sweep = fmax(end - start, 0);
        }
    }
    if (!add_arc(path, m, centre, radius, start, sweep))
        return false;
    if (from_end && fabs(sweep) <= TWO_PI)
        set_arc_end(path, m, centre, radius, start + sweep);
    return true;
}

bool path_relative_arc(struct path *path, const struct affine *m, double x, double y, double radius,
                       double start, double delta)
{
    struct point centre = {x, y};
    bool first = !path->has_current;
    if (!add_arc(path, m, centre, radius, start, delta))
        return false;
    if (first && path->has_current && fabs(delta) <= TWO_PI)
        set_arc_end(path, m, centre, radius, start + delta);
    return true;
}

bool unit_between(struct point a, struct point b, struct point *u)
{
    double dx = b.x - a.x, dy = b.y - a.y;
    double big = fmax(fabs(dx), fabs(dy));
    if (!(big > 0) || !isfinite(dx) || !isfinite(dy))
        return false;
    // Squares of these could overflow, or be too small for a double.
    if (big > 1e150 || big < 1e-150) {
        dx /= big;
        dy /= big;
    }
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

// An arc that touches two lines: a line to its start, then its sweep.
struct fillet {
    struct point centre;
    double angle, sweep;
};

// The arc from the line `from` to `corner` to the line from there to `to`. False when the three
// points lie on one line.
static bool find_fillet(struct point from, struct point corner, struct point to, double radius,
                        struct fillet *fillet)
{
    struct point u, v;
    if (!unit_between(from, corner, &u) || !unit_between(corner, to, &v) ||
        fabs(u.x * v.y - u.y * v.x) < 1e-12)
        return false;
    double dx = corner.x - from.x, dy = corner.y - from.y;
    double along = atan2(dy, dx);
    // The angle at the corner between the two lines, in (-pi, pi).
    double inner = atan2(to.y - corner.y, to.x - corner.x) - atan2(-dy, -dx);
    if (inner > PI)
        inner -= TWO_PI;
    else if (inner < -PI)
        inner += TWO_PI;
    fillet->sweep = inner < 0 ? inner + PI : inner - PI;
    double side = fillet->sweep < 0 ? -1 : 1;
    // From `from` to the arc's start, and the centre beside it.
    double length = hypot(dx, dy) - radius * (1 / tan(fabs(inner) / 2));
    double c = cos(along), s = sin(along);
    fillet->centre = (struct point){from.x + (length * c - side * radius * s),
                                    from.y + (length * s + side * radius * c)};
    fillet->angle = along - side * HALF_PI;
    return true;
}

// Where there is no such arc (coincident or collinear points), a line to (x1, y1). When only the
// current point is there already, a curve without extent follows it, as for a radius of 0.
bool path_arc_to(struct path *path, const struct affine *m, double x1, double y1, double x2,
                 double y2, double radius)
{
    if (!path->has_current)
        return true;
    struct point from, corner = {x1, y1}, to = {x2, y2}, u;
    struct fillet fillet;
    if (!point_is_finite(corner) || !point_is_finite(to) || !unmap(m, path->current, &from))
        return path_line(path, m, x1, y1);
    bool at_corner = from.x == x1 && from.y == y1 && unit_between(corner, to, &u);
    if (at_corner) {
        fillet = (struct fillet){corner, 0, HALF_PI};
        radius = 0;
    }
    else if (!find_fillet(from, corner, to, radius, &fillet))
        return path_line(path, m, x1, y1);
    if (!reserve(path, 4, 10))
        return false;
    put_line(path, point_map(m, on_circle(fillet.centre, radius, fillet.angle)));
    (void)put_arc(path, m, fillet.centre, radius, fillet.angle, fillet.sweep);
    return true;
}

// Starts in the middle of the side of maximum x and runs towards maximum y. The corners are
// fillets of radius 1 where the corner's width and height are 1; each starts from the last one's
// end.
bool path_round_rect(struct path *path, const struct affine *m, double x, double y, double w,
                     double h, double corner_w, double corner_h)
{
    make_positive(&x, &w);
    make_positive(&y, &h);
    double rx = corner_w > w / 2 ? w / 2 : corner_w;
    double ry = corner_h > h / 2 ? h / 2 : corner_h;
    if (!(rx > 0) || !(ry > 0) || !isfinite(w) || !isfinite(h))
        return path_rect(path, m, x, y, w, h);
    if (!reserve(path, 14, 30))
        return false;
    struct affine scaled = {rx, 0, 0, ry, x, y};
    double right = w / rx, top = h / ry;
    const struct point corners[5] = {{right, top}, {0, top}, {0, 0}, {right, 0}, {right, top}};
    struct point at = {right, top / 2};
    if (m)
        scaled = affine_concat(&scaled, m);
    struct box box = path->box;
    put_move(path, affine_apply(&scaled, at));
    for (int i = 0; i < 4; i++) {
        struct fillet fillet;
        // A side that is vast beside its corners has none that a double could tell.
        if (!find_fillet(at, corners[i], corners[i + 1], 1, &fillet))
            fillet = (struct fillet){corners[i], i * HALF_PI, HALF_PI};
        put_line(path, affine_apply(&scaled, on_circle(fillet.centre, 1, fillet.angle)));
        at = put_arc(path, &scaled, fillet.centre, 1, fillet.angle, fillet.sweep);
    }
    put_close(path);
    // The box is the rectangle's own, and not that of points with their rounding. Turned by the
    // matrix, the rectangle's corners are outside, and the box is that of the points.
    if ((scaled.b == 0 && scaled.c == 0) || (scaled.a == 0 && scaled.d == 0)) {
        box_include(&box, affine_apply(&scaled, corners[0]));
        box_include(&box, affine_apply(&scaled, corners[2]));
        path->box = box;
    }
    return true;
}

bool path_append(struct path *path, const struct affine *m, const struct path *other)
{
    size_t elements = other->element_count, points = other->point_count;
    if (elements == 0)
        return true;
    if (!reserve(path, elements, points))
        return false;
    // `other` may be `path` itself: what is read after the first change is read here.
    struct path from = *other;
    bool only = path->element_count == 0;
    if (last_is(path, PATH_MOVE)) { // replaced by the first move of `other`
        path->element_count--;
        path->point_count--;
    }
    uint8_t *element = path->elements + path->element_count;
    struct point *point = path->points + path->point_count;
    // From the end, because a path that loses its last move overlaps its own copy by one.
    memmove(element, from.elements, elements);
    for (size_t i = points; i > 0; i--)
        point[i - 1] = point_map(m, from.points[i - 1]);
    if (element[elements - 1] == PATH_MOVE)
        points--;
    for (size_t i = 0; i < points; i++)
        box_include(&path->box, point[i]);
    path->element_count += elements;
    path->point_count += from.point_count;
    path->start = point_map(m, from.start);
    path->current = point_map(m, from.current);
    path->has_current = true;
    path->is_rect = false;
    path->rect_after_move = only && from.rect_after_move;
    if (only && from.is_rect) {
        struct point w = {from.rect_size.x, 0}, h = {0, from.rect_size.y};
        note_rect(path, point_map(m, from.rect_origin), map_side(m, w), map_side(m, h));
    }
    return true;
}

bool path_copy(struct path *to, const struct path *from, const struct affine *m)
{
    bool derived = from->derived;
    if (to == from) {
        struct path copy;
        path_init(&copy);
        if (!path_append(&copy, m, from)) {
            path_destroy(&copy);
            return false;
        }
        path_destroy(to);
        *to = copy;
        to->derived = derived;
        return true;
    }
    // Room is made behind the old contents, which are only given up once it is there.
    size_t elements = from->element_count, points = from->point_count;
    if (!reserve(to, elements > to->element_count ? elements - to->element_count : 0,
                 points > to->point_count ? points - to->point_count : 0))
        return false;
    path_reset(to);
    to->derived = derived;
    return path_append(to, m, from);
}

static bool same_number(double a, double b)
{
    return a == b || (isnan(a) && isnan(b));
}

// A copy equals its original, so two coordinates that are not numbers are the same. A rectangle
// added as one is not equal to the same elements added one by one (coregraphics/path:equal).
bool path_equal(const struct path *a, const struct path *b)
{
    if (a->element_count != b->element_count || a->point_count != b->point_count ||
        a->is_rect != b->is_rect)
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

// What a reader sends is taken as it is, also where it is not finite.

static bool sink_move(void *context, struct point p)
{
    if (!reserve(context, 1, 1))
        return false;
    put_move(context, p);
    return true;
}

static bool sink_line(void *context, struct point p)
{
    if (!reserve(context, 1, 1))
        return false;
    put_line(context, p);
    return true;
}

static bool sink_cubic(void *context, struct point c1, struct point c2, struct point p)
{
    if (!reserve(context, 1, 3))
        return false;
    put_cubic(context, NULL, c1, c2, p);
    return true;
}

static bool sink_close(void *context)
{
    return path_close(context);
}

struct path_sink path_sink_to(struct path *path)
{
    return (struct path_sink){path, sink_move, sink_line, sink_cubic, sink_close};
}
