// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// Asks how long the bitmap renderer takes for fixed scenes on this machine, so that
// another renderer can be timed on the same scenes. Every scene prints the best time
// of its repetitions and a checksum of what one repetition drew; the times differ
// from run to run, the checksums do not.
//
// Tests/host/coregraphics_bench builds this file against our own library too. It defines
// SPEED_WITHOUT_LATER_PHASES, which leaves out the scenes that the library cannot draw yet.

#include <time.h>

#include "../cg.h"

#define SIDE 1024
#define BUDGET 250000000ull // nanoseconds a scene may use before it stops repeating

static CGColorSpaceRef srgb, p3;
static struct cg_canvas canvas;
static const uint32_t window_format =
    (uint32_t)kCGImageAlphaPremultipliedFirst | kCGBitmapByteOrder32Little;

// The generator: every scene starts it again from the same state.
static uint32_t state;

static void seed(void)
{
    state = 12345;
}

static uint32_t next(void)
{
    state = state * 1664525u + 1013904223u;
    return state >> 8;
}

// A value in [0, limit) with 16 fractional bits.
static CGFloat spread(CGFloat limit)
{
    return (CGFloat)(next() & 0xffff) * limit / 65536.0;
}

// A whole number in [0, limit).
static CGFloat whole(uint32_t limit)
{
    return (CGFloat)(next() % limit);
}

static const CGRect everything = {{0, 0}, {SIDE, SIDE}};

static CGColorRef color_of(CGFloat r, CGFloat g, CGFloat b, CGFloat a)
{
    const CGFloat components[4] = {r, g, b, a};
    CGColorRef color = CGColorCreate(srgb, components);
    must(color != NULL, "color");
    return color;
}

static void set_fill(CGContextRef c, CGFloat r, CGFloat g, CGFloat b, CGFloat a)
{
    CGColorRef color = color_of(r, g, b, a);
    CGContextSetFillColorWithColor(c, color);
    CGColorRelease(color);
}

static void set_stroke(CGContextRef c, CGFloat r, CGFloat g, CGFloat b, CGFloat a)
{
    CGColorRef color = color_of(r, g, b, a);
    CGContextSetStrokeColorWithColor(c, color);
    CGColorRelease(color);
}

// Things the scenes use, made once before any timing.
static CGPathRef round_rect, clip_rect, star;
static CGMutablePathRef polygon, curves;
static CGImageRef opaque_image, alpha_image, small_image, large_image;
static CGGradientRef gradient;
#ifndef SPEED_WITHOUT_LATER_PHASES
static CGColorRef shadow_color;
#endif
static CGColorRef match_color;
static uint8_t *image_bytes[4];
static volatile double sink;

// The pixels are freed by finish().
static void keep_bytes(void *info, const void *data, size_t size)
{
    (void)info;
    (void)data;
    (void)size;
}

static CGImageRef generated(size_t side, bool with_alpha, uint8_t **keep)
{
    uint8_t *bytes = malloc(side * side * 4);
    must(bytes != NULL, "image memory");
    seed();
    // Memory order is B, G, R, A. With alpha the colour values are premultiplied.
    for (size_t i = 0; i < side * side; i++) {
        const uint32_t value = next();
        const uint32_t alpha = with_alpha ? (value >> 16) & 255 : 255;
        bytes[4 * i + 0] = (uint8_t)((value & 255) * alpha / 255);
        bytes[4 * i + 1] = (uint8_t)(((value >> 8) & 255) * alpha / 255);
        bytes[4 * i + 2] = (uint8_t)(((value >> 4) & 255) * alpha / 255);
        bytes[4 * i + 3] = (uint8_t)alpha;
    }
    CGDataProviderRef provider =
        CGDataProviderCreateWithData(NULL, bytes, side * side * 4, keep_bytes);
    must(provider != NULL, "image provider");
    CGImageRef image = CGImageCreate(
        side, side, 8, 32, side * 4, srgb,
        (uint32_t)(with_alpha ? kCGImageAlphaPremultipliedFirst : kCGImageAlphaNoneSkipFirst) |
            kCGBitmapByteOrder32Little,
        provider, NULL, true, kCGRenderingIntentDefault);
    CGDataProviderRelease(provider);
    must(image != NULL, "image");
    *keep = bytes;
    return image;
}

static void prepare(void)
{
    const CGFloat blue[4] = {0.2, 0.4, 0.8, 1};

    round_rect = CGPathCreateWithRoundedRect(CGRectMake(0, 0, 200, 60), 12, 12, NULL);
    clip_rect = CGPathCreateWithRoundedRect(CGRectMake(62, 62, 900, 900), 40, 40, NULL);

    // A star of 200 points: every vertex is 79 steps of 1/200 turn after the last.
    CGMutablePathRef path = CGPathCreateMutable();
    for (int i = 0; i < 200; i++) {
        const double angle = 2 * M_PI * (double)((i * 79) % 200) / 200.0;
        const CGFloat x = 512 + 500 * cos(angle), y = 512 + 500 * sin(angle);
        if (i == 0)
            CGPathMoveToPoint(path, NULL, x, y);
        else
            CGPathAddLineToPoint(path, NULL, x, y);
    }
    CGPathCloseSubpath(path);
    star = path;

    // A noisy spiral of 10000 segments.
    seed();
    polygon = CGPathCreateMutable();
    CGPathMoveToPoint(polygon, NULL, 512 + 10, 512);
    for (int i = 1; i <= 10000; i++) {
        const double angle = i * 0.02, radius = 10 + i * 0.049 + spread(6) - 3;
        CGPathAddLineToPoint(polygon, NULL, 512 + radius * cos(angle), 512 + radius * sin(angle));
    }
    CGPathCloseSubpath(polygon);

    // 1000 cubic curves along a closed figure, control points up to 40 away from it.
    seed();
    curves = CGPathCreateMutable();
    CGPathMoveToPoint(curves, NULL, 512 + 450, 512);
    for (int i = 1; i <= 1000; i++) {
        const double t0 = 2 * M_PI * (i - 1) / 1000.0, t1 = 2 * M_PI * i / 1000.0;
        const double ta = t0 + (t1 - t0) / 3, tb = t0 + 2 * (t1 - t0) / 3;
        const CGFloat ax = 512 + 450 * cos(3 * ta) + spread(80) - 40;
        const CGFloat ay = 512 + 450 * sin(2 * ta) + spread(80) - 40;
        const CGFloat bx = 512 + 450 * cos(3 * tb) + spread(80) - 40;
        const CGFloat by = 512 + 450 * sin(2 * tb) + spread(80) - 40;
        CGPathAddCurveToPoint(curves, NULL, ax, ay, bx, by, 512 + 450 * cos(3 * t1),
                              512 + 450 * sin(2 * t1));
    }
    CGPathCloseSubpath(curves);

    opaque_image = generated(1024, false, &image_bytes[0]);
    alpha_image = generated(1024, true, &image_bytes[1]);
    small_image = generated(256, false, &image_bytes[2]);
    large_image = generated(2048, false, &image_bytes[3]);
    static const CGFloat stops[12] = {1, 0, 0, 1, 0, 1, 0, 1, 0, 0, 1, 1};
    static const CGFloat places[3] = {0, 0.5, 1};
    gradient = CGGradientCreateWithColorComponents(srgb, stops, places, 3);
    must(gradient != NULL, "gradient");
#ifndef SPEED_WITHOUT_LATER_PHASES
    shadow_color = color_of(0, 0, 0, 0.5);
#endif
    match_color = CGColorCreate(srgb, blue);
    must(round_rect && clip_rect && star && polygon && curves && match_color, "scene objects");
}

static void finish(void)
{
    CGColorRelease(match_color);
#ifndef SPEED_WITHOUT_LATER_PHASES
    CGColorRelease(shadow_color);
#endif
    CGGradientRelease(gradient);
    CGImageRelease(large_image);
    CGImageRelease(small_image);
    CGImageRelease(alpha_image);
    CGImageRelease(opaque_image);
    for (int i = 0; i < 4; i++)
        free(image_bytes[i]);
    CGPathRelease(curves);
    CGPathRelease(polygon);
    CGPathRelease(star);
    CGPathRelease(clip_rect);
    CGPathRelease(round_rect);
}

// ---- the scenes ----

static void fill_opaque_rect(CGContextRef c)
{
    set_fill(c, 0.2, 0.4, 0.8, 1);
    CGContextFillRect(c, everything);
}

static void fill_alpha_rect(CGContextRef c)
{
    set_fill(c, 0.2, 0.4, 0.8, 0.5);
    CGContextFillRect(c, everything);
}

static void fill_copy_rect(CGContextRef c)
{
    CGContextSetBlendMode(c, kCGBlendModeCopy);
    set_fill(c, 0.2, 0.4, 0.8, 0.5);
    CGContextFillRect(c, everything);
}

static void fill_small_rects(CGContextRef c)
{
    set_fill(c, 0.8, 0.3, 0.1, 1);
    for (int i = 0; i < 10000; i++) {
        const CGFloat x = whole(SIDE - 8), y = whole(SIDE - 8);
        CGContextFillRect(c, CGRectMake(x, y, 8, 8));
    }
}

static void fill_frac_rects(CGContextRef c)
{
    set_fill(c, 0.8, 0.3, 0.1, 0.5);
    for (int i = 0; i < 10000; i++) {
        const CGFloat x = spread(SIDE - 12), y = spread(SIDE - 12);
        const CGFloat w = 4 + spread(8), h = 4 + spread(8);
        CGContextFillRect(c, CGRectMake(x, y, w, h));
    }
}

static void circles(CGContextRef c, int count, CGFloat radius)
{
    set_fill(c, 0.1, 0.7, 0.3, 1);
    for (int i = 0; i < count; i++) {
        const CGFloat x = spread(SIDE - 2 * radius), y = spread(SIDE - 2 * radius);
        CGContextFillEllipseInRect(c, CGRectMake(x, y, 2 * radius, 2 * radius));
    }
}

static void fill_circle_r4(CGContextRef c)
{
    circles(c, 2000, 4);
}

static void fill_circle_r32(CGContextRef c)
{
    circles(c, 200, 32);
}

static void fill_circle_r400(CGContextRef c)
{
    circles(c, 2, 400);
}

static void fill_roundrect(CGContextRef c)
{
    set_fill(c, 0.5, 0.2, 0.7, 1);
    for (int i = 0; i < 500; i++) {
        const CGFloat x = spread(SIDE - 200), y = spread(SIDE - 60);
        CGContextSaveGState(c);
        CGContextTranslateCTM(c, x, y);
        CGContextAddPath(c, round_rect);
        CGContextFillPath(c);
        CGContextRestoreGState(c);
    }
}

static void fill_star(CGContextRef c)
{
    set_fill(c, 0.9, 0.8, 0.1, 1);
    CGContextAddPath(c, star);
    CGContextFillPath(c);
}

static void fill_star_eo(CGContextRef c)
{
    set_fill(c, 0.9, 0.8, 0.1, 1);
    CGContextAddPath(c, star);
    CGContextEOFillPath(c);
}

static void fill_polygon_10k(CGContextRef c)
{
    set_fill(c, 0.1, 0.1, 0.1, 1);
    CGContextAddPath(c, polygon);
    CGContextFillPath(c);
}

static void fill_curves(CGContextRef c)
{
    set_fill(c, 0.3, 0.6, 0.9, 1);
    CGContextAddPath(c, curves);
    CGContextFillPath(c);
}

// 2000 separate segments, each at most 100 long in x and in y, stroked by one call.
static void lines(CGContextRef c, CGFloat width)
{
    set_stroke(c, 0, 0, 0, 1);
    CGContextSetLineWidth(c, width);
    CGContextSetLineJoin(c, kCGLineJoinRound);
    CGContextSetLineCap(c, kCGLineCapRound);
    for (int i = 0; i < 2000; i++) {
        const CGFloat x = 100 + spread(SIDE - 200), y = 100 + spread(SIDE - 200);
        const CGFloat dx = spread(200) - 100, dy = spread(200) - 100;
        CGContextMoveToPoint(c, x, y);
        CGContextAddLineToPoint(c, x + dx, y + dy);
    }
    CGContextStrokePath(c);
}

static void stroke_lines(CGContextRef c)
{
    lines(c, 1);
}

static void stroke_lines_w5(CGContextRef c)
{
    lines(c, 5);
}

static void stroke_curve_dash(CGContextRef c)
{
    static const CGFloat dash[2] = {6, 3};
    set_stroke(c, 0.6, 0, 0, 1);
    CGContextSetLineWidth(c, 2);
    CGContextSetLineDash(c, 0, dash, 2);
    CGContextAddPath(c, curves);
    CGContextStrokePath(c);
}

static void clip_roundrect_fill(CGContextRef c)
{
    set_fill(c, 0.2, 0.4, 0.8, 0.5);
    for (int i = 0; i < 200; i++) {
        CGContextSaveGState(c);
        CGContextAddPath(c, clip_rect);
        CGContextClip(c);
        CGContextFillRect(c, everything);
        CGContextRestoreGState(c);
    }
}

#ifndef SPEED_WITHOUT_LATER_PHASES
static void image_1to1_opaque(CGContextRef c)
{
    CGContextDrawImage(c, everything, opaque_image);
}

static void image_1to1_alpha(CGContextRef c)
{
    CGContextDrawImage(c, everything, alpha_image);
}

static void image_scale_up_none(CGContextRef c)
{
    CGContextSetInterpolationQuality(c, kCGInterpolationNone);
    CGContextDrawImage(c, everything, small_image);
}

static void image_scale_up_low(CGContextRef c)
{
    CGContextSetInterpolationQuality(c, kCGInterpolationLow);
    CGContextDrawImage(c, everything, small_image);
}

static void image_scale_up_high(CGContextRef c)
{
    CGContextSetInterpolationQuality(c, kCGInterpolationHigh);
    CGContextDrawImage(c, everything, small_image);
}

static void image_scale_down_high(CGContextRef c)
{
    CGContextSetInterpolationQuality(c, kCGInterpolationHigh);
    CGContextDrawImage(c, everything, large_image);
}

static void image_rotate(CGContextRef c)
{
    CGContextTranslateCTM(c, 512, 512);
    CGContextRotateCTM(c, M_PI / 7);
    CGContextScaleCTM(c, 3, 3);
    CGContextDrawImage(c, CGRectMake(-128, -128, 256, 256), small_image);
}

#endif

static void gradient_linear(CGContextRef c)
{
    CGContextDrawLinearGradient(c, gradient, CGPointMake(0, 0), CGPointMake(SIDE, SIDE), 0);
}

static void gradient_radial(CGContextRef c)
{
    CGContextDrawRadialGradient(c, gradient, CGPointMake(512, 512), 0, CGPointMake(512, 512), 512,
                                0);
}

// Two shapes in a cell of 16 by 16, over the whole canvas.
static void pattern_cell(void *info, CGContextRef c)
{
    (void)info;
    CGContextSetRGBFillColor(c, 0.9, 0.3, 0.2, 1);
    CGContextFillEllipseInRect(c, CGRectMake(1, 1, 12, 12));
    CGContextSetRGBFillColor(c, 0.2, 0.3, 0.8, 0.8);
    CGContextFillRect(c, CGRectMake(9, 9, 7, 7));
}

static void fill_with_pattern(CGContextRef c, CGAffineTransform m)
{
    static const CGPatternCallbacks callbacks = {0, pattern_cell, NULL};
    const CGFloat one = 1;
    CGColorSpaceRef space = CGColorSpaceCreatePattern(NULL);
    CGPatternRef cells = CGPatternCreate(NULL, CGRectMake(0, 0, 16, 16), m, 16, 16,
                                         kCGPatternTilingConstantSpacing, true, &callbacks);
    must(space != NULL && cells != NULL, "pattern");
    CGContextSetFillColorSpace(c, space);
    CGContextSetFillPattern(c, cells, &one);
    CGContextFillRect(c, CGRectMake(0, 0, SIDE, SIDE));
    CGPatternRelease(cells);
    CGColorSpaceRelease(space);
}

static void pattern(CGContextRef c)
{
    fill_with_pattern(c, CGAffineTransformIdentity);
}

static void pattern_turned(CGContextRef c)
{
    fill_with_pattern(c, CGAffineTransformMake(0.8, 0.6, -0.6, 0.8, 0, 0));
}

#ifndef SPEED_WITHOUT_LATER_PHASES
static void layer_alpha(CGContextRef c)
{
    CGContextSetAlpha(c, 0.5);
    CGContextBeginTransparencyLayer(c, NULL);
    set_fill(c, 0.8, 0.3, 0.1, 1);
    for (int i = 0; i < 100; i++) {
        const CGFloat x = whole(SIDE - 100), y = whole(SIDE - 100);
        CGContextFillRect(c, CGRectMake(x, y, 100, 100));
    }
    CGContextEndTransparencyLayer(c);
}

static void shadow_rect(CGContextRef c)
{
    CGContextSetShadowWithColor(c, CGSizeMake(5, -5), 10, shadow_color);
    set_fill(c, 0.9, 0.9, 0.9, 1);
    for (int i = 0; i < 20; i++) {
        const CGFloat x = 20 + whole(SIDE - 240), y = 20 + whole(SIDE - 240);
        CGContextFillRect(c, CGRectMake(x, y, 200, 200));
    }
}
#endif

static void path_build(CGContextRef c)
{
    (void)c;
    CGMutablePathRef path = CGPathCreateMutable();
    CGPathMoveToPoint(path, NULL, 0, 0);
    for (int i = 0; i < 100000; i++)
        CGPathAddLineToPoint(path, NULL, spread(SIDE), spread(SIDE));
    CGPathRelease(path);
}

// 100 times: a fresh copy of the 1000-curve path and its bounding box.
static void path_bounds(CGContextRef c)
{
    (void)c;
    for (int i = 0; i < 100; i++) {
        CGMutablePathRef fresh = CGPathCreateMutableCopy(curves);
        const CGRect box = CGPathGetPathBoundingBox(fresh);
        sink += box.size.width;
        CGPathRelease(fresh);
    }
}

static void path_contains(CGContextRef c)
{
    (void)c;
    int inside = 0;
    for (int i = 0; i < 10000; i++) {
        const CGFloat x = spread(SIDE), y = spread(SIDE);
        inside += CGPathContainsPoint(polygon, NULL, CGPointMake(x, y), false);
    }
    sink += inside;
}

static void gstate(CGContextRef c)
{
    for (int i = 0; i < 100000; i++) {
        CGContextSaveGState(c);
        CGContextTranslateCTM(c, 1, 1);
        CGContextRestoreGState(c);
    }
}

static void convert_color(CGContextRef c)
{
    (void)c;
    for (int i = 0; i < 100000; i++) {
        CGColorRef other = CGColorCreateCopyByMatchingToColorSpace(p3, kCGRenderingIntentDefault,
                                                                   match_color, NULL);
        CGColorRelease(other);
    }
}

// ---- the timing ----

// How the `pixels` of a scene were computed: AREA is the sum of the areas of the
// shapes as the probe asked for them (overlaps counted each time), COVERED is the
// number of canvas pixels that one repetition left different from the cleared
// canvas, NONE is a scene that draws nothing.
enum counting { AREA, COVERED, NONE };

static void once(void (*scene)(CGContextRef))
{
    seed();
    CGContextSaveGState(canvas.context);
    scene(canvas.context);
    CGContextRestoreGState(canvas.context);
}

static void run(const char *name, void (*scene)(CGContextRef), enum counting how, double area)
{
    static const char *const hows[3] = {"area", "covered", "none"};
    const uint64_t start = clock_gettime_nsec_np(CLOCK_UPTIME_RAW);
    uint64_t best = UINT64_MAX;
    uint32_t checksum = 0;
    unsigned long long pixels = (unsigned long long)area;
    unsigned reps = 0;

    // One repetition from a cleared canvas for the checksum; it is not timed.
    cg_canvas_clear(&canvas);
    once(scene);
    for (size_t i = 0; i < (size_t)SIDE * SIDE * 4; i++)
        checksum += canvas.bytes[i];
    if (how == COVERED) {
        pixels = 0;
        for (size_t i = 0; i < (size_t)SIDE * SIDE; i++) {
            uint32_t pixel;
            memcpy(&pixel, canvas.bytes + 4 * i, 4);
            pixels += pixel != 0;
        }
    }

    do {
        cg_canvas_clear(&canvas);
        const uint64_t before = clock_gettime_nsec_np(CLOCK_UPTIME_RAW);
        once(scene);
        const uint64_t taken = clock_gettime_nsec_np(CLOCK_UPTIME_RAW) - before;
        if (taken < best)
            best = taken;
        reps++;
    } while (reps < 3 || clock_gettime_nsec_np(CLOCK_UPTIME_RAW) - start < BUDGET);

    probe_note("scene", "case=%s ns=%llu reps=%u pixels=%llu pixels-how=%s checksum=%u", name,
               (unsigned long long)best, reps, pixels, hows[how], (unsigned)checksum);
}

int main(int argc, char **argv)
{
    const double full = (double)SIDE * SIDE;

    probe_enter(argc, argv);
    srgb = CGColorSpaceCreateWithName(kCGColorSpaceSRGB);
    p3 = CGColorSpaceCreateWithName(kCGColorSpaceDisplayP3);
    must(srgb != NULL && p3 != NULL, "colour spaces");
    canvas = cg_canvas_make(SIDE, SIDE, 4, srgb, window_format);
    must(canvas.context != NULL, "canvas");
    CGContextSetShouldAntialias(canvas.context, true);
    prepare();

    probe_note("machine", "case=facts cpus=%ld pointer-bits=%zu", sysconf(_SC_NPROCESSORS_ONLN),
               sizeof(void *) * 8);

    run("fill-opaque-rect", fill_opaque_rect, AREA, full);
    run("fill-alpha-rect", fill_alpha_rect, AREA, full);
    run("fill-copy-rect", fill_copy_rect, AREA, full);
    run("fill-small-rects", fill_small_rects, AREA, 10000.0 * 64);
    // Widths and heights are 4..12, 8 on average.
    run("fill-frac-rects", fill_frac_rects, AREA, 10000.0 * 64);
    run("fill-circle-r4", fill_circle_r4, AREA, 2000 * M_PI * 16);
    run("fill-circle-r32", fill_circle_r32, AREA, 200 * M_PI * 1024);
    run("fill-circle-r400", fill_circle_r400, AREA, 2 * M_PI * 160000);
    run("fill-roundrect", fill_roundrect, AREA, 500 * (200.0 * 60 - (4 - M_PI) * 144));
    run("fill-star", fill_star, COVERED, 0);
    run("fill-star-eo", fill_star_eo, COVERED, 0);
    run("fill-polygon-10k", fill_polygon_10k, COVERED, 0);
    run("fill-curves", fill_curves, COVERED, 0);
    run("stroke-lines", stroke_lines, COVERED, 0);
    run("stroke-lines-w5", stroke_lines_w5, COVERED, 0);
    run("stroke-curve-dash", stroke_curve_dash, COVERED, 0);
    run("clip-roundrect-fill", clip_roundrect_fill, AREA, 200 * (900.0 * 900 - (4 - M_PI) * 1600));
#ifndef SPEED_WITHOUT_LATER_PHASES
    run("image-1to1-opaque", image_1to1_opaque, AREA, full);
    run("image-1to1-alpha", image_1to1_alpha, AREA, full);
    run("image-scale-up-none", image_scale_up_none, AREA, full);
    run("image-scale-up-low", image_scale_up_low, AREA, full);
    run("image-scale-up-high", image_scale_up_high, AREA, full);
    run("image-scale-down-high", image_scale_down_high, AREA, full);
    run("image-rotate", image_rotate, COVERED, 0);
#endif
    run("gradient-linear", gradient_linear, AREA, full);
    run("gradient-radial", gradient_radial, COVERED, 0);
    run("pattern", pattern, COVERED, 0);
    run("pattern-turned", pattern_turned, COVERED, 0);
#ifndef SPEED_WITHOUT_LATER_PHASES
    run("layer-alpha", layer_alpha, AREA, 100.0 * 100 * 100);
    run("shadow-rect", shadow_rect, AREA, 20.0 * 200 * 200);
#endif
    run("path-build", path_build, NONE, 0);
    run("path-bounds", path_bounds, NONE, 0);
    run("path-contains", path_contains, NONE, 0);
    run("gstate", gstate, NONE, 0);
    run("convert-color", convert_color, NONE, 0);

    finish();
    cg_canvas_free(&canvas);
    CGColorSpaceRelease(p3);
    CGColorSpaceRelease(srgb);
    return 0;
}
