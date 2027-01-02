/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

// Colour arithmetic that needs no object: the sRGB transfer function (IEC 61966-2-1), the
// hue, saturation and brightness model (A. R. Smith, "Color Gamut Transform Pairs", 1978),
// and blending by a fraction. NSColor is written on top of it. Pure functions: no state, no
// allocation, no system header beyond C11's (ADR-1004).

#ifndef APPKIT_CORE_COLOR_H
#define APPKIT_CORE_COLOR_H

#include <stdbool.h>

struct color_rgb {
    double red, green, blue; // 0 to 1 inside the gamut; values outside are kept, not clamped
};

struct color_hsb {
    double hue, saturation, brightness; // hue as a fraction of the circle, 0 <= hue < 1
};

// An encoded sRGB component to linear light and back. Both are odd functions, so that a
// component outside 0 to 1 (extended range) keeps its sign. A NaN gives a NaN.
double color_srgb_decode(double encoded);
double color_srgb_encode(double linear);

// Red, green and blue to hue, saturation and brightness. Brightness is the largest
// component. A grey has saturation 0 and hue 0; black has both 0. Components are clamped to
// 0 to 1 first, because the model is not defined outside.
struct color_hsb color_rgb_to_hsb(struct color_rgb rgb);

// The other way. Hue is taken modulo 1, so 1 and 0 are the same red and a negative hue
// counts backwards; saturation and brightness are clamped to 0 to 1.
struct color_rgb color_hsb_to_rgb(struct color_hsb hsb);

// `from` moved towards `to` by `fraction`, clamped to 0 to 1: 0 gives `from`, 1 gives `to`
// exactly.
double color_blend(double from, double to, double fraction);

// A double as an 8-bit component: clamped, scaled by 255 and rounded to nearest. NaN is 0.
unsigned char color_to_byte(double component);

#endif
