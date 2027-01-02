// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// Random calls with random and extreme numbers on a context and a path. Nothing may go wrong with
// memory, no call may take long, and no pixel outside the bitmap may change.

#include <CoreFoundation/CoreFoundation.h>
#include <CoreGraphics/CoreGraphics.h>
#include <math.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

struct input {
    const uint8_t *bytes;
    size_t size;
};

static uint8_t next_byte(struct input *in)
{
    if (in->size == 0)
        return 0;
    in->size--;
    return *in->bytes++;
}

static double next_number(struct input *in)
{
    static const double special[] = {0,     -0.0,   NAN,    INFINITY, -INFINITY,
                                     1e308, -1e308, 1e-308, 1e9,      -1e9};
    uint8_t kind = next_byte(in), value = next_byte(in);

    if (kind < 16)
        return special[value % 10];
    return (kind - 128) + value / 256.0;
}

static CGRect next_rect(struct input *in)
{
    double x = next_number(in), y = next_number(in);
    double width = next_number(in), height = next_number(in);

    return CGRectMake(x, y, width, height);
}

static void count_element(void *info, const CGPathElement *element)
{
    (void)element;
    ++*(size_t *)info;
}

static size_t current_elements(CGContextRef context)
{
    CGPathRef path = CGContextCopyPath(context);
    size_t count = 0;

    CGPathApply(path, &count, count_element);
    CGPathRelease(path);
    return count;
}

// The code of a cell: two shapes, and sometimes one in the context that is painted, with this very
// pattern.
static void draw_cell(void *outer, CGContextRef c)
{
    static unsigned calls;

    CGContextSetRGBFillColor(c, 1, 0.5, 0, 0.5);
    CGContextFillRect(c, CGRectMake(1, 1, 3, 2));
    CGContextFillEllipseInRect(c, CGRectInset(CGContextGetClipBoundingBox(c), 1, 1));
    if (++calls % 64 == 0) {
        CGContextFillRect(outer, CGRectMake(0, 0, 5, 5));
        CGContextRestoreGState(outer);
    }
}

// The longest path, in elements, that an outline is made of.
enum { MAX_OUTLINED = 1000 };

enum { WIDTH = 40, HEIGHT = 30, ROW = WIDTH * 4 + 8, GUARD = 64 };

int LLVMFuzzerTestOneInput(const uint8_t *bytes, size_t size);

int LLVMFuzzerTestOneInput(const uint8_t *bytes, size_t size)
{
    struct input in = {bytes, size};
    static uint8_t memory[GUARD + ROW * HEIGHT + GUARD];
    CGColorSpaceRef space = CGColorSpaceCreateDeviceRGB();
    CGMutablePathRef path = CGPathCreateMutable();
    CGContextRef c;

    memset(memory, 0xA5, sizeof(memory));
    c = CGBitmapContextCreate(memory + GUARD, WIDTH, HEIGHT, 8, ROW, space,
                              (CGBitmapInfo)kCGImageAlphaPremultipliedFirst);
    for (int calls = 0; in.size > 0 && calls < 200; calls++) {
        double a = 0, b = 0, d = 0, e = 0;
        CGImageRef image;

        switch (next_byte(&in) % 36) {
        case 0:
            CGContextSaveGState(c);
            break;
        case 1:
            CGContextRestoreGState(c);
            break;
        case 2:
            a = next_number(&in);
            CGContextTranslateCTM(c, a, next_number(&in));
            break;
        case 3:
            a = next_number(&in);
            CGContextScaleCTM(c, a, next_number(&in));
            break;
        case 4:
            CGContextRotateCTM(c, next_number(&in));
            break;
        case 5:
            a = next_number(&in);
            CGContextMoveToPoint(c, a, next_number(&in));
            break;
        case 6:
            a = next_number(&in);
            CGContextAddLineToPoint(c, a, next_number(&in));
            break;
        case 7:
            a = next_number(&in), b = next_number(&in), d = next_number(&in), e = next_number(&in);
            CGContextAddCurveToPoint(c, a, b, d, e, b, a);
            break;
        case 8:
            a = next_number(&in), b = next_number(&in), d = next_number(&in);
            CGContextAddQuadCurveToPoint(c, a, b, d, next_number(&in));
            break;
        case 9:
            a = next_number(&in), b = next_number(&in), d = next_number(&in), e = next_number(&in);
            CGContextAddArc(c, a, b, d, e, next_number(&in), next_byte(&in) & 1);
            break;
        case 10:
            a = next_number(&in), b = next_number(&in), d = next_number(&in), e = next_number(&in);
            CGContextAddArcToPoint(c, a, b, d, e, next_number(&in));
            break;
        case 11:
            CGContextClosePath(c);
            break;
        case 12:
            CGContextAddRect(c, next_rect(&in));
            break;
        case 13:
            CGContextAddEllipseInRect(c, next_rect(&in));
            break;
        case 14:
            CGContextDrawPath(c, (CGPathDrawingMode)(next_byte(&in) % 5));
            break;
        case 15:
            CGContextClip(c);
            break;
        case 16:
            CGContextEOClip(c);
            break;
        case 17:
            CGContextClipToRect(c, next_rect(&in));
            break;
        case 18:
            CGContextFillRect(c, next_rect(&in));
            break;
        case 19:
            CGContextStrokeRect(c, next_rect(&in));
            break;
        case 20:
            CGContextClearRect(c, next_rect(&in));
            break;
        case 21:
            CGContextSetLineWidth(c, next_number(&in));
            break;
        case 22:
            a = next_number(&in);
            CGContextSetLineDash(c, a, (CGFloat[]){fabs(next_number(&in)), fabs(next_number(&in))},
                                 2);
            break;
        case 23:
            CGContextSetLineCap(c, (CGLineCap)(next_byte(&in) % 3));
            CGContextSetLineJoin(c, (CGLineJoin)(next_byte(&in) % 3));
            CGContextSetMiterLimit(c, next_number(&in));
            break;
        case 24:
            CGContextSetBlendMode(c, next_byte(&in) & 1 ? kCGBlendModeCopy : kCGBlendModeNormal);
            CGContextSetAlpha(c, next_number(&in));
            break;
        case 25:
            a = next_number(&in), b = next_number(&in), d = next_number(&in);
            CGContextSetRGBFillColor(c, a, b, d, next_number(&in));
            break;
        case 26:
            CGContextSetShouldAntialias(c, next_byte(&in) & 1);
            break;
        case 27:
            // An outline of an outline has several times the elements, as the caller asked for:
            // twenty in a row need more memory than there is, without anything being wrong. So do
            // the million dashes of a very long line, once they are kept and not only drawn;
            // Tests/host/coregraphics_path has a fuzzer for dashes.
            if (current_elements(c) <= MAX_OUTLINED) {
                CGContextSetLineDash(c, 0, NULL, 0);
                CGContextReplacePathWithStrokedPath(c);
            }
            break;
        case 28:
            a = next_number(&in), b = next_number(&in);
            CGPathAddRoundedRect(path, NULL, next_rect(&in), a, b);
            CGContextAddPath(c, path);
            break;
        case 29:
            image = CGBitmapContextCreateImage(c);
            CGImageRelease(CGImageCreateWithImageInRect(image, next_rect(&in)));
            CGImageRelease(image);
            break;
        case 30:
            a = next_number(&in);
            (void)CGContextPathContainsPoint(c, CGPointMake(a, next_number(&in)),
                                             kCGPathEOFillStroke);
            (void)CGContextGetPathBoundingBox(c);
            break;
        case 31: {
            CGRect rects[3] = {next_rect(&in), next_rect(&in), next_rect(&in)};

            if (next_byte(&in) & 1)
                CGContextClipToRects(c, rects, 3);
            else
                CGContextFillRects(c, rects, 3);
            break;
        }
        case 32:
        case 33: {
            CGFloat values[15];
            CGGradientRef gradient;

            for (int i = 0; i < 15; i++)
                values[i] = next_number(&in);
            gradient = CGGradientCreateWithColorComponents(space, values, values + 12, 3);
            a = next_number(&in), b = next_number(&in);
            d = next_number(&in), e = next_number(&in);
            switch (next_byte(&in) % 3) {
            case 0:
                CGContextDrawLinearGradient(c, gradient, CGPointMake(a, b), CGPointMake(d, e),
                                            next_byte(&in) & 3);
                break;
            case 1:
                CGContextDrawRadialGradient(c, gradient, CGPointMake(a, b), values[12],
                                            CGPointMake(d, e), values[13], next_byte(&in) & 3);
                break;
            default:
                CGContextDrawConicGradient(c, gradient, CGPointMake(a, b), d);
                break;
            }
            CGGradientRelease(gradient);
            break;
        }
        case 34: {
            CGAffineTransform m = CGAffineTransformIdentity;
            CGFloat values[4];
            CGRect bounds = next_rect(&in);
            uint8_t kind = next_byte(&in);
            CGColorSpaceRef patterns = CGColorSpaceCreatePattern(kind & 1 ? space : NULL);
            CGPatternRef pattern;

            if (kind & 2)
                m = CGAffineTransformMake(next_number(&in), next_number(&in), next_number(&in),
                                          next_number(&in), next_number(&in), next_number(&in));
            a = next_number(&in), b = next_number(&in);
            for (int i = 0; i < 4; i++)
                values[i] = next_number(&in);
            pattern = CGPatternCreate(c, bounds, m, a, b, (CGPatternTiling)(kind >> 2 & 3),
                                      !(kind & 1), &(CGPatternCallbacks){0, draw_cell, NULL});
            CGContextSetFillColorSpace(c, patterns);
            CGContextSetFillPattern(c, pattern, values);
            CGContextSetStrokeColorSpace(c, patterns);
            CGContextSetStrokePattern(c, pattern, values);
            CGPatternRelease(pattern);
            CGColorSpaceRelease(patterns);
            break;
        }
        case 35:
            a = next_number(&in);
            CGContextSetPatternPhase(c, CGSizeMake(a, next_number(&in)));
            break;
        }
    }
    CGContextRelease(c);
    CGPathRelease(path);
    CGColorSpaceRelease(space);
    for (size_t i = 0; i < GUARD; i++)
        if (memory[i] != 0xA5 || memory[sizeof(memory) - 1 - i] != 0xA5)
            abort();
    for (size_t y = 0; y < HEIGHT; y++)
        for (size_t x = WIDTH * 4; x < ROW; x++)
            if (memory[GUARD + y * ROW + x] != 0xA5)
                abort();
    return 0;
}

#ifdef FUZZ_STANDALONE
int main(void)
{
    uint32_t state = 1;

    for (int run = 0; run < 3000; run++) {
        uint8_t bytes[512];

        for (size_t i = 0; i < sizeof(bytes); i++) {
            state = state * 1664525u + 1013904223u;
            bytes[i] = (uint8_t)(state >> 24);
        }
        LLVMFuzzerTestOneInput(bytes, sizeof(bytes));
    }
    return 0;
}
#endif
