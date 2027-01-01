// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// Curves and conversions between colour spaces (ADR-898).
//
// pow() is the only function here whose last bit may differ between two libms. A result that is
// then rounded to 8 bits differs only if it lies within about 1e-15 of the middle between two
// bytes. Tests/host/coregraphics_color shows that no 8-bit input comes near one.

#include <float.h>
#include <math.h>

#include "color.h"

// Linear values stop here, so that a matrix can add them without reaching infinity.
#define LINEAR_LIMIT 1e300

// Row sums this close to 1 are 1 but for rounding.
#define ROW_SUM_TOLERANCE 1e-9

static double limit(double x, double low, double high)
{
    if (isnan(x))
        return 0;
    return x < low ? low : x > high ? high : x;
}

// What a component of the space may be: 0 .. 1, or any finite number.
static double limit_to_space(const struct color_space *space, double x)
{
    return space->extended ? limit(x, -DBL_MAX, DBL_MAX) : limit(x, 0, 1);
}

static double power(double x, double exponent)
{
    // Linear spaces must not depend on pow().
    return exponent == 1 ? x : pow(x, exponent);
}

double color_decode(const struct color_space *space, double encoded)
{
    const struct color_curve *k = &space->curve;
    double x = limit_to_space(space, encoded);
    double m = fabs(x);
    double y = m < k->d ? k->c * m + k->f : power(fmax(k->a * m + k->b, 0), k->g) + k->e;

    return limit_to_space(space, copysign(1, x) * y);
}

double color_encode(const struct color_space *space, double linear)
{
    const struct color_curve *k = &space->curve;
    double y = limit_to_space(space, linear);
    double m = fabs(y);
    double x;

    // The line ends where the curve's own numbers end it: 0.04045 / 12.92 for sRGB, where the
    // standard prints the rounded 0.0031308. Then every encoded value comes back by the piece it
    // went through.
    if (m < k->c * k->d + k->f)
        x = k->c != 0 ? (m - k->f) / k->c : 0;
    else
        x = (power(fmax(m - k->e, 0), 1 / k->g) - k->b) / k->a;
    return limit_to_space(space, copysign(1, y) * x);
}

static const size_t component_counts[] = {[COLOR_GRAY] = 1, [COLOR_RGB] = 3, [COLOR_CMYK] = 4};

size_t color_component_count(const struct color_space *space)
{
    return component_counts[space->model];
}

static bool curve_same(const struct color_curve *p, const struct color_curve *q)
{
    return p->g == q->g && p->a == q->a && p->b == q->b && p->c == q->c && p->d == q->d &&
           p->e == q->e && p->f == q->f;
}

// The same but for the range of values.
static bool numbers_same(const struct color_space *a, const struct color_space *b)
{
    if (a->model != b->model)
        return false;
    if (a == b || a->model == COLOR_CMYK)
        return true;
    if (!curve_same(&a->curve, &b->curve))
        return false;
    if (a->model == COLOR_RGB) {
        for (int i = 0; i < 3; i++)
            for (int j = 0; j < 3; j++)
                if (a->to_xyz[i][j] != b->to_xyz[i][j])
                    return false;
    }
    return true;
}

bool color_space_same(const struct color_space *a, const struct color_space *b)
{
    return a->extended == b->extended && numbers_same(a, b);
}

// row . rgb, written as sum(row) rgb[own] + the differences from rgb[own]. Every space here has
// the white D50, so the rows that reach this sum to 1; with the rounding error of that sum taken
// out, three equal components give exactly their value: white stays white and gray neutral.
static double weigh(const double row[3], int own, const double rgb[3])
{
    double sum = row[0] + row[1] + row[2];
    double result;

    if (fabs(sum - 1) < ROW_SUM_TOLERANCE)
        sum = 1;
    result = sum * rgb[own];
    for (int j = 0; j < 3; j++)
        if (j != own)
            result += row[j] * (rgb[j] - rgb[own]);
    return result;
}

static void decode_rgb(const struct color_space *from, const double *in, double rgb[3])
{
    for (int i = 0; i < 3; i++)
        rgb[i] = limit(color_decode(from, in[i]), -LINEAR_LIMIT, LINEAR_LIMIT);
}

static void rgb_to_rgb(const struct color_space *from, const double *in,
                       const struct color_space *to, double *out)
{
    double rgb[3];

    decode_rgb(from, in, rgb);
    for (int i = 0; i < 3; i++) {
        double row[3];
        for (int j = 0; j < 3; j++)
            row[j] = to->from_xyz[i][0] * from->to_xyz[0][j] +
                     to->from_xyz[i][1] * from->to_xyz[1][j] +
                     to->from_xyz[i][2] * from->to_xyz[2][j];
        out[i] = color_encode(to, weigh(row, i, rgb));
    }
}

static void rgb_to_gray(const struct color_space *from, const double *in,
                        const struct color_space *to, double *out)
{
    double rgb[3];

    decode_rgb(from, in, rgb);
    out[0] = color_encode(to, weigh(from->to_xyz[1], 1, rgb));
}

// ISO 32000-1, 10.3.4.
static void cmyk_to_rgb(const double *in, double *out)
{
    for (int i = 0; i < 3; i++)
        out[i] = 1 - fmin(1, in[i] + in[3]);
}

// ISO 32000-1, 10.3.3, with all of the common part of c, m and y moved to black.
static void rgb_to_cmyk(const double *in, double *out)
{
    double c = 1 - in[0], m = 1 - in[1], y = 1 - in[2];
    double k = fmin(c, fmin(m, y));

    out[0] = c - k;
    out[1] = m - k;
    out[2] = y - k;
    out[3] = k;
}

// ISO 32000-1, 10.3.2.
static double cmyk_to_gray(const double *in)
{
    return 1 - fmin(1, 0.3 * in[0] + 0.59 * in[1] + 0.11 * in[2] + in[3]);
}

static void convert_from_cmyk(const double *in, const struct color_space *to, double *out)
{
    double device[3];

    if (to->model == COLOR_GRAY) {
        device[0] = cmyk_to_gray(in);
        color_convert(color_named(COLOR_DEVICE_GRAY), device, to, out);
    }
    else {
        cmyk_to_rgb(in, device);
        color_convert(color_named(COLOR_DEVICE_RGB), device, to, out);
    }
}

static void convert_to_cmyk(const struct color_space *from, const double *in, double *out)
{
    double device[3];

    if (from->model == COLOR_GRAY) {
        color_convert(from, in, color_named(COLOR_DEVICE_GRAY), device);
        out[0] = out[1] = out[2] = 0;
        out[3] = 1 - device[0];
    }
    else {
        color_convert(from, in, color_named(COLOR_DEVICE_RGB), device);
        rgb_to_cmyk(device, out);
    }
}

void color_convert(const struct color_space *from, const double *in, const struct color_space *to,
                   double *out)
{
    size_t count = color_component_count(from);
    double value[4] = {0};

    for (size_t i = 0; i < count; i++)
        value[i] = limit_to_space(from, in[i]);

    if (numbers_same(from, to)) {
        for (size_t i = 0; i < count; i++)
            out[i] = limit_to_space(to, value[i]);
    }
    else if (from->model == COLOR_CMYK) {
        convert_from_cmyk(value, to, out);
    }
    else if (to->model == COLOR_CMYK) {
        convert_to_cmyk(from, value, out);
    }
    else if (from->model == COLOR_GRAY) {
        double encoded = color_encode(to, color_decode(from, value[0]));
        for (size_t i = 0; i < color_component_count(to); i++)
            out[i] = encoded;
    }
    else if (to->model == COLOR_GRAY) {
        rgb_to_gray(from, value, to, out);
    }
    else {
        rgb_to_rgb(from, value, to, out);
    }
}
