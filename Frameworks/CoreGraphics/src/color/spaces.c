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
#define CURVE_GAMMA_2_2 {2.2, 1.0, 0.0, 0.0, 0.0, 0.0, 0.0}

// Each matrix is derived from the primaries and the white D65 (x 0.3127, y 0.3290), then adapted
// to D50 (0.9642, 1, 0.8249) with the Bradford matrix, in exact fractions, and rounded once to
// double. Tests/host/coregraphics_color repeats the derivation.

// ITU-R BT.709: (0.64, 0.33), (0.30, 0.60), (0.15, 0.06).
#define BT709_TO_XYZ                                                                               \
    {0.436041251616051, 0.3851129107981554, 0.14304583758579356},                                  \
    {0.22248454022947745, 0.7169050786084573, 0.06061038116206526},                                \
    {0.013920187471375392, 0.09706723869712401, 0.7139125738315006}
#define BT709_FROM_XYZ                                                                             \
    {3.134186364236819, -1.6172089589982748, -0.49069406400638393},                                \
    {-0.9787485041906944, 1.9161300967735873, 0.03343339915999554},                                \
    {0.07196392780224674, -0.22899387345320327, 1.4057537328964445}

// SMPTE EG 432-1: (0.680, 0.320), (0.265, 0.690), (0.150, 0.060).
#define P3_TO_XYZ                                                                                  \
    {0.5151187009280962, 0.29197783204137434, 0.15710346703052946},                                \
    {0.2411891678374031, 0.6922440506378192, 0.06656678152477762},                                 \
    {-0.0010504527079766741, 0.04187912006015109, 0.7840713326478256}
#define P3_FROM_XYZ                                                                                \
    {2.4039840048901446, -0.9899068991718842, -0.3976415060530893},                                \
    {-0.8422229263070579, 1.798843737548427, 0.01603540792440068},                                 \
    {0.04820585191968929, -0.09740675376971798, 1.2740049355664367}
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

static const struct color_space spaces[COLOR_NAME_COUNT] = {
    [COLOR_SRGB] = RGB(BT709, CURVE_SRGB, false, false),
    [COLOR_LINEAR_SRGB] = RGB(BT709, CURVE_LINEAR, false, false),
    [COLOR_EXTENDED_SRGB] = RGB(BT709, CURVE_SRGB, true, false),
    [COLOR_EXTENDED_LINEAR_SRGB] = RGB(BT709, CURVE_LINEAR, true, false),
    [COLOR_DISPLAY_P3] = RGB(P3, CURVE_SRGB, false, false),
    [COLOR_LINEAR_DISPLAY_P3] = RGB(P3, CURVE_LINEAR, false, false),
    [COLOR_EXTENDED_DISPLAY_P3] = RGB(P3, CURVE_SRGB, true, false),
    [COLOR_EXTENDED_LINEAR_DISPLAY_P3] = RGB(P3, CURVE_LINEAR, true, false),
    [COLOR_GRAY_GAMMA_2_2] = GRAY(CURVE_GAMMA_2_2, false, false),
    [COLOR_LINEAR_GRAY] = GRAY(CURVE_LINEAR, false, false),
    [COLOR_EXTENDED_GRAY] = GRAY(CURVE_GAMMA_2_2, true, false),
    [COLOR_EXTENDED_LINEAR_GRAY] = GRAY(CURVE_LINEAR, true, false),
    [COLOR_DEVICE_RGB] = RGB(BT709, CURVE_SRGB, false, true),
    [COLOR_DEVICE_GRAY] = GRAY(CURVE_GAMMA_2_2, false, true),
    [COLOR_DEVICE_CMYK] = {.model = COLOR_CMYK, .device = true, .curve = CURVE_LINEAR},
};

const struct color_space *color_named(enum color_name name)
{
    return (unsigned)name < COLOR_NAME_COUNT ? &spaces[name] : NULL;
}
