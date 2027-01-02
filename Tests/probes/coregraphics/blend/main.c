// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// Asks which exact values the bitmap renderer stores when it composites: source-over
// for every alpha, every blend mode, the products of global alpha, colour alpha and
// coverage, and the same in 16-bit and floating-point bitmaps.

#include "../cg.h"

#define COUNT(a) (sizeof(a) / sizeof((a)[0]))

static CGColorSpaceRef srgb, gray;

struct mode_name {
    CGBlendMode mode;
    const char *name;
};

static const struct mode_name modes[] = {
    {kCGBlendModeNormal, "normal"},
    {kCGBlendModeMultiply, "multiply"},
    {kCGBlendModeScreen, "screen"},
    {kCGBlendModeOverlay, "overlay"},
    {kCGBlendModeDarken, "darken"},
    {kCGBlendModeLighten, "lighten"},
    {kCGBlendModeColorDodge, "color-dodge"},
    {kCGBlendModeColorBurn, "color-burn"},
    {kCGBlendModeSoftLight, "soft-light"},
    {kCGBlendModeHardLight, "hard-light"},
    {kCGBlendModeDifference, "difference"},
    {kCGBlendModeExclusion, "exclusion"},
    {kCGBlendModeHue, "hue"},
    {kCGBlendModeSaturation, "saturation"},
    {kCGBlendModeColor, "color"},
    {kCGBlendModeLuminosity, "luminosity"},
    {kCGBlendModeClear, "clear"},
    {kCGBlendModeCopy, "copy"},
    {kCGBlendModeSourceIn, "source-in"},
    {kCGBlendModeSourceOut, "source-out"},
    {kCGBlendModeSourceAtop, "source-atop"},
    {kCGBlendModeDestinationOver, "destination-over"},
    {kCGBlendModeDestinationIn, "destination-in"},
    {kCGBlendModeDestinationOut, "destination-out"},
    {kCGBlendModeDestinationAtop, "destination-atop"},
    {kCGBlendModeXOR, "xor"},
    {kCGBlendModePlusDarker, "plus-darker"},
    {kCGBlendModePlusLighter, "plus-lighter"},
};

// Fills `rect` with a colour of `space` whose components are given exactly.
static void fill(CGContextRef context, CGColorSpaceRef space, const CGFloat *components,
                 CGRect rect)
{
    CGColorRef color = CGColorCreate(space, components);
    must(color != NULL, "color");
    CGContextSetFillColorWithColor(context, color);
    CGContextFillRect(context, rect);
    CGColorRelease(color);
}

static void fill_rgba(CGContextRef context, const uint8_t rgb[3], int alpha, CGRect rect)
{
    const CGFloat components[4] = {rgb[0] / 255.0, rgb[1] / 255.0, rgb[2] / 255.0, alpha / 255.0};
    fill(context, srgb, components, rect);
}

static void fill_gray(CGContextRef context, int value, int alpha, CGRect rect)
{
    const CGFloat components[2] = {value / 255.0, alpha / 255.0};
    fill(context, gray, components, rect);
}

// The alpha-only bitmap takes its alpha from any colour: black of sRGB is used.
static void fill_alpha(CGContextRef context, int alpha, CGRect rect)
{
    const uint8_t black[3] = {0, 0, 0};
    fill_rgba(context, black, alpha, rect);
}

static const CGRect whole = {{0, 0}, {1, 1}};

static struct cg_canvas gray_canvas(void)
{
    struct cg_canvas canvas = cg_canvas_make(1, 1, 1, gray, (uint32_t)kCGImageAlphaNone);
    must(canvas.context != NULL, "gray context");
    return canvas;
}

// Source-over in a gray bitmap without alpha: destination d, source gray s, every
// source alpha 0..255.
static void over_gray(void)
{
    static const int destinations[] = {0, 1, 2, 64, 127, 128, 129, 200, 254, 255};
    static const int sources[] = {0, 128, 255};
    struct cg_canvas canvas = gray_canvas();
    uint8_t out[256];
    char text[513];

    for (size_t d = 0; d < COUNT(destinations); d++)
        for (size_t s = 0; s < COUNT(sources); s++) {
            for (int a = 0; a < 256; a++) {
                canvas.bytes[0] = (uint8_t)destinations[d];
                fill_gray(canvas.context, sources[s], a, whole);
                out[a] = canvas.bytes[0];
            }
            probe_note("over-gray", "case=d%ds%d hex=%s", destinations[d], sources[s],
                       cg_hex(text, out, 256));
        }
    cg_canvas_free(&canvas);
}

// Source-over in a premultiplied RGBA bitmap.
static void over_rgba(void)
{
    static const uint8_t destinations[12][4] = {
        {0, 0, 0, 0},         {0, 0, 0, 255},    {255, 255, 255, 255}, {128, 128, 128, 255},
        {128, 128, 128, 128}, {64, 32, 16, 128}, {255, 0, 0, 255},     {1, 1, 1, 1},
        {254, 254, 254, 254}, {0, 0, 0, 128},    {200, 100, 50, 200},  {10, 20, 30, 40},
    };
    static const uint8_t sources[4][3] = {{255, 255, 255}, {0, 0, 0}, {255, 128, 64}, {1, 2, 3}};
    static const int alphas[] = {0, 1, 2, 3, 64, 127, 128, 129, 191, 254, 255};
    struct cg_canvas canvas = cg_canvas_rgba(1, 1);
    char dst[9], src[7], out[9];

    for (size_t d = 0; d < COUNT(destinations); d++)
        for (size_t s = 0; s < COUNT(sources); s++)
            for (size_t a = 0; a < COUNT(alphas); a++) {
                memcpy(canvas.bytes, destinations[d], 4);
                fill_rgba(canvas.context, sources[s], alphas[a], whole);
                probe_note("over-rgba", "case=d%zu-s%zu-a%d dst=%s src=%s alpha=%d out=%s", d, s,
                           alphas[a], cg_hex(dst, destinations[d], 4), cg_hex(src, sources[s], 3),
                           alphas[a], cg_hex(out, canvas.bytes, 4));
            }
    cg_canvas_free(&canvas);
}

// The alpha channel alone: source alpha a over every destination alpha 0..255.
static void over_table(void)
{
    static const int alphas[] = {1, 2, 127, 128, 129, 254};
    struct cg_canvas canvas = cg_canvas_alpha(1, 1);
    uint8_t out[256];
    char text[513];

    for (size_t a = 0; a < COUNT(alphas); a++) {
        for (int d = 0; d < 256; d++) {
            canvas.bytes[0] = (uint8_t)d;
            fill_alpha(canvas.context, alphas[a], whole);
            out[d] = canvas.bytes[0];
        }
        probe_note("over-table", "case=a%d hex=%s", alphas[a], cg_hex(text, out, 256));
    }
    cg_canvas_free(&canvas);
}

// Every blend mode in the premultiplied RGBA bitmap.
static void mode(void)
{
    static const uint8_t destinations[5][4] = {
        {0, 0, 0, 0}, {64, 128, 192, 255}, {32, 64, 96, 128}, {255, 255, 255, 255}, {0, 0, 0, 255},
    };
    static const uint8_t sources[5][3] = {
        {255, 128, 0}, {128, 128, 128}, {0, 0, 0}, {255, 255, 255}, {30, 200, 90},
    };
    static const int alphas[] = {255, 128};
    struct cg_canvas canvas = cg_canvas_rgba(1, 1);
    char dst[9], src[7], out[9];

    for (size_t m = 0; m < COUNT(modes); m++)
        for (size_t d = 0; d < COUNT(destinations); d++)
            for (size_t s = 0; s < COUNT(sources); s++)
                for (size_t a = 0; a < COUNT(alphas); a++) {
                    memcpy(canvas.bytes, destinations[d], 4);
                    CGContextSaveGState(canvas.context);
                    CGContextSetBlendMode(canvas.context, modes[m].mode);
                    fill_rgba(canvas.context, sources[s], alphas[a], whole);
                    CGContextRestoreGState(canvas.context);
                    probe_note("mode", "case=%s-d%zu-s%zu-a%d dst=%s src=%s out=%s", modes[m].name,
                               d, s, alphas[a], cg_hex(dst, destinations[d], 4),
                               cg_hex(src, sources[s], 3), cg_hex(out, canvas.bytes, 4));
                }
    cg_canvas_free(&canvas);
}

// Every blend mode in the gray bitmap without alpha: 25 bytes, destination outer,
// source inner, both over 0, 64, 128, 192, 255.
static void mode_gray(void)
{
    static const int values[] = {0, 64, 128, 192, 255};
    static const int alphas[] = {255, 128};
    struct cg_canvas canvas = gray_canvas();
    uint8_t out[25];
    char text[51];

    for (size_t m = 0; m < COUNT(modes); m++)
        for (size_t a = 0; a < COUNT(alphas); a++) {
            for (size_t d = 0; d < 5; d++)
                for (size_t s = 0; s < 5; s++) {
                    canvas.bytes[0] = (uint8_t)values[d];
                    CGContextSaveGState(canvas.context);
                    CGContextSetBlendMode(canvas.context, modes[m].mode);
                    fill_gray(canvas.context, values[s], alphas[a], whole);
                    CGContextRestoreGState(canvas.context);
                    out[d * 5 + s] = canvas.bytes[0];
                }
            probe_note("mode-gray", "case=%s-a%d hex=%s", modes[m].name, alphas[a],
                       cg_hex(text, out, 25));
        }
    cg_canvas_free(&canvas);
}

// The four sources of the `space` check, as sRGB colours over a given destination.
struct space_case {
    const char *name;
    double destination[4];
    CGFloat source[4];
};

static const struct space_case space_cases[] = {
    {"black50-over-white", {1, 1, 1, 1}, {0, 0, 0, 0.5}},
    {"white50-over-black", {0, 0, 0, 1}, {1, 1, 1, 0.5}},
    {"gray128-over-clear", {0, 0, 0, 0}, {128 / 255.0, 128 / 255.0, 128 / 255.0, 1}},
    {"gray128-50-over-white", {1, 1, 1, 1}, {128 / 255.0, 128 / 255.0, 128 / 255.0, 0.5}},
};

static void space_bytes(const char *name, CFStringRef space_name)
{
    CGColorSpaceRef space = CGColorSpaceCreateWithName(space_name);
    struct cg_canvas canvas = cg_canvas_make(
        1, 1, 4, space, (uint32_t)kCGImageAlphaPremultipliedLast | kCGBitmapByteOrder32Big);
    char out[9];

    probe_note("space", "case=%s-made space=%d made=%d", name, space != NULL,
               canvas.context != NULL);
    for (size_t i = 0; canvas.context != NULL && i < COUNT(space_cases); i++) {
        for (int k = 0; k < 4; k++)
            canvas.bytes[k] = (uint8_t)(space_cases[i].destination[k] * 255);
        fill(canvas.context, srgb, space_cases[i].source, whole);
        probe_note("space", "case=%s-%s out=%s", name, space_cases[i].name,
                   cg_hex(out, canvas.bytes, 4));
    }
    cg_canvas_free(&canvas);
    CGColorSpaceRelease(space);
}

// A 1x1 bitmap of four 32-bit floats a pixel, premultiplied, alpha last.
static CGContextRef float_context(float pixel[4], CGColorSpaceRef space)
{
    return CGBitmapContextCreate(pixel, 1, 1, 32, 16, space,
                                 (uint32_t)kCGImageAlphaPremultipliedLast |
                                     kCGBitmapFloatComponents | kCGBitmapByteOrder32Little);
}

static void note_floats(const char *check, const char *name, const char *item, const float pixel[4])
{
    char r[32], g[32], b[32], a[32];
    probe_note(check, "case=%s-%s out=%s,%s,%s,%s", name, item, cg_num(r, pixel[0]),
               cg_num(g, pixel[1]), cg_num(b, pixel[2]), cg_num(a, pixel[3]));
}

static void space_floats(const char *name, CFStringRef space_name)
{
    CGColorSpaceRef space = CGColorSpaceCreateWithName(space_name);
    float pixel[4] = {0, 0, 0, 0};
    CGContextRef context = float_context(pixel, space);

    probe_note("space", "case=%s-made space=%d made=%d", name, space != NULL, context != NULL);
    for (size_t i = 0; context != NULL && i < COUNT(space_cases); i++) {
        for (int k = 0; k < 4; k++)
            pixel[k] = (float)space_cases[i].destination[k];
        fill(context, srgb, space_cases[i].source, whole);
        note_floats("space", name, space_cases[i].name, pixel);
    }
    CGContextRelease(context);
    CGColorSpaceRelease(space);
}

// Is blending done on the stored (encoded) values of the bitmap's own space?
static void space(void)
{
    space_bytes("srgb8", kCGColorSpaceSRGB);
    space_bytes("linear-srgb8", kCGColorSpaceLinearSRGB);
    space_bytes("display-p3-8", kCGColorSpaceDisplayP3);
    space_floats("extended-linear-srgb-float", kCGColorSpaceExtendedLinearSRGB);
    space_floats("srgb-float", kCGColorSpaceSRGB);
}

static void deep_words(void)
{
    static const uint16_t destinations[4][4] = {
        {0, 0, 0, 0},
        {16384, 32768, 49151, 65535},
        {6554, 6554, 6554, 32768},
        {65535, 65535, 65535, 65535},
    };
    // Source components and alpha as numerators over 65535.
    static const uint16_t sources[][4] = {
        {65535, 32768, 16384, 32768},
        {65535, 32768, 16384, 65535},
        {65535, 65535, 65535, 32767},
        {65535, 65535, 65535, 1},
        {65535, 65535, 65535, 65534},
        {1, 1, 1, 65535},
        {257, 257, 257, 65535},
        {32896, 32896, 32896, 65535},
        {0, 0, 0, 32768},
        {0, 0, 0, 1},
        {0, 0, 0, 65534},
        {12345, 23456, 34567, 45678},
    };
    uint16_t pixel[4];
    CGContextRef context = CGBitmapContextCreate(pixel, 1, 1, 16, 8, srgb,
                                                 (uint32_t)kCGImageAlphaPremultipliedLast |
                                                     kCGBitmapByteOrder16Little);

    probe_note("deep", "case=rgba16-made made=%d", context != NULL);
    if (context == NULL)
        return;
    for (size_t d = 0; d < COUNT(destinations); d++)
        for (size_t s = 0; s < COUNT(sources); s++) {
            const CGFloat components[4] = {sources[s][0] / 65535.0, sources[s][1] / 65535.0,
                                           sources[s][2] / 65535.0, sources[s][3] / 65535.0};
            memcpy(pixel, destinations[d], sizeof(pixel));
            fill(context, srgb, components, whole);
            probe_note("deep",
                       "case=rgba16-d%zu-s%zu dst=%04x,%04x,%04x,%04x src=%04x,%04x,%04x "
                       "alpha=%04x out=%04x,%04x,%04x,%04x",
                       d, s, destinations[d][0], destinations[d][1], destinations[d][2],
                       destinations[d][3], sources[s][0], sources[s][1], sources[s][2],
                       sources[s][3], pixel[0], pixel[1], pixel[2], pixel[3]);
        }
    CGContextRelease(context);
}

static void deep_floats(const char *name, CFStringRef bitmap_space, CFStringRef source_space)
{
    static const float destinations[][4] = {
        {0, 0, 0, 0},
        {0.25f, 0.5f, 0.75f, 1},
        {0.1f, 0.1f, 0.1f, 0.5f},
        {2, -1, 0.5f, 1},
    };
    static const CGFloat sources[][4] = {
        {1, 0.5, 0.25, 0.5},    {1, 0.5, 0.25, 1}, {1.5, -0.25, 0.5, 1},
        {1.5, -0.25, 0.5, 0.5}, {0, 0, 0, 0.5},    {4, 4, 4, 0.25},
    };
    CGColorSpaceRef space = CGColorSpaceCreateWithName(bitmap_space);
    CGColorSpaceRef from = CGColorSpaceCreateWithName(source_space);
    float pixel[4] = {0, 0, 0, 0};
    CGContextRef context = float_context(pixel, space);
    char item[32];

    probe_note("deep", "case=%s-made space=%d source-space=%d made=%d", name, space != NULL,
               from != NULL, context != NULL);
    for (size_t d = 0; context != NULL && from != NULL && d < COUNT(destinations); d++)
        for (size_t s = 0; s < COUNT(sources); s++) {
            memcpy(pixel, destinations[d], sizeof(pixel));
            fill(context, from, sources[s], whole);
            snprintf(item, sizeof(item), "d%zu-s%zu", d, s);
            note_floats("deep", name, item, pixel);
        }
    CGContextRelease(context);
    CGColorSpaceRelease(from);
    CGColorSpaceRelease(space);
}

// Source-over in 16-bit and float bitmaps. Float destinations: d0 clear, d1
// (0.25,0.5,0.75,1), d2 (0.1,0.1,0.1,0.5), d3 (2,-1,0.5,1). Float sources: s0
// (1,0.5,0.25) alpha 0.5, s1 the same opaque, s2 (1.5,-0.25,0.5) opaque, s3 the same
// alpha 0.5, s4 black alpha 0.5, s5 (4,4,4) alpha 0.25.
static void deep(void)
{
    deep_words();
    deep_floats("float-srgb", kCGColorSpaceSRGB, kCGColorSpaceSRGB);
    deep_floats("float-srgb-from-extended", kCGColorSpaceSRGB, kCGColorSpaceExtendedSRGB);
    deep_floats("float-extended-srgb", kCGColorSpaceExtendedSRGB, kCGColorSpaceExtendedSRGB);
    deep_floats("float-extended-linear", kCGColorSpaceExtendedLinearSRGB,
                kCGColorSpaceExtendedLinearSRGB);
}

// Global alpha k/255 times colour alpha j/255 at full coverage, over destination
// alpha 0 and 128: one line per (d, k), one byte per j.
static void global_alpha(void)
{
    static const int values[] = {0, 1, 64, 127, 128, 200, 254, 255};
    static const int destinations[] = {0, 128};
    struct cg_canvas canvas = cg_canvas_alpha(1, 1);
    uint8_t out[8];
    char text[17];

    for (size_t d = 0; d < COUNT(destinations); d++)
        for (size_t k = 0; k < COUNT(values); k++) {
            for (size_t j = 0; j < COUNT(values); j++) {
                canvas.bytes[0] = (uint8_t)destinations[d];
                CGContextSaveGState(canvas.context);
                CGContextSetAlpha(canvas.context, values[k] / 255.0);
                fill_alpha(canvas.context, values[j], whole);
                CGContextRestoreGState(canvas.context);
                out[j] = canvas.bytes[0];
            }
            probe_note("global-alpha",
                       "case=d%d-k%d colour-alphas=0,1,64,127,128,200,254,255 hex=%s",
                       destinations[d], values[k], cg_hex(text, out, 8));
        }
    cg_canvas_free(&canvas);
}

// Coverage of a quarter, a half and three quarters of the pixel (cut along x or
// along y) times colour alpha, over destination alpha d.
static void cover_alpha(void)
{
    static const int quarters[] = {1, 2, 3};
    static const int alphas[] = {64, 128, 255};
    static const int destinations[] = {0, 128, 255};
    struct cg_canvas canvas = cg_canvas_alpha(1, 1);

    for (int axis = 0; axis < 2; axis++)
        for (size_t q = 0; q < COUNT(quarters); q++)
            for (size_t a = 0; a < COUNT(alphas); a++)
                for (size_t d = 0; d < COUNT(destinations); d++) {
                    const CGFloat part = quarters[q] / 4.0;
                    canvas.bytes[0] = (uint8_t)destinations[d];
                    fill_alpha(canvas.context, alphas[a],
                               axis == 0 ? CGRectMake(0, 0, part, 1) : CGRectMake(0, 0, 1, part));
                    probe_note("cover-alpha", "case=%s-q%d-a%d-d%d out=%02x", axis == 0 ? "x" : "y",
                               quarters[q], alphas[a], destinations[d], canvas.bytes[0]);
                }
    cg_canvas_free(&canvas);
}

// Copy and clear (and normal, to compare) with a partly covered pixel.
static void copy_clear(void)
{
    static const struct mode_name some[] = {
        {kCGBlendModeNormal, "normal"},
        {kCGBlendModeCopy, "copy"},
        {kCGBlendModeClear, "clear"},
    };
    static const uint8_t destinations[3][4] = {
        {64, 128, 192, 255},
        {255, 255, 255, 255},
        {32, 64, 96, 128},
    };
    static const uint8_t source[3] = {255, 128, 0};
    static const int alphas[] = {255, 128};
    static const int quarters[] = {1, 2, 3};
    struct cg_canvas canvas = cg_canvas_rgba(1, 1);
    char dst[9], out[9];

    for (size_t m = 0; m < COUNT(some); m++)
        for (size_t d = 0; d < COUNT(destinations); d++)
            for (size_t a = 0; a < COUNT(alphas); a++)
                for (size_t q = 0; q < COUNT(quarters); q++) {
                    memcpy(canvas.bytes, destinations[d], 4);
                    CGContextSaveGState(canvas.context);
                    CGContextSetBlendMode(canvas.context, some[m].mode);
                    fill_rgba(canvas.context, source, alphas[a],
                              CGRectMake(0, 0, quarters[q] / 4.0, 1));
                    CGContextRestoreGState(canvas.context);
                    probe_note("copy-clear", "case=%s-d%zu-a%d-q%d dst=%s src=ff8000 out=%s",
                               some[m].name, d, alphas[a], quarters[q],
                               cg_hex(dst, destinations[d], 4), cg_hex(out, canvas.bytes, 4));
                }
    cg_canvas_free(&canvas);
}

int main(int argc, char **argv)
{
    probe_enter(argc, argv);
    srgb = CGColorSpaceCreateWithName(kCGColorSpaceSRGB);
    gray = CGColorSpaceCreateWithName(kCGColorSpaceGenericGrayGamma2_2);
    must(srgb != NULL && gray != NULL, "colour spaces");

    over_gray();
    over_rgba();
    over_table();
    mode();
    mode_gray();
    space();
    deep();
    global_alpha();
    cover_alpha();
    copy_clear();

    CGColorSpaceRelease(gray);
    CGColorSpaceRelease(srgb);
    return 0;
}
