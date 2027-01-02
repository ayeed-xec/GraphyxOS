// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// Patterns: their objects, where the cells lie, what a cell's code may do, and what it may not
// break. The pictures follow the rules in src/paint/tiling.h, which are not measured yet.

#include <math.h>
#include <string.h>

#include "api/objects.h"
#include "cf_standin.h"
#include "check.h"

// What the code of a cell gets and counts.
struct cell {
    void (*draw)(struct cell *cell, CGContextRef c);
    int drawn, released;
    CGContextRef outer; // another context that the code touches
    CGPatternRef other;
    CGAffineTransform ctm; // of the last call
    CGRect clip;
};

static void cell_draw(void *info, CGContextRef c)
{
    struct cell *cell = info;

    cell->drawn++;
    cell->ctm = CGContextGetCTM(c);
    cell->clip = CGContextGetClipBoundingBox(c);
    if (cell->draw != NULL)
        cell->draw(cell, c);
}

static void cell_release(void *info)
{
    ((struct cell *)info)->released++;
}

static const CGPatternCallbacks callbacks = {0, cell_draw, cell_release};

static CGPatternRef pattern_of(struct cell *cell, CGRect bounds, CGAffineTransform m, double x,
                               double y, CGPatternTiling tiling, bool colored)
{
    CGPatternRef pattern = CGPatternCreate(cell, bounds, m, x, y, tiling, colored, &callbacks);

    CHECK(pattern != NULL);
    return pattern;
}

// Red in the lower left quarter of a cell of 4 by 4.
static void red_corner(struct cell *cell, CGContextRef c)
{
    (void)cell;
    CGContextSetRGBFillColor(c, 1, 0, 0, 1);
    CGContextFillRect(c, CGRectMake(0, 0, 2, 2));
}

static void fill_all(struct cell *cell, CGContextRef c)
{
    (void)cell;
    CGContextSetRGBFillColor(c, 0, 0, 1, 1);
    CGContextFillRect(c, CGRectInfinite);
}

enum { SIDE = 24 };

static CGContextRef context_of(CGImageAlphaInfo alpha)
{
    CGColorSpaceRef space =
        alpha == kCGImageAlphaNone ? CGColorSpaceCreateDeviceGray() : CGColorSpaceCreateDeviceRGB();
    CGContextRef c = CGBitmapContextCreate(
        NULL, SIDE, SIDE, 8, 0, alpha == kCGImageAlphaOnly ? NULL : space, (CGBitmapInfo)alpha);

    CGColorSpaceRelease(space);
    CHECK(c != NULL);
    return c;
}

// The bytes of the pixel whose lower left corner is x, y.
static const uint8_t *pixel(CGContextRef c, int x, int y)
{
    const uint8_t *bytes = CGBitmapContextGetData(c);

    return bytes + (size_t)(SIDE - 1 - y) * CGBitmapContextGetBytesPerRow(c) +
           (size_t)x * (CGBitmapContextGetBitsPerPixel(c) / 8);
}

static bool is_rgba(CGContextRef c, int x, int y, int r, int g, int b, int a)
{
    const uint8_t *p = pixel(c, x, y);

    return p[0] == r && p[1] == g && p[2] == b && p[3] == a;
}

static void set_pattern(CGContextRef c, CGPatternRef pattern, double alpha)
{
    CGColorSpaceRef space = CGColorSpaceCreatePattern(NULL);

    CGContextSetFillColorSpace(c, space);
    CGContextSetFillPattern(c, pattern, &alpha);
    CGColorSpaceRelease(space);
}

static void objects(void)
{
    struct cell cell = {.draw = red_corner};
    CGColorSpaceRef rgb = CGColorSpaceCreateDeviceRGB();
    CGColorSpaceRef plain = CGColorSpaceCreatePattern(NULL);
    CGColorSpaceRef under = CGColorSpaceCreatePattern(rgb), same = CGColorSpaceCreatePattern(rgb);
    CGPatternRef colored = pattern_of(&cell, CGRectMake(4, 4, -4, -4), CGAffineTransformIdentity, 4,
                                      4, kCGPatternTilingNoDistortion, true);
    CGPatternRef stencil = pattern_of(&cell, CGRectMake(0, 0, 4, 4), CGAffineTransformIdentity, 4,
                                      4, kCGPatternTilingNoDistortion, false);
    const CGFloat numbers[4] = {2, 0.5, 0, 0.25};
    CGColorRef color, half, equal;
    void *volatile none = NULL;

    CHECK(CFGetTypeID(colored) == CGPatternGetTypeID() && CGPatternRetain(none) == NULL);
    CGPatternRelease(none);
    CHECK(CGPatternCreate(NULL, CGRectZero, CGAffineTransformIdentity, 1, 1, 0, true, none) ==
          NULL);
    CHECK(CGColorSpaceGetModel(plain) == kCGColorSpaceModelPattern);
    CHECK(CGColorSpaceGetNumberOfComponents(plain) == 0 &&
          CGColorSpaceGetNumberOfComponents(under) == 3);
    CHECK(CGColorSpaceGetBaseColorSpace(plain) == NULL &&
          CGColorSpaceGetBaseColorSpace(under) == rgb);
    CHECK(CGColorSpaceCreatePattern(under) == NULL);
    CHECK(CFEqual(under, same) && CFHash(under) == CFHash(same) && !CFEqual(under, plain) &&
          !CFEqual(under, rgb));
    CHECK(!CGColorSpaceSupportsOutput(under) && !CGColorSpaceUsesExtendedRange(plain) &&
          CFEqual(CGColorSpaceGetName(plain), CFSTR("kCGColorSpaceColoredPattern")) &&
          CGColorSpaceCreateLinearized(under) == NULL);

    // Each kind of pattern has its kind of space.
    CHECK(CGColorCreateWithPattern(plain, stencil, numbers) == NULL);
    CHECK(CGColorCreateWithPattern(under, colored, numbers) == NULL);
    CHECK(CGColorCreateWithPattern(rgb, colored, numbers) == NULL);
    CHECK(CGColorCreate(plain, numbers) == NULL);
    color = CGColorCreateWithPattern(under, stencil, numbers);
    equal = CGColorCreateWithPattern(same, stencil, numbers);
    CHECK(CGColorGetPattern(color) == stencil && CGColorGetNumberOfComponents(color) == 4);
    CHECK(CGColorGetComponents(color)[0] == 1 && CGColorGetAlpha(color) == 0.25);
    CHECK(CGColorEqualToColor(color, equal) && CFHash(color) == CFHash(equal));
    half = CGColorCreateCopyWithAlpha(color, 0.5);
    CHECK(CGColorGetPattern(half) == stencil && !CGColorEqualToColor(color, half));
    CHECK(CGColorCreateCopyByMatchingToColorSpace(rgb, kCGRenderingIntentDefault, color, NULL) ==
          NULL);
    // Nothing else is made of such a space.
    CHECK(CGGradientCreateWithColorComponents(under, numbers, numbers + 1, 1) == NULL);
    CHECK(CGBitmapContextCreate(NULL, 4, 4, 8, 0, under,
                                (CGBitmapInfo)kCGImageAlphaPremultipliedLast) == NULL);
    CGColorRelease(color);
    CGColorRelease(equal);
    CGColorRelease(half);
    CGColorSpaceRelease(under);
    CGColorSpaceRelease(same);
    CGColorSpaceRelease(plain);
    CGColorSpaceRelease(rgb);
    CHECK(cell.released == 0);
    CGPatternRelease(colored);
    CHECK(cell.released == 1);
    CGPatternRelease(stencil);
    CHECK(cell.released == 2 && cell.drawn == 0);
}

// The cell is drawn once, and lies in the context's space and not in that of the moment.
static void repeated(void)
{
    struct cell cell = {.draw = red_corner};
    CGContextRef c = context_of(kCGImageAlphaPremultipliedLast);
    CGPatternRef pattern = pattern_of(&cell, CGRectMake(0, 0, 4, 4), CGAffineTransformIdentity, 4,
                                      4, kCGPatternTilingNoDistortion, true);
    bool right = true;

    set_pattern(c, pattern, 1);
    CGContextTranslateCTM(c, 1, 1);
    CGContextScaleCTM(c, 2, 2);
    CGContextFillRect(c, CGRectMake(0, 0, 10, 10)); // pixels 1 to 20
    for (int y = 0; y < SIDE; y++)
        for (int x = 0; x < SIDE; x++) {
            bool in = x >= 1 && x < 21 && y >= 1 && y < 21 && x % 4 < 2 && y % 4 < 2;

            right = right && is_rgba(c, x, y, in ? 255 : 0, 0, 0, in ? 255 : 0);
        }
    CHECK(right);
    CHECK(cell.drawn == 1 && CGRectEqualToRect(cell.clip, CGRectMake(0, 0, 4, 4)));

    // The phase moves the cells, and the alphas multiply.
    CGContextClearRect(c, CGRectInfinite);
    CGContextSetPatternPhase(c, CGSizeMake(1, 2));
    CGContextSetAlpha(c, 0.5);
    set_pattern(c, pattern, 0.5);
    CGContextFillRect(c, CGRectInfinite);
    CHECK(is_rgba(c, 1, 2, 64, 0, 0, 64) && is_rgba(c, 6, 7, 64, 0, 0, 64));
    CHECK(is_rgba(c, 0, 2, 0, 0, 0, 0) && is_rgba(c, 1, 1, 0, 0, 0, 0));
    CGPatternRelease(pattern);
    CGContextRelease(c);
    CHECK(cell.released == 1);
}

// The same through a clip, a path, a stroke and a thin stroke: the shape's coverage.
static void shapes(void)
{
    struct cell cell = {.draw = fill_all};
    CGContextRef c = context_of(kCGImageAlphaPremultipliedLast);
    CGContextRef solid = context_of(kCGImageAlphaPremultipliedLast);
    CGPatternRef pattern = pattern_of(&cell, CGRectMake(0, 0, 3, 5), CGAffineTransformIdentity, 3,
                                      5, kCGPatternTilingConstantSpacing, true);
    CGColorSpaceRef space = CGColorSpaceCreatePattern(NULL);
    const CGFloat one = 1;
    CGContextRef both[2] = {c, solid};

    CGContextSetFillColorSpace(c, space);
    CGContextSetStrokeColorSpace(c, space);
    CGContextSetFillPattern(c, pattern, &one);
    CGContextSetStrokePattern(c, pattern, &one);
    CGColorSpaceRelease(space);
    CGContextSetRGBFillColor(solid, 0, 0, 1, 1);
    CGContextSetRGBStrokeColor(solid, 0, 0, 1, 1);
    for (int i = 0; i < 2; i++) {
        CGContextSaveGState(both[i]);
        CGContextAddEllipseInRect(both[i], CGRectMake(1, 1, 20, 21));
        CGContextClip(both[i]);
        CGContextFillEllipseInRect(both[i], CGRectMake(4.5, 3, 20, 9));
        CGContextRestoreGState(both[i]);
        CGContextStrokeEllipseInRect(both[i], CGRectMake(2, 12, 15, 9));
        CGContextSetLineWidth(both[i], 3);
        CGContextMoveToPoint(both[i], 2, 20);
        CGContextAddLineToPoint(both[i], 20, 1);
        CGContextDrawPath(both[i], kCGPathFillStroke);
    }
    CHECK(memcmp(CGBitmapContextGetData(c), CGBitmapContextGetData(solid),
                 CGBitmapContextGetBytesPerRow(c) * SIDE) == 0);
    CGContextRelease(solid);
    CGContextRelease(c);
    CGPatternRelease(pattern);
    CHECK(cell.released == 1);
}

// A stencil takes its colour when it is painted, in every format.
static void stencils(void)
{
    static const CGImageAlphaInfo formats[] = {kCGImageAlphaPremultipliedLast, kCGImageAlphaNone,
                                               kCGImageAlphaOnly, kCGImageAlphaNoneSkipLast};

    for (size_t i = 0; i < 4; i++) {
        struct cell cell = {.draw = red_corner};
        CGContextRef c = context_of(formats[i]);
        CGColorSpaceRef gray = CGColorSpaceCreateDeviceGray();
        CGColorSpaceRef space = CGColorSpaceCreatePattern(gray);
        CGPatternRef pattern = pattern_of(&cell, CGRectMake(0, 0, 4, 4), CGAffineTransformIdentity,
                                          4, 4, kCGPatternTilingConstantSpacing, false);
        CGColorRef color = CGColorCreateWithPattern(space, pattern, (CGFloat[]){1, 0.6});
        const uint8_t *in, *beside;

        CGContextSetFillColorWithColor(c, color);
        CGContextFillRect(c, CGRectInfinite);
        in = pixel(c, 5, 5);
        beside = pixel(c, 7, 5);
        CHECK(in[0] == 153 && beside[0] == 0);
        if (i == 0)
            CHECK(in[1] == 153 && in[2] == 153 && in[3] == 153 && beside[3] == 0);
        CGColorRelease(color);
        CGPatternRelease(pattern);
        CGColorSpaceRelease(space);
        CGColorSpaceRelease(gray);
        CGContextRelease(c);
        CHECK(cell.released == 1 && cell.drawn == 1);
    }
}

// A colour pattern over white gray without alpha.
static void gray(void)
{
    struct cell cell = {.draw = red_corner};
    CGContextRef c = context_of(kCGImageAlphaNone);
    CGPatternRef pattern = pattern_of(&cell, CGRectMake(0, 0, 4, 4), CGAffineTransformIdentity, 4,
                                      4, kCGPatternTilingConstantSpacing, true);
    uint8_t red;

    CGContextSetRGBFillColor(c, 1, 0, 0, 1);
    CGContextFillRect(c, CGRectMake(0, 0, 1, 1));
    red = *pixel(c, 0, 0);
    CGContextSetGrayFillColor(c, 1, 1);
    CGContextFillRect(c, CGRectInfinite);
    set_pattern(c, pattern, 1);
    CGContextFillRect(c, CGRectInfinite);
    CHECK(*pixel(c, 4, 4) == red && *pixel(c, 6, 4) == 255);
    CGPatternRelease(pattern);
    CGContextRelease(c);
}

static void dot(struct cell *cell, CGContextRef c)
{
    (void)cell;
    CGContextSetRGBFillColor(c, 0, 1, 0, 1);
    CGContextFillRect(c, CGRectMake(0, 0, 1, 1));
    CGContextFillRect(c, CGRectMake(5, 0, 1, 1));
}

// Cells that are wider than their step lie on each other; cells that are not a whole number of
// pixels apart each go to the nearest one. The code is called once for both.
static void spacing(void)
{
    struct cell cell = {.draw = dot};
    CGContextRef c = context_of(kCGImageAlphaPremultipliedLast);
    CGPatternRef pattern = pattern_of(&cell, CGRectMake(0, 0, 6, 1), CGAffineTransformIdentity, 4,
                                      1, kCGPatternTilingConstantSpacing, true);
    bool right = true;

    set_pattern(c, pattern, 1);
    CGContextFillRect(c, CGRectInfinite);
    for (int x = 0; x < SIDE; x++)
        right = right && (pixel(c, x, 3)[1] == 255) == (x % 4 < 2);
    CHECK(right && cell.drawn == 1);
    CGPatternRelease(pattern);

    CGContextClearRect(c, CGRectInfinite);
    cell = (struct cell){.draw = red_corner};
    pattern = pattern_of(&cell, CGRectMake(0, 0, 2, 2), CGAffineTransformIdentity, 4.5, 4,
                         kCGPatternTilingNoDistortion, true);
    set_pattern(c, pattern, 1);
    CGContextFillRect(c, CGRectInfinite);
    for (int x = 0; x < SIDE; x++) {
        bool in = x % 9 == 0 || x % 9 == 1 || x % 9 == 5 || x % 9 == 6; // at 0, 4.5, 9 ...

        right = right && (pixel(c, x, 1)[0] == 255) == in;
    }
    CHECK(right && cell.drawn == 1);
    CGPatternRelease(pattern);
    CGContextRelease(c);
}

// Turned cells: their places are the ones of the matrix.
static void turned(void)
{
    struct cell cell = {.draw = fill_all};
    CGContextRef c = context_of(kCGImageAlphaPremultipliedLast);
    CGAffineTransform turn = CGAffineTransformMakeRotation(0.5);
    CGPatternRef pattern =
        pattern_of(&cell, CGRectMake(0, 0, 4, 4), turn, 8, 8, kCGPatternTilingNoDistortion, true);
    bool right = true;

    set_pattern(c, pattern, 1);
    CGContextFillRect(c, CGRectInfinite);
    for (int y = 0; y < SIDE; y++)
        for (int x = 0; x < SIDE; x++) {
            CGPoint p = CGPointApplyAffineTransform(CGPointMake(x + 0.5, y + 0.5),
                                                    CGAffineTransformInvert(turn));
            double u = p.x - 8 * floor(p.x / 8), v = p.y - 8 * floor(p.y / 8);
            uint8_t blue = pixel(c, x, y)[2];

            // Not near a side, where a pixel is covered in part.
            if (u > 0.8 && u < 3.2 && v > 0.8 && v < 3.2)
                right = right && blue == 255;
            else if ((u > 4.8 && u < 7.2) || (v > 4.8 && v < 7.2))
                right = right && blue == 0;
        }
    CHECK(right && cell.drawn > 9);
    CGPatternRelease(pattern);
    CGContextRelease(c);
}

// The code paints with its own pattern, or with one whose code does.
static void with_itself(struct cell *cell, CGContextRef c)
{
    set_pattern(c, cell->other, 1);
    CGContextFillRect(c, CGRectInfinite);
    red_corner(cell, c);
}

// The code leaves the canvas's states, path and clip in disorder and keeps the canvas.
static void disorder(struct cell *cell, CGContextRef c)
{
    for (int i = 0; i < 5; i++)
        CGContextSaveGState(c);
    for (int i = 0; i < 9; i++)
        CGContextRestoreGState(c);
    CGContextSetRGBFillColor(c, 0, 0, 1, 1);
    CGContextFillRect(c, CGRectMake(0, 0, 3, 3));
    CGContextMoveToPoint(c, 1, 1);
    CGContextClipToRect(c, CGRectZero);
    CGContextRelease(cell->outer);
    cell->outer = CGContextRetain(c);
    CGImageRelease(CGBitmapContextCreateImage(c));
}

// The code draws into the context that is being painted, changes it, and gives it back.
static void into_outer(struct cell *cell, CGContextRef c)
{
    CGContextRef outer = cell->outer;

    CGContextSetRGBFillColor(outer, 0, 1, 0, 1);
    CGContextFillEllipseInRect(outer, CGRectMake(0, 0, 9, 9));
    CGContextStrokeEllipseInRect(outer, CGRectMake(0, 0, 9, 9));
    CGContextRestoreGState(outer);
    CGContextClipToRect(outer, CGRectZero);
    CGContextBeginPath(outer);
    CGImageRelease(CGBitmapContextCreateImage(outer));
    CGContextRelease(outer);
    fill_all(cell, c);
}

static void code(void)
{
    struct cell cell = {.draw = with_itself}, second = {.draw = with_itself};
    CGContextRef c = context_of(kCGImageAlphaPremultipliedLast);
    const CGRect four = {{0, 0}, {4, 4}};
    CGAffineTransform turn = CGAffineTransformMakeRotation(1);

    cell.other = pattern_of(&cell, four, CGAffineTransformIdentity, 4, 4, 0, true);
    set_pattern(c, cell.other, 1);
    CGContextFillRect(c, CGRectInfinite);
    CHECK(cell.drawn == 1 && is_rgba(c, 4, 4, 255, 0, 0, 255));

    // Two whose cells are painted with each other.
    second.other = cell.other;
    cell.other = pattern_of(&second, four, CGAffineTransformIdentity, 4, 4, 0, true);
    cell.drawn = 0;
    CGContextFillRect(c, CGRectInfinite);
    CHECK(cell.drawn == 1 && second.drawn == 1);
    CGContextSetGrayFillColor(c, 0, 1);
    CGPatternRelease(cell.other);
    CGPatternRelease(second.other);
    CHECK(cell.released == 1 && second.released == 1);

    cell = (struct cell){.draw = disorder};
    cell.other = pattern_of(&cell, four, turn, 5, 5, 0, true);
    set_pattern(c, cell.other, 1);
    CGContextFillRect(c, CGRectInfinite);
    CHECK(cell.drawn > 9);
    set_pattern(cell.outer, cell.other, 1); // the canvas, which is an ordinary context now
    CGContextResetClip(cell.outer);
    CGContextFillRect(cell.outer, CGRectInfinite);
    CGPatternRelease(cell.other);
    CGContextRelease(cell.outer);
    CGContextRelease(c);

    for (int way = 0; way < 4; way++) {
        c = context_of(kCGImageAlphaPremultipliedLast);
        cell = (struct cell){.draw = into_outer, .outer = CGContextRetain(c)};
        cell.other = pattern_of(&cell, four, CGAffineTransformIdentity, 4, 4, 0, true);
        CGContextSaveGState(c);
        set_pattern(c, cell.other, 1);
        CGPatternRelease(cell.other); // the state has the only one left
        if (way == 0)
            CGContextFillRect(c, CGRectMake(12, 12, 8, 8));
        else if (way == 1)
            CGContextFillEllipseInRect(c, CGRectMake(12, 12, 8, 8));
        else if (way == 2)
            CGContextFillRects(c, (CGRect[]){{{12, 12}, {8, 8}}, {{13, 13}, {2, 2}}}, 2);
        else {
            CGContextAddRect(c, CGRectMake(12, 12, 8, 8));
            CGContextDrawPath(c, kCGPathEOFillStroke);
        }
        CHECK(cell.drawn == 1 && cell.released == 1);
        // The shape and the clip are those of the call.
        CHECK(is_rgba(c, 16, 16, 0, 0, 255, 255) && is_rgba(c, 4, 4, 0, 255, 0, 255));
        CGContextRelease(c);
    }
}

// Nothing to paint, and too much.
static void wrong(void)
{
    static const struct {
        CGRect bounds;
        CGAffineTransform matrix;
        double x, y;
    } cases[] = {
        {{{0, 0}, {4, 4}}, {1, 0, 0, 1, 0, 0}, 0, 4},
        {{{0, 0}, {4, 4}}, {1, 0, 0, 1, 0, 0}, NAN, 4},
        {{{0, 0}, {4, 0}}, {1, 0, 0, 1, 0, 0}, 4, 4},
        {{{0, 0}, {4, 4}}, {1, 1, 1, 1, 0, 0}, 4, 4},
        {{{0, 0}, {4, 4}}, {0, 0, 0, 0, 0, 0}, 4, 4},
        {{{0, 0}, {4, 4}}, {1, 0, 0, 1, INFINITY, 0}, 4, 4},
        {{{0, 0}, {1e9, 1e9}}, {1, 1, -1, 1, 0, 0}, 1, 1}, // 10^18 cells on each pixel
    };
    CGContextRef c = context_of(kCGImageAlphaPremultipliedLast);
    struct cell cell = {.draw = fill_all};
    CGColorSpaceRef space = CGColorSpaceCreatePattern(NULL);
    CGPatternRef pattern;
    const CGFloat one = 1;

    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        pattern =
            pattern_of(&cell, cases[i].bounds, cases[i].matrix, cases[i].x, cases[i].y, 0, true);
        set_pattern(c, pattern, 1);
        CGContextFillRect(c, CGRectInfinite);
        CHECK(cell.drawn == 0 && is_rgba(c, 3, 3, 0, 0, 0, 0));
        CGPatternRelease(pattern);
    }
    // A pattern space without a pattern, and a pattern without its space.
    CGContextSetFillColorSpace(c, space);
    CGContextFillRect(c, CGRectInfinite);
    CGContextSetFillColor(c, &one);
    CGContextFillRect(c, CGRectInfinite);
    CHECK(is_rgba(c, 3, 3, 0, 0, 0, 0));
    CGContextSetGrayFillColor(c, 1, 1);
    pattern = pattern_of(&cell, CGRectMake(0, 0, 4, 4), CGAffineTransformIdentity, 4, 4, 0, true);
    CGContextSetFillPattern(c, pattern, &one);
    CGContextFillRect(c, CGRectInfinite);
    CHECK(cell.drawn == 0 && is_rgba(c, 3, 3, 255, 255, 255, 255));
    CGPatternRelease(pattern);
    // Without code for the cell.
    pattern = CGPatternCreate(NULL, CGRectMake(0, 0, 4, 4), CGAffineTransformIdentity, 4, 4, 0,
                              true, &(CGPatternCallbacks){0, NULL, NULL});
    set_pattern(c, pattern, 1);
    CGContextFillRect(c, CGRectInfinite);
    CHECK(is_rgba(c, 3, 3, 255, 255, 255, 255));
    CGPatternRelease(pattern);
    CGColorSpaceRelease(space);

    // Cells far larger than the context, and far smaller than a pixel.
    pattern = pattern_of(&cell, CGRectMake(-1e6, -1e6, 2e6, 2e6), CGAffineTransformIdentity, 2e6,
                         2e6, 0, true);
    set_pattern(c, pattern, 1);
    CGContextFillRect(c, CGRectInfinite);
    CHECK(cell.drawn >= 1 && cell.drawn <= 4 && is_rgba(c, 3, 3, 0, 0, 255, 255));
    CGPatternRelease(pattern);
    CGContextClearRect(c, CGRectInfinite);
    cell.drawn = 0;
    pattern = pattern_of(&cell, CGRectMake(0, 0, 1, 1), CGAffineTransformMakeScale(1e-6, 1e-6), 1,
                         1, 0, true);
    set_pattern(c, pattern, 1);
    CGContextFillRect(c, CGRectInfinite);
    CHECK(cell.drawn == 1 && is_rgba(c, 3, 3, 0, 0, 255, 255));
    CGPatternRelease(pattern);
    CGContextRelease(c);
}

int main(void)
{
    objects();
    repeated();
    shapes();
    stencils();
    gray();
    spacing();
    turned();
    code();
    wrong();
    CHECK(cf_live_objects(CGPatternGetTypeID()) == 0 && cf_live_objects(CGColorGetTypeID()) == 0 &&
          cf_live_objects(CGContextGetTypeID()) == 0 && cf_live_objects(CGImageGetTypeID()) == 0);
    return finish("coregraphics_patterns");
}
