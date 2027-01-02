// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// Colour spaces and conversions, from the numbers of the public standards (ADR-898). Nothing
// here knows of CoreGraphics's objects.

#ifndef COLOR_COLOR_H
#define COLOR_COLOR_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

enum color_model { COLOR_GRAY, COLOR_RGB, COLOR_CMYK };

// encoded to linear: x < d: c x + f, else (a x + b)^g + e (ICC.1:2010, 10.16, type 4).
struct color_curve {
    double g, a, b, c, d, e, f;
};

struct color_space {
    enum color_model model;
    bool extended; // values outside 0 .. 1 are kept; the curve is mirrored at 0
    bool device;
    struct color_curve curve; // of every component
    double to_xyz[3][3];      // linear RGB to CIE XYZ at D50; COLOR_RGB only
    double from_xyz[3][3];    // its inverse
};

// The spaces of Docs/spec/CoreGraphics.md, claims 43 and 44.
enum color_name {
    COLOR_SRGB,
    COLOR_LINEAR_SRGB,
    COLOR_EXTENDED_SRGB,
    COLOR_EXTENDED_LINEAR_SRGB,
    COLOR_DISPLAY_P3,
    COLOR_LINEAR_DISPLAY_P3,
    COLOR_EXTENDED_DISPLAY_P3,
    COLOR_EXTENDED_LINEAR_DISPLAY_P3,
    COLOR_GRAY_GAMMA_2_2,
    COLOR_LINEAR_GRAY,
    COLOR_EXTENDED_GRAY,
    COLOR_EXTENDED_LINEAR_GRAY,
    COLOR_DEVICE_RGB,
    COLOR_DEVICE_GRAY,
    COLOR_DEVICE_CMYK,
    COLOR_NAME_COUNT
};

const struct color_space *color_named(enum color_name name);
size_t color_component_count(const struct color_space *space); // without alpha: 1, 3 or 4
// True when values mean the same in both, so that no conversion is needed.
bool color_space_same(const struct color_space *a, const struct color_space *b);
// The same but for the range of values: color_convert then only limits.
bool color_space_numbers_same(const struct color_space *a, const struct color_space *b);

double color_decode(const struct color_space *space, double encoded);
double color_encode(const struct color_space *space, double linear);

// Converts one colour, without alpha. Values of a space that is not extended are limited to
// 0 .. 1 before and after; NaN becomes 0. The same space on both sides: limited and copied.
void color_convert(const struct color_space *from, const double *in, const struct color_space *to,
                   double *out);

#endif
