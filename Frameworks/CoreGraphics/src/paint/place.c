// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

#include "place.h"

#include <float.h>
#include <math.h>

#include "../blend/kernels.h"
#include "ramp.h"

#define ALWAYS __attribute__((always_inline))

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

// The larger of the lengths that the matrix gives to the two unit vectors.
static double scale_of(const struct affine *m)
{
    return larger(sqrt(m->a * m->a + m->b * m->b), sqrt(m->c * m->c + m->d * m->d));
}

// Under a matrix that turns or slants there are as many colours as for a length of 128 at least
// (coregraphics/gradient:matrix). Measured with short gradients; for a longer one its own length
// is a choice.
static double length_under(const struct affine *m, double length)
{
    bool straight = (m->b == 0 && m->c == 0) || (m->a == 0 && m->d == 0);

    return straight ? length : larger(length, 128);
}

bool place_linear(struct place *place, const struct affine *matrix, struct point start,
                  struct point end, bool before, bool after)
{
    struct place p = {.kind = PLACE_LINEAR, .before = before, .after = after};
    double dx = end.x - start.x, dy = end.y - start.y;
    double unit, square, across, up;
    struct affine inverse;

    // A line without a length is as one from there to one unit further right
    // (coregraphics/gradient:ends, one-point).
    if (dx == 0 && dy == 0)
        dx = 1;
    unit = unit_for(larger(fabs(dx), fabs(dy)));
    if (unit == 0 || !from_pixels(matrix, &inverse))
        return false;
    across = matrix->a * dx + matrix->c * dy;
    up = matrix->b * dx + matrix->d * dy;
    p.length = length_under(matrix, sqrt(across * across + up * up));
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
    double dx = end.x - start.x, dy = end.y - start.y, dr, unit;
    struct affine inverse;

    // The sign of a radius does not count (coregraphics/gradient:wrong, negative-radius).
    r0 = fabs(r0);
    r1 = fabs(r1);
    dr = r1 - r0;
    unit = unit_for(larger(larger(fabs(dx), fabs(dy)), larger(r0, r1)));
    if (!isfinite(dr) || unit == 0 || !from_pixels(matrix, &inverse))
        return false;
    p.length = length_under(matrix, (sqrt(dx * dx + dy * dy) + fabs(dr)) * scale_of(matrix));
    set_vector(&p, &inverse, start, unit);
    p.dx = dx * unit;
    p.dy = dy * unit;
    p.dr = dr * unit;
    p.per_dr = 1 / p.dr;
    p.r0 = r0 * unit;
    p.square = p.dx * p.dx + p.dy * p.dy - p.dr * p.dr;
    *place = p;
    return is_usable(&p);
}

bool place_around(struct place *place, const struct affine *matrix, struct point center,
                  double angle)
{
    struct place p = {.kind = PLACE_AROUND, .length = HUGE_VAL};
    struct affine inverse;

    if (!isfinite(angle) || !from_pixels(matrix, &inverse))
        return false;
    set_vector(&p, &inverse, center, 1);
    p.turn = remainder(angle, whole_turn) / whole_turn;
    *place = p;
    return is_usable(&p);
}

// A place beyond an end is `low` or `high` below. NaN stays NaN.

static inline ALWAYS void linear(const struct place *p, double row, double x, size_t count,
                                 double *places)
{
    double low = p->before ? PLACE_BEFORE : (double)NAN;
    double high = p->after ? PLACE_AFTER : (double)NAN;

    for (size_t i = 0; i < count; i++) {
        double t = p->ax * (x + (double)(int32_t)i) + row;
        places[i] = t < 0 ? low : t > 1 ? high : t;
    }
}

// Circles around one point: one circle with a radius of 0 or more goes through each pixel. Where
// the two circles are one, what is inside lies before the start and what is outside after the end
// (coregraphics/gradient:circles, same-circle): the infinite `per_dr` gives that.
static inline ALWAYS void rings(const struct place *p, double row_a, double row_b, double x,
                                size_t count, double *places)
{
    double low = p->before ? PLACE_BEFORE : (double)NAN;
    double high = p->after ? PLACE_AFTER : (double)NAN;

    for (size_t i = 0; i < count; i++) {
        double column = x + (double)(int32_t)i;
        double u = p->ax * column + row_a, v = p->bx * column + row_b;
        double t = (sqrt(u * u + v * v) - p->r0) * p->per_dr;
        places[i] = t < 0 ? low : t > 1 ? high : t;
    }
}

// The loops below have no branches, so that a compiler can make several pixels at once of them.
// Each operation is rounded by itself: the bytes are the same either way, on every processor.

static inline ALWAYS double circle(const struct place *p, double low, double high, double t)
{
    double place = t < 0 ? low : t > 1 ? high : t;

    // Its radius is not negative. An infinite place is none, also where the ends go on.
    bool there = (p->r0 + t * p->dr >= 0) & (fabs(t) <= DBL_MAX);

    return there ? place : (double)NAN;
}

// The circles through (u, v) have the places t with
//   (u - t dx)^2 + (v - t dy)^2 = (r0 + t dr)^2,  that is  square t^2 - 2 b t + c = 0.
// The later circle covers the earlier one.
static inline ALWAYS void circles(const struct place *p, double row_a, double row_b, double x,
                                  size_t count, double *places)
{
    double low = p->before ? PLACE_BEFORE : (double)NAN;
    double high = p->after ? PLACE_AFTER : (double)NAN;
    double if_zero = p->square != 0 ? 0 : (double)NAN, if_all = p->square != 0 ? 0 : 1;

    for (size_t i = 0; i < count; i++) {
        double column = x + (double)(int32_t)i;
        double u = p->ax * column + row_a, v = p->bx * column + row_b;
        double b = u * p->dx + v * p->dy + p->r0 * p->dr;
        double c = u * u + v * v - p->r0 * p->r0;
        double inside = b * b - p->square * c, root = sqrt(inside >= 0 ? inside : 0);
        // The two roots without a difference of numbers that are nearly the same. Where `square`
        // is 0 there is one, and the division gives an infinite value for the other.
        double q = b < 0 ? b - root : b + root;
        double first = q / p->square, second = c / q;
        // With q = 0 the root is 0; or all circles go through the point, or none.
        double zero = c == 0 ? if_all : if_zero;
        double one = q == 0 ? zero : first, other = q == 0 ? zero : second;
        bool ordered = (one > other) | (other != other);
        double later = circle(p, low, high, ordered ? one : other);
        double earlier = circle(p, low, high, ordered ? other : one);
        double t = later == later ? later : earlier;
        places[i] = inside >= 0 ? t : (double)NAN;
    }
}

// The angle of (u, v) in turns, -1/2 to 1/2. The C library's atan2 has other last digits on
// other systems. atan(z) / (2 pi z) is a polynomial in z^2 for |z| up to tan(pi / 8), with the
// least largest error, 5.5e-18, at Chebyshev's points; the rest are mirrors of that.
static inline ALWAYS double angle_of(double u, double v)
{
    double across = fabs(u), up = fabs(v);
    double less = across < up ? across : up, more = across < up ? up : across;
    // From 1/16 to 1/8 of a turn: atan(l / m) = pi / 4 + atan((l - m) / (l + m)). Halves, as the
    // sum could overflow.
    bool wide = less > 0.41421356237309503 * more;
    double over = wide ? less / 2 - more / 2 : less, under = wide ? less / 2 + more / 2 : more;
    double z = over / (under == 0 ? 1 : under), w = z * z;
    double sum = 0x1.b8e65e5a99193p-9;

    sum = sum * w - 0x1.c584af1c4e465p-8;
    sum = sum * w + 0x1.28a87e08b3caep-7;
    sum = sum * w - 0x1.5a4cfeaec7608p-7;
    sum = sum * w + 0x1.910bade784720p-7;
    sum = sum * w - 0x1.da19dc02aaf4ep-7;
    sum = sum * w + 0x1.21bb8be53fdffp-6;
    sum = sum * w - 0x1.74837560979a9p-6;
    sum = sum * w + 0x1.04c26be370508p-5;
    sum = sum * w - 0x1.b2995e7b7b1a1p-5;
    sum = sum * w + 0x1.45f306dc9c882p-3;
    sum = sum * z + (wide ? 0.125 : 0);
    sum = across < up ? 0.25 - sum : sum;
    sum = u < 0 ? 0.5 - sum : sum;
    return v < 0 ? -sum : sum;
}

static inline ALWAYS void around(const struct place *p, double row_a, double row_b, double x,
                                 size_t count, double *places)
{
    for (size_t i = 0; i < count; i++) {
        double column = x + (double)(int32_t)i;
        double t = angle_of(p->ax * column + row_a, p->bx * column + row_b) - p->turn;

        t = t < 0 ? t + 1 : t; // it was between -1 and 1
        places[i] = t < 1 ? t : 0;
    }
}

static inline ALWAYS void row(const struct place *place, int32_t y, int32_t x, size_t count,
                              double *places)
{
    double row_a = place->ay * y + place->a0, row_b = place->by * y + place->b0;

    if (place->kind == PLACE_LINEAR)
        linear(place, row_a, x, count, places);
    else if (place->kind == PLACE_AROUND)
        around(place, row_a, row_b, x, count, places);
    else if (place->dx == 0 && place->dy == 0)
        rings(place, row_a, row_b, x, count, places);
    else
        circles(place, row_a, row_b, x, count, places);
}

static inline ALWAYS void row_steps(const struct place *place, int32_t y, int32_t x, size_t count,
                                    size_t size, int32_t *steps)
{
    enum { PART = 64 };
    double places[PART];
    const int32_t last = (int32_t)size - 1;

    for (size_t at = 0; at < count; at += PART) {
        const size_t part = count - at < PART ? count - at : PART;

        row(place, y, x + (int32_t)at, part, places);
        for (size_t i = 0; i < part; i++) {
            double t = places[i];
            double inside = t <= 1 ? t : 0;
            int32_t step = ramp_step(inside >= 0 ? inside : 0, size);

            step = t == PLACE_BEFORE ? 0 : step;
            step = t == PLACE_AFTER ? last : step;
            steps[at + i] = t == t ? step : -1;
        }
    }
}

void place_steps_plain(const struct place *place, int32_t y, int32_t x, size_t count, size_t size,
                       int32_t *steps)
{
    row_steps(place, y, x, count, size, steps);
}

void place_row_plain(const struct place *place, int32_t y, int32_t x, size_t count, double *places)
{
    row(place, y, x, count, places);
}

#if defined(__x86_64__)
// The same loops with registers of twice the width. There is no fused operation in them.
__attribute__((target("avx2"))) static void row_avx2(const struct place *place, int32_t y,
                                                     int32_t x, size_t count, double *places)
{
    row(place, y, x, count, places);
}

__attribute__((target("avx2"))) static void steps_avx2(const struct place *place, int32_t y,
                                                       int32_t x, size_t count, size_t size,
                                                       int32_t *steps)
{
    row_steps(place, y, x, count, size, steps);
}
#endif

void place_steps(const struct place *place, int32_t y, int32_t x, size_t count, size_t size,
                 int32_t *steps)
{
#if defined(__x86_64__)
    if (blend_kernels_best() == &blend_kernels_avx2) {
        steps_avx2(place, y, x, count, size, steps);
        return;
    }
#endif
    place_steps_plain(place, y, x, count, size, steps);
}

void place_row(const struct place *place, int32_t y, int32_t x, size_t count, double *places)
{
#if defined(__x86_64__)
    if (blend_kernels_best() == &blend_kernels_avx2) {
        row_avx2(place, y, x, count, places);
        return;
    }
#endif
    place_row_plain(place, y, x, count, places);
}
