// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// Expected values come from IEC 61966-2-1's formulas worked by hand or from Smith's model
// by definition (a primary's hue is a multiple of a sixth), never from this implementation.

#include "color.h"

#include <math.h>
#include <stdint.h>
#include <stdio.h>

static unsigned checks, failed;

static void check(int ok, const char *what, int line)
{
    checks++;
    if (!ok) {
        failed++;
        printf("FAIL line %d: %s\n", line, what);
    }
}
#define CHECK(condition) check((condition), #condition, __LINE__)

static int near(double a, double b, double tolerance)
{
    return fabs(a - b) <= tolerance;
}

static uint64_t state = 0x9e3779b97f4a7c15u;
static double random01(void) // xorshift64*, a fixed sequence
{
    state ^= state >> 12;
    state ^= state << 25;
    state ^= state >> 27;
    return (double)((state * 0x2545f4914f6cdd1du) >> 11) / 9007199254740992.0;
}

static void transfer(void)
{
    CHECK(color_srgb_decode(0.0) == 0.0);
    CHECK(near(color_srgb_decode(1.0), 1.0, 1e-15));
    // The linear segment: 0.04045 / 12.92.
    CHECK(near(color_srgb_decode(0.04045), 0.0031308049535603713, 1e-15));
    CHECK(near(color_srgb_decode(0.02), 0.02 / 12.92, 1e-18));
    // ((0.5 + 0.055) / 1.055) ^ 2.4
    CHECK(near(color_srgb_decode(0.5), 0.21404114048223255, 1e-12));
    // 1.055 * 0.5 ^ (1 / 2.4) - 0.055
    CHECK(near(color_srgb_encode(0.5), 0.7353569830524495, 1e-12));
    CHECK(near(color_srgb_encode(0.0031308), 0.0031308 * 12.92, 1e-15));
    CHECK(near(color_srgb_encode(1.0), 1.0, 1e-15));
    // Odd functions, for the extended range.
    CHECK(color_srgb_decode(-0.5) == -color_srgb_decode(0.5));
    CHECK(color_srgb_encode(-0.25) == -color_srgb_encode(0.25));
    CHECK(near(color_srgb_decode(1.5), pow(1.555 / 1.055, 2.4), 1e-12));
    CHECK(isnan(color_srgb_decode(NAN)));
    CHECK(isnan(color_srgb_encode(NAN)));
    // Each undoes the other, and both rise.
    double last_decode = -1.0, last_encode = -1.0;
    for (int i = 0; i <= 1000; i++) {
        double x = i / 1000.0;
        CHECK(near(color_srgb_encode(color_srgb_decode(x)), x, 1e-12));
        CHECK(near(color_srgb_decode(color_srgb_encode(x)), x, 1e-12));
        CHECK(color_srgb_decode(x) > last_decode);
        CHECK(color_srgb_encode(x) > last_encode);
        last_decode = color_srgb_decode(x);
        last_encode = color_srgb_encode(x);
    }
}

static void model(void)
{
    static const struct {
        struct color_rgb rgb;
        struct color_hsb hsb;
    } known[] = {
        {{1, 0, 0}, {0.0, 1, 1}},         {{1, 1, 0}, {1.0 / 6, 1, 1}},
        {{0, 1, 0}, {2.0 / 6, 1, 1}},     {{0, 1, 1}, {3.0 / 6, 1, 1}},
        {{0, 0, 1}, {4.0 / 6, 1, 1}},     {{1, 0, 1}, {5.0 / 6, 1, 1}},
        {{0, 0, 0}, {0, 0, 0}},           {{1, 1, 1}, {0, 0, 1}},
        {{0.5, 0.5, 0.5}, {0, 0, 0.5}},   {{0.5, 0.25, 0.75}, {0.75, 2.0 / 3, 0.75}},
        {{1, 0.5, 0}, {1.0 / 12, 1, 1}},  {{0.25, 0.5, 0.5}, {0.5, 0.5, 0.5}},
        {{1, 0, 0.5}, {11.0 / 12, 1, 1}},
    };
    for (size_t i = 0; i < sizeof(known) / sizeof(known[0]); i++) {
        struct color_hsb hsb = color_rgb_to_hsb(known[i].rgb);
        CHECK(near(hsb.hue, known[i].hsb.hue, 1e-15));
        CHECK(near(hsb.saturation, known[i].hsb.saturation, 1e-15));
        CHECK(near(hsb.brightness, known[i].hsb.brightness, 1e-15));
        struct color_rgb rgb = color_hsb_to_rgb(known[i].hsb);
        CHECK(near(rgb.red, known[i].rgb.red, 1e-15));
        CHECK(near(rgb.green, known[i].rgb.green, 1e-15));
        CHECK(near(rgb.blue, known[i].rgb.blue, 1e-15));
    }
    // Hue is a circle.
    struct color_rgb red = color_hsb_to_rgb((struct color_hsb){1.0, 1, 1});
    CHECK(red.red == 1 && red.green == 0 && red.blue == 0);
    struct color_rgb back = color_hsb_to_rgb((struct color_hsb){-1.0 / 6, 1, 1});
    CHECK(near(back.red, 1, 1e-15) && back.green == 0 && near(back.blue, 1, 1e-15));
    struct color_rgb far = color_hsb_to_rgb((struct color_hsb){7.0 / 3, 1, 1});
    CHECK(near(far.red, 0, 1e-12) && near(far.green, 1, 1e-12) && near(far.blue, 0, 1e-12));
    // Outside values are clamped, and a NaN is no trap.
    struct color_hsb bright = color_rgb_to_hsb((struct color_rgb){2, -1, 0});
    CHECK(bright.hue == 0 && bright.saturation == 1 && bright.brightness == 1);
    struct color_rgb over = color_hsb_to_rgb((struct color_hsb){0, 2, 2});
    CHECK(over.red == 1 && over.green == 0 && over.blue == 0);
    struct color_hsb bad = color_rgb_to_hsb((struct color_rgb){NAN, NAN, NAN});
    CHECK(bad.brightness == 0 && bad.saturation == 0 && bad.hue == 0);
    struct color_rgb lost = color_hsb_to_rgb((struct color_hsb){NAN, 1, 1});
    CHECK(lost.red >= 0 && lost.red <= 1 && lost.green >= 0 && lost.green <= 1);

    for (int i = 0; i < 20000; i++) {
        struct color_rgb in = {random01(), random01(), random01()};
        struct color_hsb hsb = color_rgb_to_hsb(in);
        CHECK(hsb.hue >= 0 && hsb.hue < 1);
        CHECK(hsb.saturation >= 0 && hsb.saturation <= 1);
        CHECK(hsb.brightness == fmax(in.red, fmax(in.green, in.blue)));
        struct color_rgb out = color_hsb_to_rgb(hsb);
        CHECK(near(out.red, in.red, 1e-12) && near(out.green, in.green, 1e-12) &&
              near(out.blue, in.blue, 1e-12));
    }
}

static void blend_and_bytes(void)
{
    CHECK(color_blend(0.2, 0.9, 0) == 0.2);
    CHECK(color_blend(0.2, 0.9, 1) == 0.9);
    CHECK(color_blend(0.1, 0.7, 1) == 0.7);
    CHECK(near(color_blend(0.2, 0.8, 0.5), 0.5, 1e-15));
    CHECK(near(color_blend(1, 0, 0.25), 0.75, 1e-15));
    CHECK(color_blend(0.2, 0.9, -3) == 0.2);
    CHECK(color_blend(0.2, 0.9, 7) == 0.9);
    CHECK(color_blend(0.2, 0.9, NAN) == 0.2);
    CHECK(color_to_byte(0) == 0);
    CHECK(color_to_byte(1) == 255);
    CHECK(color_to_byte(0.5) == 128);
    CHECK(color_to_byte(0.499) == 127);
    CHECK(color_to_byte(1.0 / 255) == 1);
    CHECK(color_to_byte(-4) == 0);
    CHECK(color_to_byte(9) == 255);
    CHECK(color_to_byte(NAN) == 0);
    for (int i = 0; i <= 255; i++)
        CHECK(color_to_byte(i / 255.0) == i);
}

int main(void)
{
    transfer();
    model();
    blend_and_bytes();
    printf("appkit_color: %u checks, %u failed\n", checks, failed);
    return failed != 0;
}
