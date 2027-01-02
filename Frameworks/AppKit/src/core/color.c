/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#include "color.h"

#include <math.h>

static double clamp01(double value)
{
    // The comparisons are false for a NaN, which so becomes 0.
    if (!(value > 0.0))
        return 0.0;
    return value < 1.0 ? value : 1.0;
}

double color_srgb_decode(double encoded)
{
    double magnitude = fabs(encoded);
    double linear =
        magnitude <= 0.04045 ? magnitude / 12.92 : pow((magnitude + 0.055) / 1.055, 2.4);
    return copysign(linear, encoded);
}

double color_srgb_encode(double linear)
{
    double magnitude = fabs(linear);
    double encoded =
        magnitude <= 0.0031308 ? magnitude * 12.92 : 1.055 * pow(magnitude, 1.0 / 2.4) - 0.055;
    return copysign(encoded, linear);
}

struct color_hsb color_rgb_to_hsb(struct color_rgb rgb)
{
    double r = clamp01(rgb.red), g = clamp01(rgb.green), b = clamp01(rgb.blue);
    double high = fmax(r, fmax(g, b));
    double low = fmin(r, fmin(g, b));
    double span = high - low;
    struct color_hsb out = {0.0, 0.0, high};

    if (span <= 0.0)
        return out;
    out.saturation = span / high;
    double sixth; // the hue in sixths of the circle, -1 to 5
    if (high == r)
        sixth = (g - b) / span;
    else if (high == g)
        sixth = 2.0 + (b - r) / span;
    else
        sixth = 4.0 + (r - g) / span;
    if (sixth < 0.0)
        sixth += 6.0;
    out.hue = sixth / 6.0;
    // Rounding can give exactly 1 for a hue just under it; the circle has no 1.
    if (out.hue >= 1.0)
        out.hue = 0.0;
    return out;
}

struct color_rgb color_hsb_to_rgb(struct color_hsb hsb)
{
    double s = clamp01(hsb.saturation), v = clamp01(hsb.brightness);
    double h = hsb.hue - floor(hsb.hue); // a NaN stays a NaN and ends in sector 0
    double scaled = h * 6.0;
    int sector = scaled >= 0.0 && scaled < 6.0 ? (int)scaled : 0;
    double part = scaled >= 0.0 && scaled < 6.0 ? scaled - sector : 0.0;
    double p = v * (1.0 - s);
    double q = v * (1.0 - s * part);
    double t = v * (1.0 - s * (1.0 - part));

    switch (sector) {
    case 0:
        return (struct color_rgb){v, t, p};
    case 1:
        return (struct color_rgb){q, v, p};
    case 2:
        return (struct color_rgb){p, v, t};
    case 3:
        return (struct color_rgb){p, q, v};
    case 4:
        return (struct color_rgb){t, p, v};
    default:
        return (struct color_rgb){v, p, q};
    }
}

double color_blend(double from, double to, double fraction)
{
    double f = clamp01(fraction);
    // Not from + f * (to - from): that can miss `to` by a rounding step at f = 1.
    return from * (1.0 - f) + to * f;
}

unsigned char color_to_byte(double component)
{
    return (unsigned char)(clamp01(component) * 255.0 + 0.5);
}
