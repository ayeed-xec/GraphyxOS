// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

#include "place.h"

#include <math.h>

static const double whole_turn = 6.283185307179586; // 2 pi

static double larger(double a, double b)
{
    return a > b ? a : b;
}

// A power of two near 1 / size: products with it are exact, and squares of what is no larger than
// `size` cannot overflow. 0 when size is 0, not finite, or so small or large that there is none.
static double unit_for(double size)
{
    int exponent;

    if (!(size > 0) || !isfinite(size))
        return 0;
    (void)frexp(size, &exponent);
    return exponent > -1000 && exponent < 1000 ? ldexp(1, -exponent) : 0;
}

// The matrix from the middles of columns and rows to the gradient's space.
static bool from_pixels(const struct affine *m, struct affine *inverse)
{
    double unit = unit_for(larger(larger(fabs(m->a), fabs(m->b)), larger(fabs(m->c), fabs(m->d))));
    double a = m->a * unit, b = m->b * unit, c = m->c * unit, d = m->d * unit;
    double determinant = a * d - b * c, x = 0.5 - m->tx, y = 0.5 - m->ty;

    if (!(fabs(determinant) > 0))
        return false;
    inverse->a = d / determinant * unit;
    inverse->b = -b / determinant * unit;
    inverse->c = -c / determinant * unit;
    inverse->d = a / determinant * unit;
    inverse->tx = inverse->a * x + inverse->c * y;
    inverse->ty = inverse->b * x + inverse->d * y;
    return true;
}

// Whether every place is a number for the columns and rows that a surface can have.
static bool is_usable(const struct place *p)
{
    double most = 4294967296.0;

    return isfinite(fabs(p->ax) * most + fabs(p->ay) * most + fabs(p->a0)) &&
           isfinite(fabs(p->bx) * most + fabs(p->by) * most + fabs(p->b0));
}

// The vector from `origin` to a pixel, times `unit`.
static void set_vector(struct place *p, const struct affine *inverse, struct point origin,
                       double unit)
{
    p->ax = inverse->a * unit;
    p->ay = inverse->c * unit;
    p->a0 = (inverse->tx - origin.x) * unit;
    p->bx = inverse->b * unit;
    p->by = inverse->d * unit;
    p->b0 = (inverse->ty - origin.y) * unit;
}

bool place_linear(struct place *place, const struct affine *matrix, struct point start,
                  struct point end, bool before, bool after)
{
    struct place p = {.kind = PLACE_LINEAR, .before = before, .after = after};
    double dx = end.x - start.x, dy = end.y - start.y;
    double unit = unit_for(larger(fabs(dx), fabs(dy))), square;
    struct affine inverse;

    if (unit == 0 || !from_pixels(matrix, &inverse))
        return false;
    dx *= unit;
    dy *= unit;
    square = dx * dx + dy * dy;
    dx /= square;
    dy /= square;
    set_vector(&p, &inverse, start, unit);
    p.ax = p.ax * dx + p.bx * dy;
    p.ay = p.ay * dx + p.by * dy;
    p.a0 = p.a0 * dx + p.b0 * dy;
    p.bx = p.by = p.b0 = 0;
    *place = p;
    return is_usable(&p);
}

bool place_circles(struct place *place, const struct affine *matrix, struct point start, double r0,
                   struct point end, double r1, bool before, bool after)
{
    struct place p = {.kind = PLACE_CIRCLES, .before = before, .after = after};
    double dx = end.x - start.x, dy = end.y - start.y, dr = r1 - r0;
    double unit = unit_for(larger(larger(fabs(dx), fabs(dy)), larger(r0, r1)));
    struct affine inverse;

    if (!(r0 >= 0) || !(r1 >= 0) || unit == 0 || (dx == 0 && dy == 0 && dr == 0) ||
        !from_pixels(matrix, &inverse))
        return false;
    set_vector(&p, &inverse, start, unit);
    p.dx = dx * unit;
    p.dy = dy * unit;
    p.dr = dr * unit;
    p.r0 = r0 * unit;
    p.square = p.dx * p.dx + p.dy * p.dy - p.dr * p.dr;
    *place = p;
    return is_usable(&p);
}

bool place_around(struct place *place, const struct affine *matrix, struct point center,
                  double angle)
{
    struct place p = {.kind = PLACE_AROUND};
    struct affine inverse;

    if (!isfinite(angle) || !from_pixels(matrix, &inverse))
        return false;
    set_vector(&p, &inverse, center, 1);
    p.turn = remainder(angle, whole_turn) / whole_turn;
    *place = p;
    return is_usable(&p);
}

// A place beyond an end is the end's, or none. NaN stays NaN.
static double within(const struct place *p, double t)
{
    double low = p->before ? 0 : (double)NAN, high = p->after ? 1 : (double)NAN;

    return t < 0 ? low : t > 1 ? high : t;
}

static void linear(const struct place *p, double row, double x, size_t count, double *places)
{
    double low = p->before ? 0 : (double)NAN, high = p->after ? 1 : (double)NAN;

    for (size_t i = 0; i < count; i++) {
        double t = p->ax * (x + (double)(int32_t)i) + row;
        places[i] = t < 0 ? low : t > 1 ? high : t;
    }
}

// Circles around one point: one circle with a radius of 0 or more goes through each pixel.
static void rings(const struct place *p, double row_a, double row_b, double x, size_t count,
                  double *places)
{
    double low = p->before ? 0 : (double)NAN, high = p->after ? 1 : (double)NAN;

    for (size_t i = 0; i < count; i++) {
        double column = x + (double)(int32_t)i;
        double u = p->ax * column + row_a, v = p->bx * column + row_b;
        double t = (sqrt(u * u + v * v) - p->r0) / p->dr;
        places[i] = t < 0 ? low : t > 1 ? high : t;
    }
}

// The place of a circle that is there: its radius is not negative, and it is inside the ends or
// they go on.
static double circle(const struct place *p, double t)
{
    return isfinite(t) && p->r0 + t * p->dr >= 0 ? within(p, t) : (double)NAN;
}

// The circles through (u, v) have the places t with
//   (u - t dx)^2 + (v - t dy)^2 = (r0 + t dr)^2,  that is  square t^2 - 2 b t + c = 0.
// The later circle covers the earlier one.
static double through(const struct place *p, double u, double v)
{
    double b = u * p->dx + v * p->dy + p->r0 * p->dr;
    double c = u * u + v * v - p->r0 * p->r0;
    double inside = b * b - p->square * c, q, first, second, t;

    if (!(inside >= 0))
        return (double)NAN;
    // The two roots without a difference of numbers that are nearly the same. Where `square` is
    // 0 there is one, and the division gives an infinite value for the other.
    q = b < 0 ? b - sqrt(inside) : b + sqrt(inside);
    first = q / p->square;
    second = c / q;
    if (q == 0) // the root is 0; or all circles go through the point, or none
        first = second = p->square != 0 ? 0 : c == 0 ? 1 : (double)NAN;
    t = circle(p, first > second || isnan(second) ? first : second);
    return isnan(t) ? circle(p, first > second || isnan(second) ? second : first) : t;
}

static double around(const struct place *p, double u, double v)
{
    double t = atan2(v, u) / whole_turn - p->turn;

    t -= floor(t);
    return t < 1 ? t : 0; // a little below 0 was rounded to a whole turn
}

void place_row(const struct place *place, int32_t y, int32_t x, size_t count, double *places)
{
    double row_a = place->ay * y + place->a0, row_b = place->by * y + place->b0;

    if (place->kind == PLACE_LINEAR) {
        linear(place, row_a, x, count, places);
        return;
    }
    if (place->kind == PLACE_CIRCLES && place->dx == 0 && place->dy == 0) {
        rings(place, row_a, row_b, x, count, places);
        return;
    }
    for (size_t i = 0; i < count; i++) {
        double column = (double)x + (double)i;
        double u = place->ax * column + row_a, v = place->bx * column + row_b;
        places[i] = place->kind == PLACE_AROUND ? around(place, u, v) : through(place, u, v);
    }
}
