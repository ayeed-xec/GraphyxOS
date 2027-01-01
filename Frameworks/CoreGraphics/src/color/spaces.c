// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// The numbers of the named spaces (ADR-898).

#include "color.h"

// The formatter breaks up bare rows of numbers.
// clang-format off
// IEC 61966-2-1: (x + 0.055) / 1.055 to the power 2.4, and x / 12.92 below 0.04045. `b` is
// 0.055 / 1.055 written as 1 - a: then a + b is exactly 1 in doubles, so 1 decodes to 1.
#define CURVE_SRGB {2.4, 1.0 / 1.055, 1.0 - 1.0 / 1.055, 1.0 / 12.92, 0.04045, 0.0, 0.0}
#define CURVE_LINEAR {1.0, 1.0, 0.0, 0.0, 0.0, 0.0, 0.0}

// Each matrix is derived from the primaries and the white D65 (x 0.3127, y 0.3290), adapted to D50
// with the Bradford matrix, and kept in the numbers of an ICC profile, which are multiples of
// 1 / 65536 (ICC.1:2010, 4.6): every conversion measured on macOS agrees with these and not with the
// unrounded ones (coregraphics/color:match). Each row is then scaled so that white is exactly D50
// (0.9642, 1, 0.8249). Tests/host/coregraphics_color repeats the derivation.

// ITU-R BT.709: (0.64, 0.33), (0.30, 0.60), (0.15, 0.06). D50 as x 0.3457, y 0.3585, and the
// numbers cut off, which gives the colorants of the published sRGB profiles.
#define BT709_TO_XYZ                                                                               \
    {0.43602986945169714, 0.3851154711606931, 0.14305465938760978},                                \
    {0.22249519333475754, 0.7168950468459121, 0.06060975981933042},                                \
    {0.013912836350859024, 0.09705423778965473, 0.7139329258594862}
#define BT709_FROM_XYZ                                                                             \
    {3.1343695093885704, -1.6173431006511274, -0.49074552103446767},                               \
    {-0.9788676687724569, 1.9162211062146326, 0.03346235909294485},                                \
    {0.0719889552376759, -0.22897886215397048, 1.4057062813841719}

// SMPTE EG 432-1: (0.680, 0.320), (0.265, 0.690), (0.150, 0.060). D50 as (0.9642, 1, 0.8249), and the
// numbers rounded.
#define P3_TO_XYZ                                                                                  \
    {0.515119920873556, 0.29197605633802814, 0.1571040227884159},                                  \
    {0.24119199841311015, 0.6922349207318004, 0.06657308085508949},                                \
    {-0.0010528495588316901, 0.04188510201439115, 0.7840677475444405}
#define P3_FROM_XYZ                                                                                \
    {2.4039835801917704, -0.989910464656391, -0.3976366873130249},                                 \
    {-0.842245617519249, 1.7988754561535156, 0.01602347952302606},                                 \
    {0.0482210584241232, -0.09742564852004848, 1.274010066659606}
// clang-format on

#define RGB(primaries, curve_numbers, is_extended, is_device)                                      \
    {                                                                                              \
        .model = COLOR_RGB, .extended = (is_extended), .device = (is_device),                      \
        .curve = curve_numbers, .to_xyz = {primaries##_TO_XYZ}, .from_xyz = {                      \
            primaries##_FROM_XYZ                                                                   \
        }                                                                                          \
    }
#define GRAY(curve_numbers, is_extended, is_device)                                                \
    {                                                                                              \
        .model = COLOR_GRAY, .extended = (is_extended), .device = (is_device),                     \
        .curve = curve_numbers                                                                     \
    }

// The space named for gamma 2.2 has the curve of sRGB, and so has DeviceGray, as measured
// (coregraphics/color:ramp).
static const struct color_space spaces[COLOR_NAME_COUNT] = {
    [COLOR_SRGB] = RGB(BT709, CURVE_SRGB, false, false),
    [COLOR_LINEAR_SRGB] = RGB(BT709, CURVE_LINEAR, false, false),
    [COLOR_EXTENDED_SRGB] = RGB(BT709, CURVE_SRGB, true, false),
    [COLOR_EXTENDED_LINEAR_SRGB] = RGB(BT709, CURVE_LINEAR, true, false),
    [COLOR_DISPLAY_P3] = RGB(P3, CURVE_SRGB, false, false),
    [COLOR_LINEAR_DISPLAY_P3] = RGB(P3, CURVE_LINEAR, false, false),
    [COLOR_EXTENDED_DISPLAY_P3] = RGB(P3, CURVE_SRGB, true, false),
    [COLOR_EXTENDED_LINEAR_DISPLAY_P3] = RGB(P3, CURVE_LINEAR, true, false),
    [COLOR_GRAY_GAMMA_2_2] = GRAY(CURVE_SRGB, false, false),
    [COLOR_LINEAR_GRAY] = GRAY(CURVE_LINEAR, false, false),
    [COLOR_EXTENDED_GRAY] = GRAY(CURVE_SRGB, true, false),
    [COLOR_EXTENDED_LINEAR_GRAY] = GRAY(CURVE_LINEAR, true, false),
    [COLOR_DEVICE_RGB] = RGB(BT709, CURVE_SRGB, false, true),
    [COLOR_DEVICE_GRAY] = GRAY(CURVE_SRGB, false, true),
    [COLOR_DEVICE_CMYK] = {.model = COLOR_CMYK, .device = true, .curve = CURVE_LINEAR},
};

const struct color_space *color_named(enum color_name name)
{
    return (unsigned)name < COLOR_NAME_COUNT ? &spaces[name] : NULL;
}
