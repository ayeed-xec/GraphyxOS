/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * CoreGraphics as a program uses it, through its public functions: geometry, colours, paths,
 * data providers, images, and drawing into bitmaps. Tests/host/coregraphics_api runs this file
 * too, under sanitizers and with a stand-in for CoreFoundation; here it runs with the real one.
 *
 * The expected values follow from the documentation ("claim n" is of Docs/spec/CoreGraphics.md)
 * or from what Tests/probes/coregraphics measured on macOS 26.3.
 */

#include <CoreFoundation/CoreFoundation.h>
#include <CoreGraphics/CoreGraphics.h>
#include <CoreGraphics/private/CGRasterPrivate.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "check.h"

static const CGBitmapInfo window_format =
    (CGBitmapInfo)kCGImageAlphaPremultipliedFirst | (CGBitmapInfo)kCGBitmapByteOrder32Little;

static int near(CGFloat a, CGFloat b)
{
    return fabs(a - b) < 1e-9;
}

static int rect_is(CGRect rect, CGFloat x, CGFloat y, CGFloat width, CGFloat height)
{
    return near(rect.origin.x, x) && near(rect.origin.y, y) && near(rect.size.width, width) &&
           near(rect.size.height, height);
}

/* ---- geometry ---- */

static void geometry(void)
{
    CGRect backwards = CGRectMake(30, 40, -20, -10), slice, rest, read;
    CGRect outer = CGRectMake(0, 0, 10, 10);
    CFDictionaryRef dictionary, no_dictionary = NULL;

    /* Claims 17 and 18: the standard form. */
    CHECK(rect_is(CGRectStandardize(backwards), 10, 30, 20, 10));
    CHECK(CGRectGetMinX(backwards) == 10 && CGRectGetMidX(backwards) == 20 &&
          CGRectGetMaxX(backwards) == 30);
    CHECK(CGRectGetMinY(backwards) == 30 && CGRectGetMidY(backwards) == 35 &&
          CGRectGetMaxY(backwards) == 40);
    CHECK(CGRectGetWidth(backwards) == 20 && CGRectGetHeight(backwards) == 10);
    /* 19 */
    CHECK(CGRectIsNull(CGRectNull) && CGRectIsEmpty(CGRectNull));
    CHECK(!CGRectIsNull(CGRectZero) && CGRectIsEmpty(CGRectZero) && !CGRectIsEmpty(outer));
    CHECK(CGRectIsInfinite(CGRectInfinite) && !CGRectIsInfinite(outer));
    /* 20 */
    CHECK(rect_is(CGRectIntersection(outer, CGRectMake(5, 6, 10, 10)), 5, 6, 5, 4));
    CHECK(CGRectIsNull(CGRectIntersection(outer, CGRectMake(20, 0, 5, 5))));
    CHECK(rect_is(CGRectUnion(outer, CGRectMake(20, -5, 5, 5)), 0, -5, 25, 15));
    CHECK(CGRectEqualToRect(CGRectUnion(CGRectNull, outer), outer) &&
          CGRectEqualToRect(CGRectUnion(outer, CGRectNull), outer));
    CHECK(CGRectIntersectsRect(outer, CGRectMake(9, 9, 5, 5)) &&
          !CGRectIntersectsRect(outer, CGRectMake(11, 0, 5, 5)));
    /* 21 */
    CHECK(CGRectContainsPoint(outer, CGPointMake(0, 0)) &&
          !CGRectContainsPoint(outer, CGPointMake(10, 5)) &&
          !CGRectContainsPoint(outer, CGPointMake(5, 10)));
    CHECK(CGRectContainsRect(outer, outer) && CGRectContainsRect(outer, CGRectMake(1, 1, 9, 9)) &&
          !CGRectContainsRect(outer, CGRectMake(1, 1, 10, 9)));
    /* 22 */
    CHECK(rect_is(CGRectIntegral(CGRectMake(-0.5, 1.25, 2, 2)), -1, 1, 3, 3));
    /* 23 */
    CHECK(rect_is(CGRectInset(outer, 2, -1), 2, -1, 6, 12));
    CHECK(CGRectIsNull(CGRectInset(outer, 6, 0)) && CGRectIsNull(CGRectInset(CGRectNull, -1, -1)));
    CHECK(rect_is(CGRectOffset(outer, 3, -4), 3, -4, 10, 10) &&
          CGRectIsNull(CGRectOffset(CGRectNull, 1, 1)));
    /* 24 */
    CGRectDivide(outer, &slice, &rest, 3, CGRectMinXEdge);
    CHECK(rect_is(slice, 0, 0, 3, 10) && rect_is(rest, 3, 0, 7, 10));
    CGRectDivide(outer, &slice, &rest, 3, CGRectMaxYEdge);
    CHECK(rect_is(slice, 0, 7, 10, 3) && rect_is(rest, 0, 0, 10, 7));
    /* 25 */
    dictionary = CGRectCreateDictionaryRepresentation(CGRectMake(1.5, -2, 3, 4.25));
    CHECK(dictionary != NULL && CFDictionaryGetCount(dictionary) == 4);
    CHECK(CFDictionaryContainsKey(dictionary, CFSTR("X")) &&
          CFDictionaryContainsKey(dictionary, CFSTR("Height")));
    CHECK(CGRectMakeWithDictionaryRepresentation(dictionary, &read) &&
          rect_is(read, 1.5, -2, 3, 4.25));
    CHECK(!CGRectMakeWithDictionaryRepresentation(no_dictionary, &read));
    CFRelease(dictionary);
    dictionary = CGPointCreateDictionaryRepresentation(CGPointMake(7, 8));
    /* X and Y are stored before Width turns out to be missing. */
    CHECK(!CGRectMakeWithDictionaryRepresentation(dictionary, &read) &&
          rect_is(read, 7, 8, 3, 4.25));
    CHECK(CGPointMakeWithDictionaryRepresentation(dictionary, &read.origin) && read.origin.x == 7 &&
          read.origin.y == 8);
    CFRelease(dictionary);
}

static int transform_near(CGAffineTransform a, CGAffineTransform b)
{
    return near(a.a, b.a) && near(a.b, b.b) && near(a.c, b.c) && near(a.d, b.d) &&
           near(a.tx, b.tx) && near(a.ty, b.ty);
}

static void transforms(void)
{
    CGAffineTransform move = CGAffineTransformMakeTranslation(10, 20);
    CGAffineTransform scale = CGAffineTransformMakeScale(2, 3);
    CGAffineTransform mixed = CGAffineTransformMake(2, 1, -1, 3, 5, -7), flat;
    CGPoint point = CGPointMake(1, 1);

    /* Claims 27 and 28: the first operand, and a new operation, are applied first. */
    point = CGPointApplyAffineTransform(CGPointMake(1, 1), CGAffineTransformConcat(move, scale));
    CHECK(point.x == 22 && point.y == 63);
    point = CGPointApplyAffineTransform(CGPointMake(1, 1), CGAffineTransformScale(move, 2, 3));
    CHECK(point.x == 12 && point.y == 23);
    point =
        CGPointApplyAffineTransform(CGPointMake(1, 1), CGAffineTransformTranslate(scale, 10, 20));
    CHECK(point.x == 22 && point.y == 63);
    /* 29 */
    point = CGPointApplyAffineTransform(CGPointMake(1, 0), CGAffineTransformMakeRotation(M_PI_2));
    CHECK(near(point.x, 0) && near(point.y, 1));
    CHECK(transform_near(CGAffineTransformRotate(move, 0.5),
                         CGAffineTransformConcat(CGAffineTransformMakeRotation(0.5), move)));
    /* 30 */
    CHECK(transform_near(CGAffineTransformConcat(mixed, CGAffineTransformInvert(mixed)),
                         CGAffineTransformIdentity));
    flat = CGAffineTransformMake(1, 2, 2, 4, 3, 3);
    CHECK(CGAffineTransformEqualToTransform(CGAffineTransformInvert(flat), flat));
    CHECK(CGAffineTransformIsIdentity(CGAffineTransformIdentity) &&
          !CGAffineTransformIsIdentity(move));
    /* 31: a quarter turn of a 4 by 2 rectangle. */
    CHECK(rect_is(CGRectApplyAffineTransform(CGRectMake(1, 1, 4, 2),
                                             CGAffineTransformMake(0, 1, -1, 0, 0, 0)),
                  -3, 1, 2, 4));
    CHECK(CGSizeEqualToSize(CGSizeApplyAffineTransform(CGSizeMake(1, 2), move), CGSizeMake(1, 2)));
    /* 32 */
    CHECK(transform_near(CGAffineTransformMakeWithComponents(CGAffineTransformDecompose(mixed)),
                         mixed));
}

/* ---- colours ---- */

static void colors(void)
{
    CGColorSpaceRef srgb = CGColorSpaceCreateWithName(kCGColorSpaceSRGB);
    CGColorSpaceRef again = CGColorSpaceCreateWithName(kCGColorSpaceSRGB);
    CGColorSpaceRef gray = CGColorSpaceCreateDeviceGray(), cmyk = CGColorSpaceCreateDeviceCMYK();
    CGColorSpaceRef linear = CGColorSpaceCreateLinearized(srgb);
    CGColorSpaceRef extended = CGColorSpaceCreateExtendedLinearized(srgb);
    CGColorRef red = CGColorCreateSRGB(1, 0, 0, 0.5), same, other, half, converted;

    CHECK(srgb != NULL && CFGetTypeID(srgb) == CGColorSpaceGetTypeID() && CFEqual(srgb, again));
    CHECK(CGColorSpaceGetModel(srgb) == kCGColorSpaceModelRGB &&
          CGColorSpaceGetNumberOfComponents(srgb) == 3);
    CHECK(CGColorSpaceGetModel(gray) == kCGColorSpaceModelMonochrome &&
          CGColorSpaceGetNumberOfComponents(gray) == 1);
    CHECK(CGColorSpaceGetModel(cmyk) == kCGColorSpaceModelCMYK &&
          CGColorSpaceGetNumberOfComponents(cmyk) == 4);
    CHECK(CFEqual(CGColorSpaceGetName(srgb), kCGColorSpaceSRGB) &&
          CFEqual(CGColorSpaceGetName(linear), kCGColorSpaceLinearSRGB) &&
          CFEqual(CGColorSpaceGetName(extended), kCGColorSpaceExtendedLinearSRGB));
    CHECK(CGColorSpaceUsesExtendedRange(extended) && !CGColorSpaceUsesExtendedRange(srgb));
    CHECK(CGColorSpaceCreateWithName(CFSTR("no such space")) == NULL);

    CHECK(CFGetTypeID(red) == CGColorGetTypeID() && CGColorGetNumberOfComponents(red) == 4);
    CHECK(CGColorGetComponents(red)[0] == 1 && CGColorGetAlpha(red) == 0.5 &&
          CGColorGetColorSpace(red) == srgb);
    same = CGColorCreateSRGB(1, 0, 0, 0.5);
    other = CGColorCreateCopyWithAlpha(red, 1);
    CHECK(CGColorEqualToColor(red, same) && CFHash(red) == CFHash(same));
    CHECK(!CGColorEqualToColor(red, other) && CGColorGetAlpha(other) == 1);
    CHECK(!CGColorEqualToColor(red, NULL) && CGColorEqualToColor(NULL, NULL));
    /* IEC 61966-2-1: 0.5 encoded is 0.21404114 linear; the result has single precision. */
    half = CGColorCreateSRGB(0.5, 0, 1, 0.25);
    converted =
        CGColorCreateCopyByMatchingToColorSpace(linear, kCGRenderingIntentDefault, half, NULL);
    CHECK(fabs(CGColorGetComponents(converted)[0] - 0.21404114048) < 1e-8 &&
          near(CGColorGetComponents(converted)[1], 0) &&
          near(CGColorGetComponents(converted)[2], 1) && CGColorGetAlpha(converted) == 0.25);
    /* 47 */
    CHECK(CGColorGetAlpha(CGColorGetConstantColor(kCGColorClear)) == 0 &&
          CGColorGetComponents(CGColorGetConstantColor(kCGColorWhite))[0] == 1 &&
          CGColorGetComponents(CGColorGetConstantColor(kCGColorBlack))[0] == 0);
    /* 15 */
    CGColorRelease(NULL);
    CHECK(CGColorRetain(NULL) == NULL && CGColorSpaceRetain(NULL) == NULL);

    CGColorRelease(red);
    CGColorRelease(same);
    CGColorRelease(other);
    CGColorRelease(half);
    CGColorRelease(converted);
    CGColorSpaceRelease(srgb);
    CGColorSpaceRelease(again);
    CGColorSpaceRelease(gray);
    CGColorSpaceRelease(cmyk);
    CGColorSpaceRelease(linear);
    CGColorSpaceRelease(extended);
}

/* ---- paths ---- */

struct tally {
    int of_type[5];
    CGPoint last;
};

static void count_element(void *info, const CGPathElement *element)
{
    static const int points[] = {1, 1, 2, 3, 0};
    struct tally *tally = info;

    tally->of_type[element->type]++;
    if (points[element->type] > 0)
        tally->last = element->points[points[element->type] - 1];
}

static void paths(void)
{
    CGMutablePathRef path = CGPathCreateMutable();
    CGAffineTransform twice = CGAffineTransformMakeScale(2, 2);
    CGPathRef copy, rect, circle, stroked, dashed, flat;
    struct tally tally = {{0}, {0, 0}};
    CGRect box;

    CHECK(CFGetTypeID(path) == CGPathGetTypeID() && CGPathIsEmpty(path));
    CHECK(CGRectIsNull(CGPathGetBoundingBox(path)) && CGRectIsNull(CGPathGetPathBoundingBox(path)));
    CGPathMoveToPoint(path, NULL, 0, 0);
    CGPathAddLineToPoint(path, &twice, 5, 0); /* 34: the transform is for this point */
    CGPathAddQuadCurveToPoint(path, NULL, 10, 10, 0, 10);
    CGPathCloseSubpath(path);
    CGPathApply(path, &tally, count_element);
    CHECK(tally.of_type[kCGPathElementMoveToPoint] == 1 &&
          tally.of_type[kCGPathElementAddLineToPoint] == 1 &&
          tally.of_type[kCGPathElementAddQuadCurveToPoint] == 1 &&
          tally.of_type[kCGPathElementAddCurveToPoint] == 0 &&
          tally.of_type[kCGPathElementCloseSubpath] == 1);
    CHECK(tally.last.x == 0 && tally.last.y == 10);
    /* 35: the curve reaches neither x = 10 again nor its control point. */
    CHECK(rect_is(CGPathGetBoundingBox(path), 0, 0, 10, 10));
    copy = CGPathCreateCopy(path);
    CHECK(CGPathEqualToPath(path, copy) && CFEqual(path, copy) && CFHash(path) == CFHash(copy));
    CGPathAddLineToPoint(path, NULL, 50, 50);
    CHECK(!CGPathEqualToPath(path, copy) && rect_is(CGPathGetBoundingBox(copy), 0, 0, 10, 10));
    CHECK(CGPathGetCurrentPoint(path).x == 50);

    rect = CGPathCreateWithRect(CGRectMake(1, 2, 3, 4), NULL);
    CHECK(CGPathIsRect(rect, &box) && rect_is(box, 1, 2, 3, 4) && !CGPathIsRect(copy, &box));
    CHECK(CGPathContainsPoint(rect, NULL, CGPointMake(2, 3), false) &&
          !CGPathContainsPoint(rect, NULL, CGPointMake(0, 3), false));
    circle = CGPathCreateWithEllipseInRect(CGRectMake(-1, -1, 2, 2), NULL);
    CHECK(rect_is(CGPathGetPathBoundingBox(circle), -1, -1, 2, 2));
    CHECK(CGPathContainsPoint(circle, NULL, CGPointMake(0.7, 0.7), false) &&
          !CGPathContainsPoint(circle, NULL, CGPointMake(0.72, 0.72), false));
    /* 38: a square inside a square, both the same way round. */
    CGMutablePathRef nested = CGPathCreateMutable();
    CGPathAddRect(nested, NULL, CGRectMake(0, 0, 10, 10));
    CGPathAddRect(nested, NULL, CGRectMake(3, 3, 4, 4));
    CHECK(CGPathContainsPoint(nested, NULL, CGPointMake(5, 5), false) &&
          !CGPathContainsPoint(nested, NULL, CGPointMake(5, 5), true));
    /* 39: a line 10 long, 4 wide, with square caps is 14 by 4. */
    CGMutablePathRef line = CGPathCreateMutable();
    CGPathMoveToPoint(line, NULL, 0, 0);
    CGPathAddLineToPoint(line, NULL, 10, 0);
    stroked = CGPathCreateCopyByStrokingPath(line, NULL, 4, kCGLineCapSquare, kCGLineJoinMiter, 10);
    CHECK(rect_is(CGPathGetPathBoundingBox(stroked), -2, -2, 14, 4));
    dashed = CGPathCreateCopyByDashingPath(line, NULL, 0, (CGFloat[]){3, 2}, 2);
    memset(&tally, 0, sizeof(tally));
    CGPathApply(dashed, &tally, count_element);
    CHECK(tally.of_type[kCGPathElementMoveToPoint] == 2 && near(tally.last.x, 8));
    flat = CGPathCreateCopyByFlattening(circle, 0.01);
    memset(&tally, 0, sizeof(tally));
    CGPathApply(flat, &tally, count_element);
    CHECK(tally.of_type[kCGPathElementAddCurveToPoint] == 0 &&
          tally.of_type[kCGPathElementAddLineToPoint] > 12);
#if __BLOCKS__
    __block int elements = 0;
    CGPathApplyWithBlock(rect, ^(const CGPathElement *element) {
      elements += element->type != kCGPathElementAddCurveToPoint;
    });
    CHECK(elements == 5 || elements == 6);
#endif
    CFRelease(flat);
    CFRelease(dashed);
    CFRelease(stroked);
    CFRelease(line);
    CFRelease(nested);
    CFRelease(circle);
    CFRelease(rect);
    CFRelease(copy);
    CFRelease(path);
}

/* ---- data and images ---- */

static int released;

static void count_release(void *info, const void *data, size_t size)
{
    (void)info;
    (void)data;
    released += (int)size;
}

static size_t give_bytes(void *info, void *buffer, size_t count)
{
    size_t *left = info, n = count < *left ? count : *left;

    memset(buffer, 0x5A, n);
    *left -= n;
    return n;
}

static off_t skip_bytes(void *info, off_t count)
{
    (void)info;
    return count;
}

static void rewind_bytes(void *info)
{
    *(size_t *)info = 40000;
}

static void images(void)
{
    static const UInt8 pixels[12] = {0, 1, 2, 3, 10, 11, 12, 13, 20, 21, 22, 23};
    CGDataProviderSequentialCallbacks callbacks = {
        .version = 0, .getBytes = give_bytes, .skipForward = skip_bytes, .rewind = rewind_bytes};
    size_t left = 0;
    CGDataProviderRef provider = CGDataProviderCreateWithData(NULL, pixels, 12, count_release);
    CGDataProviderRef stream = CGDataProviderCreateSequential(&left, &callbacks);
    CGColorSpaceRef gray = CGColorSpaceCreateDeviceGray();
    CGImageRef image, part, masked, mask;
    CFMutableDataRef sink = CFDataCreateMutable(NULL, 0);
    CGDataConsumerRef consumer = CGDataConsumerCreateWithCFData(sink);
    CFDataRef data;

    data = CGDataProviderCopyData(stream);
    CHECK(CFDataGetLength(data) == 40000 && CFDataGetBytePtr(data)[39999] == 0x5A);
    CFRelease(data);
    CHECK(CFGetTypeID(consumer) == CGDataConsumerGetTypeID() && CFGetRetainCount(sink) == 2);
    CFRelease(consumer);
    CHECK(CFGetRetainCount(sink) == 1);
    CFRelease(sink);

    image = CGImageCreate(4, 3, 8, 8, 4, gray, (CGBitmapInfo)kCGImageAlphaNone, provider, NULL,
                          false, kCGRenderingIntentDefault);
    CHECK(CGImageGetWidth(image) == 4 && CGImageGetHeight(image) == 3 &&
          CGImageGetBitsPerPixel(image) == 8 && CGImageGetBytesPerRow(image) == 4 &&
          CGImageGetAlphaInfo(image) == kCGImageAlphaNone && !CGImageIsMask(image));
    CHECK(CGImageCreate(4, 3, 8, 8, 3, gray, (CGBitmapInfo)kCGImageAlphaNone, provider, NULL, false,
                        kCGRenderingIntentDefault) == NULL); /* rows too short */
    /* 74: made integral and cut to the image. */
    part = CGImageCreateWithImageInRect(image, CGRectMake(1.5, 1, 20, 20));
    CHECK(CGImageGetWidth(part) == 3 && CGImageGetHeight(part) == 2);
    data = CGDataProviderCopyData(CGImageGetDataProvider(part));
    CHECK(CFDataGetLength(data) == 7 && CFDataGetBytePtr(data)[0] == 11 &&
          CFDataGetBytePtr(data)[CGImageGetBytesPerRow(part) + 2] == 23);
    CFRelease(data);
    CHECK(CGImageCreateWithImageInRect(image, CGRectMake(10, 0, 5, 5)) == NULL);
    mask = CGImageMaskCreate(4, 3, 8, 8, 4, provider, NULL, false);
    CHECK(CGImageIsMask(mask) && CGImageGetColorSpace(mask) == NULL);
    masked = CGImageCreateWithMask(image, mask);
    CHECK(masked != NULL && CGImageCreateWithMask(masked, mask) == NULL);

    CGDataProviderRelease(provider);
    CFRelease(part);
    CFRelease(masked);
    CFRelease(mask);
    CHECK(released == 0); /* the image still has the provider */
    CFRelease(image);
    CHECK(released == 12);
    CFRelease(stream);
    CFRelease(gray);
}

/* ---- drawing ---- */

static CGContextRef create_window(void *data, size_t width, size_t height)
{
    CGColorSpaceRef space = CGColorSpaceCreateWithName(kCGColorSpaceSRGB);
    CGContextRef context = CGBitmapContextCreate(
        data, width, height, 8, data != NULL ? width * 4 : 0, space, window_format);

    CGColorSpaceRelease(space);
    return context;
}

/* A pixel as 0xAARRGGBB; x and y count from the lower left, as in user space. */
static uint32_t pixel(CGContextRef context, size_t x, size_t y)
{
    const uint8_t *bytes = CGBitmapContextGetData(context);
    uint32_t value;

    memcpy(&value,
           bytes +
               (CGBitmapContextGetHeight(context) - 1 - y) *
                   CGBitmapContextGetBytesPerRow(context) +
               x * 4,
           4);
    return value;
}

static void contexts(void)
{
    uint32_t memory[8 * 4];
    CGContextRef context;
    CGColorSpaceRef gray = CGColorSpaceCreateDeviceGray();
    CGImageRef before;
    CFDataRef data;

    memset(memory, 0, sizeof(memory));
    context = create_window(memory, 8, 4);
    CHECK(CFGetTypeID(context) == CGContextGetTypeID() &&
          CGBitmapContextGetData(context) == memory);
    CHECK(CGBitmapContextGetWidth(context) == 8 && CGBitmapContextGetBitsPerPixel(context) == 32 &&
          CGBitmapContextGetBitmapInfo(context) == window_format);
    /* 51: the first row in memory is the top; the format is the window server's. */
    CGContextSetRGBFillColor(context, 1, 0.2, 0, 1);
    CGContextFillRect(context, CGRectMake(0, 3, 1, 1));
    CHECK(memory[0] == 0xFFFF3300 && memory[1] == 0 && memory[8] == 0);
    /* Half a pixel in each direction covers a quarter, 63.75 of 255, which is cut off. */
    CGContextSetRGBFillColor(context, 0, 0, 0, 1);
    CGContextFillRect(context, CGRectMake(2.5, 1.5, 1, 1));
    CHECK(pixel(context, 2, 1) == 0x3F000000 && pixel(context, 3, 2) == 0x3F000000 &&
          pixel(context, 4, 1) == 0);
    /* Without anti-aliasing every pixel that the shape touches is painted. */
    CGContextSetShouldAntialias(context, false);
    CGContextFillRect(context, CGRectMake(5.25, 0.25, 1, 1));
    CHECK(pixel(context, 5, 0) == 0xFF000000 && pixel(context, 6, 1) == 0xFF000000 &&
          pixel(context, 4, 0) == 0 && pixel(context, 7, 0) == 0 && pixel(context, 5, 2) == 0);
    /* 63 */
    CGContextClearRect(context, CGRectInfinite);
    CHECK(memory[0] == 0 && pixel(context, 5, 0) == 0);
    CFRelease(context);

    /* 54: the image keeps what was there, for memory of both kinds. */
    for (int own = 0; own < 2; own++) {
        context = create_window(own ? NULL : memory, 8, 4);
        CGContextSetRGBFillColor(context, 1, 1, 1, 1);
        CGContextFillRect(context, CGRectMake(0, 0, 8, 4));
        before = CGBitmapContextCreateImage(context);
        CGContextSetRGBFillColor(context, 0, 0, 0, 1);
        CGContextFillRect(context, CGRectMake(0, 0, 8, 4));
        data = CGDataProviderCopyData(CGImageGetDataProvider(before));
        CHECK(CFDataGetBytePtr(data)[0] == 0xFF && pixel(context, 0, 3) == 0xFF000000);
        CHECK(CGImageGetWidth(before) == 8 &&
              CGImageGetBytesPerRow(before) == CGBitmapContextGetBytesPerRow(context));
        CFRelease(data);
        CFRelease(context);
        CFRelease(before);
    }

    /* Grey, and alpha alone. */
    context = CGBitmapContextCreate(NULL, 4, 1, 8, 4, gray, (CGBitmapInfo)kCGImageAlphaNone);
    CGContextSetGrayFillColor(context, 0.5, 1);
    CGContextFillRect(context, CGRectMake(0, 0, 1, 1));
    CGContextSetGrayFillColor(context, 1, 0.5);
    CGContextFillRect(context, CGRectMake(1, 0, 1, 1));
    CHECK(memcmp(CGBitmapContextGetData(context), (uint8_t[]){128, 128, 0, 0}, 4) == 0);
    CFRelease(context);
    context = CGBitmapContextCreate(NULL, 4, 1, 8, 4, NULL, (CGBitmapInfo)kCGImageAlphaOnly);
    CGContextSetGrayFillColor(context, 0.5, 0.25);
    CGContextFillRect(context, CGRectMake(0, 0, 2, 1));
    CHECK(memcmp(CGBitmapContextGetData(context), (uint8_t[]){64, 64, 0, 0}, 4) == 0);
    CFRelease(context);
    /* 52: no context has alpha that is not premultiplied. */
    CHECK(CGBitmapContextCreate(NULL, 4, 1, 8, 0, NULL, (CGBitmapInfo)kCGImageAlphaNone) == NULL);
    CGColorSpaceRef rgb = CGColorSpaceCreateDeviceRGB();
    CHECK(CGBitmapContextCreate(NULL, 4, 1, 8, 0, rgb, (CGBitmapInfo)kCGImageAlphaLast) == NULL);
    CHECK(CGBitmapContextCreate(NULL, 4, 1, 8, 15, rgb,
                                (CGBitmapInfo)kCGImageAlphaPremultipliedLast) == NULL);
    CFRelease(rgb);
    CFRelease(gray);
}

static void states(void)
{
    CGContextRef c = create_window(NULL, 20, 20);
    CGPathRef path;

    /* 28 and 55: device space counts from the top of the 20 rows. */
    CGContextTranslateCTM(c, 2, 3);
    CGContextSaveGState(c);
    CGContextScaleCTM(c, 2, 2);
    CGContextSetRGBFillColor(c, 1, 0, 0, 1);
    CHECK(CGPointEqualToPoint(CGContextConvertPointToDeviceSpace(c, CGPointMake(1, 1)),
                              CGPointMake(4, 15)) &&
          CGPointEqualToPoint(CGContextConvertPointToUserSpace(c, CGPointMake(4, 15)),
                              CGPointMake(1, 1)));
    CGContextFillRect(c, CGRectMake(0, 0, 1, 1));
    CGContextRestoreGState(c);
    CGContextFillRect(c, CGRectMake(2, 0, 1, 1));
    CHECK(pixel(c, 3, 4) == 0xFFFF0000 && pixel(c, 4, 3) == 0xFF000000 && pixel(c, 5, 3) == 0);
    CGContextRestoreGState(c); /* nothing saved: no effect */
    CHECK(CGContextGetCTM(c).tx == 2);

    /* 56 and 59: the path is not in the state and does not move with the matrix. */
    CGContextBeginPath(c);
    CGContextMoveToPoint(c, 0, 0);
    CGContextSaveGState(c);
    CGContextTranslateCTM(c, 5, 5);
    CGContextAddLineToPoint(c, 1, 1);
    CGContextRestoreGState(c);
    CHECK(CGPointEqualToPoint(CGContextGetPathCurrentPoint(c), CGPointMake(6, 6)) &&
          rect_is(CGContextGetPathBoundingBox(c), 0, 0, 6, 6));
    path = CGContextCopyPath(c);
    CHECK(path != NULL && CGPathGetCurrentPoint(path).x == 6);
    CFRelease(path);
    /* 57 */
    CGContextStrokePath(c);
    CHECK(CGContextIsPathEmpty(c) && CGContextCopyPath(c) == NULL);
    CGContextRelease(c);
}

static void strokes(void)
{
    CGContextRef c = create_window(NULL, 20, 20);

    /* 64: 2 wide about y = 5, butt caps. */
    CGContextSetLineWidth(c, 2);
    CGContextMoveToPoint(c, 2, 5);
    CGContextAddLineToPoint(c, 8, 5);
    CGContextStrokePath(c);
    CHECK(pixel(c, 2, 4) == 0xFF000000 && pixel(c, 7, 5) == 0xFF000000 && pixel(c, 1, 5) == 0 &&
          pixel(c, 8, 5) == 0 && pixel(c, 5, 3) == 0 && pixel(c, 5, 6) == 0);
    /* Dashes of 2 and 1 from the pattern's second unit on. */
    CGContextSetLineDash(c, 1, (CGFloat[]){2, 1}, 2);
    CGContextMoveToPoint(c, 2, 11);
    CGContextAddLineToPoint(c, 8, 11);
    CGContextStrokePath(c);
    CHECK(pixel(c, 2, 11) != 0 && pixel(c, 3, 11) == 0 && pixel(c, 4, 11) != 0 &&
          pixel(c, 5, 11) != 0 && pixel(c, 6, 11) == 0 && pixel(c, 7, 11) != 0);
    CGContextSetLineDash(c, 0, NULL, 0);
    /* The frame of a rectangle: its corner is filled by the join, its middle is not painted. */
    CGContextStrokeRect(c, CGRectMake(12, 12, 6, 6));
    CHECK(pixel(c, 11, 11) == 0xFF000000 && pixel(c, 18, 18) == 0xFF000000 &&
          pixel(c, 15, 15) == 0);
    /* A crossing is painted once. */
    CGContextClearRect(c, CGRectMake(0, 0, 20, 20));
    CGContextSetRGBStrokeColor(c, 0, 0, 0, 0.5);
    CGContextMoveToPoint(c, 0, 5);
    CGContextAddLineToPoint(c, 10, 5);
    CGContextMoveToPoint(c, 5, 0);
    CGContextAddLineToPoint(c, 5, 10);
    CGContextStrokePath(c);
    CHECK(pixel(c, 5, 5) == 0x80000000 && pixel(c, 1, 5) == 0x80000000);
    CHECK(CGContextPathContainsPoint(c, CGPointMake(0, 0), kCGPathStroke) == false);
    CGContextAddRect(c, CGRectMake(5, 5, 5, 5));
    CHECK(CGContextPathContainsPoint(c, CGPointMake(4.5, 7), kCGPathFillStroke) &&
          !CGContextPathContainsPoint(c, CGPointMake(4.5, 7), kCGPathFill));
    CGContextRelease(c);
}

static void clips(void)
{
    CGContextRef c = create_window(NULL, 20, 20);

    /* 66 and 67 */
    CHECK(rect_is(CGContextGetClipBoundingBox(c), 0, 0, 20, 20));
    CGContextSaveGState(c);
    CGContextClipToRect(c, CGRectMake(2, 2, 10, 10));
    CGContextClipToRect(c, CGRectMake(5, 0, 10, 10));
    CHECK(rect_is(CGContextGetClipBoundingBox(c), 5, 2, 7, 8));
    CGContextFillRect(c, CGRectInfinite);
    CHECK(pixel(c, 5, 2) == 0xFF000000 && pixel(c, 11, 9) == 0xFF000000 && pixel(c, 4, 5) == 0 &&
          pixel(c, 12, 5) == 0 && pixel(c, 8, 10) == 0);
    CGContextRestoreGState(c);
    CHECK(rect_is(CGContextGetClipBoundingBox(c), 0, 0, 20, 20));
    /* A ring, by the even-odd rule. */
    CGContextClearRect(c, CGRectInfinite);
    CGContextSaveGState(c);
    CGContextAddRect(c, CGRectMake(0, 0, 20, 20));
    CGContextAddRect(c, CGRectMake(5, 5, 10, 10));
    CGContextEOClip(c);
    CGContextFillRect(c, CGRectMake(0, 0, 20, 20));
    CHECK(pixel(c, 2, 2) == 0xFF000000 && pixel(c, 10, 10) == 0);
    CGContextResetClip(c);
    CGContextFillRect(c, CGRectMake(10, 10, 1, 1));
    CHECK(pixel(c, 10, 10) == 0xFF000000);
    CGContextRestoreGState(c);
    /* An empty clip lets nothing through. */
    CGContextSaveGState(c);
    CGContextClearRect(c, CGRectInfinite);
    CGContextClipToRect(c, CGRectMake(1, 1, 2, 2));
    CGContextClipToRect(c, CGRectMake(5, 5, 2, 2));
    CGContextFillRect(c, CGRectInfinite);
    CHECK(pixel(c, 10, 10) == 0 && CGRectIsNull(CGContextGetClipBoundingBox(c)));
    CGContextRestoreGState(c);
    CGContextRelease(c);
}

static void add_length(void *info, const CGRasterSpan *span)
{
    double *area = info;

    for (int32_t i = 0; i < span->length; i++)
        *area += (span->mask != NULL ? span->mask[i] : span->coverage) / 255.0;
}

static void shared_rasteriser(void)
{
    CGRasterRef raster = CGRasterCreate();
    CGPathRef circle = CGPathCreateWithEllipseInRect(CGRectMake(5, 5, 50, 50), NULL);
    CGRasterStroke pen = {
        .width = 2, .cap = kCGLineCapButt, .join = kCGLineJoinMiter, .miterLimit = 10};
    CGRasterBox box = {0, 0, 60, 60};
    double area = 0;

    CHECK(CGRasterFillPath(raster, circle, NULL, false, box, true, add_length, &area));
    CHECK(fabs(area - M_PI * 625) < 3);
    area = 0;
    CHECK(CGRasterStrokePath(raster, circle, NULL, &pen, box, true, add_length, &area));
    CHECK(fabs(area - M_PI * 100) < 3);
    CFRelease(circle);
    CGRasterDestroy(raster);
}

/* Of every byte of the context, which it releases. */
static uint32_t checksum(CGContextRef c)
{
    const uint8_t *bytes = CGBitmapContextGetData(c);
    size_t row = CGBitmapContextGetBytesPerRow(c), width = CGBitmapContextGetWidth(c) * 4;
    uint32_t sum = 2166136261u;

    for (size_t y = 0; y < CGBitmapContextGetHeight(c); y++)
        for (size_t x = 0; x < width; x++)
            sum = (sum ^ bytes[y * row + x]) * 16777619u;
    CGContextRelease(c);
    return sum;
}

/* Small pictures of one kind of operation each: they show where a change of the large one is. */

static uint32_t fills(void)
{
    CGContextRef c = create_window(NULL, 64, 64);

    CGContextFillRect(c, CGRectMake(1.25, 2.5, 20.5, 9.75));
    CGContextFillEllipseInRect(c, CGRectMake(24, 3, 36.5, 25));
    for (int i = 0; i < 5; i++) { /* a star, which crosses itself */
        static const CGFloat star[5][2] = {{30, 34}, {40, 62}, {16, 45}, {45, 44}, {20, 62}};
        if (i == 0)
            CGContextMoveToPoint(c, star[i][0], star[i][1]);
        else
            CGContextAddLineToPoint(c, star[i][0], star[i][1]);
    }
    CGContextFillPath(c);
    return checksum(c);
}

static void add_curve(CGContextRef c)
{
    CGContextMoveToPoint(c, 6, 8);
    CGContextAddLineToPoint(c, 50, 12);
    CGContextAddLineToPoint(c, 14, 30);
    CGContextAddCurveToPoint(c, 20, 60, 50, 60, 56, 30);
}

static uint32_t wide_strokes(void)
{
    CGContextRef c = create_window(NULL, 64, 64);

    CGContextSetLineWidth(c, 5);
    CGContextSetLineJoin(c, kCGLineJoinRound);
    CGContextSetLineCap(c, kCGLineCapSquare);
    add_curve(c);
    CGContextStrokePath(c);
    return checksum(c);
}

static uint32_t thin_strokes(void)
{
    CGContextRef c = create_window(NULL, 64, 64);

    add_curve(c);
    CGContextStrokePath(c);
    CGContextSetLineWidth(c, 0.5);
    CGContextStrokeRect(c, CGRectMake(2, 2, 60, 60));
    return checksum(c);
}

static uint32_t dashes(void)
{
    CGContextRef c = create_window(NULL, 64, 64);

    CGContextSetLineWidth(c, 3);
    CGContextSetLineDash(c, 2, (CGFloat[]){7, 3}, 2);
    add_curve(c);
    CGContextClosePath(c);
    CGContextStrokePath(c);
    return checksum(c);
}

/* On pixel sides, so that only colours and blending count. */
static uint32_t blends(void)
{
    CGContextRef c = create_window(NULL, 64, 64);

    for (int i = 0; i < 16; i++) {
        CGContextSetRGBFillColor(c, i / 15.0, 1 - i / 15.0, 0.3, (i + 1) / 16.0);
        CGContextFillRect(c, CGRectMake(i * 3, i * 2, 20, 30));
    }
    CGContextSetBlendMode(c, kCGBlendModeCopy);
    CGContextFillRect(c, CGRectMake(30, 50, 20, 10));
    CGContextClearRect(c, CGRectMake(20, 20, 8, 8));
    return checksum(c);
}

static void draw_cell(void *info, CGContextRef c)
{
    ++*(int *)info;
    CGContextSetRGBFillColor(c, 0.9, 0.3, 0.2, 1);
    CGContextFillEllipseInRect(c, CGRectMake(0.5, 0.5, 6, 5));
    CGContextSetRGBFillColor(c, 0.2, 0.3, 0.8, 0.6);
    CGContextFillRect(c, CGRectMake(4, 3, 4, 4));
}

/* Cells on whole pixels, cells that are moved and lie on each other, and a turned stencil. */
static uint32_t patterns(void)
{
    static const CGPatternCallbacks callbacks = {0, draw_cell, NULL};
    static const CGAffineTransform places[3] = {
        {1, 0, 0, 1, 0, 0}, {1.3, 0, 0, 1.3, 2, 1}, {0.8, 0.6, -0.6, 0.8, 0, 0}};
    CGContextRef c = create_window(NULL, 64, 64);
    CGColorSpaceRef rgb = CGColorSpaceCreateDeviceRGB();
    int calls = 0;

    for (int i = 0; i < 3; i++) {
        CGColorSpaceRef space = CGColorSpaceCreatePattern(i == 2 ? rgb : NULL);
        CGPatternRef pattern =
            CGPatternCreate(&calls, CGRectMake(0, 0, 8, 7), places[i], i == 1 ? 7 : 8, 7,
                            (CGPatternTiling)i, i != 2, &callbacks);

        CGContextSetFillColorSpace(c, space);
        CGContextSetFillPattern(c, pattern,
                                i == 2 ? (CGFloat[]){0.1, 0.5, 0.2, 0.7} : (CGFloat[]){1});
        CGContextFillEllipseInRect(c, CGRectMake(i * 10 + 1, i * 12 + 1, 40, 36));
        CGPatternRelease(pattern);
        CGColorSpaceRelease(space);
    }
    CGColorSpaceRelease(rgb);
    CHECK(calls > 3);
    return checksum(c);
}

/*
 * A picture with every kind of operation in it. Its checksum has no source but this code: it is
 * there to be the same on both architectures, with and without SIMD, and from one change to the
 * next. Everything in it is checked on its own above or in Tests/host/coregraphics_*.
 */
static uint32_t picture(void)
{
    CGContextRef c = create_window(NULL, 200, 150);

    CGContextSetRGBFillColor(c, 0.9, 0.95, 1, 1);
    CGContextFillRect(c, CGRectInfinite);
    CGContextSaveGState(c);
    CGPathRef round = CGPathCreateWithRoundedRect(CGRectMake(10.5, 10.25, 160, 120), 18, 18, NULL);
    CGContextAddPath(c, round);
    CGContextClip(c);
    /* A rotation by 0.1, written out: the last digit of sin() is the math library's affair. */
    CGContextConcatCTM(c, CGAffineTransformMake(0.99500416527802577, 0.099833416646828155,
                                                -0.099833416646828155, 0.99500416527802577, 0, 0));
    for (int i = 0; i < 12; i++) {
        CGContextSetRGBFillColor(c, i / 12.0, 1 - i / 12.0, 0.5, 0.6);
        CGContextFillEllipseInRect(c, CGRectMake(i * 15, i * 7, 60, 40));
    }
    CGContextRestoreGState(c);
    CGContextAddPath(c, round);
    CGPathRelease(round);
    CGContextSetLineWidth(c, 2.5);
    CGContextSetLineDash(c, 3, (CGFloat[]){9, 4, 2, 4}, 4);
    CGContextSetLineCap(c, kCGLineCapRound);
    CGContextSetRGBStrokeColor(c, 0.1, 0.1, 0.4, 0.8);
    CGContextStrokePath(c);
    CGContextSetLineDash(c, 0, NULL, 0);
    CGContextMoveToPoint(c, 20, 20);
    CGContextAddCurveToPoint(c, 220, 30, -40, 130, 180, 140);
    CGContextSetBlendMode(c, kCGBlendModeCopy);
    CGContextStrokePath(c);
    CGContextClearRect(c, CGRectMake(150.5, 100.5, 20, 20));
    return checksum(c);
}

static void pictures(void)
{
    static const struct {
        const char *name;
        uint32_t (*draw)(void);
        uint32_t want;
    } all[] = {
        {"fills", fills, 0x7a1f65b9},
        {"wide strokes", wide_strokes, 0xbb4d3149},
        {"thin strokes", thin_strokes, 0xc3e39780},
        {"dashes", dashes, 0x5bddafb5},
        {"blends", blends, 0xe3b61575},
        {"patterns", patterns, 0xdc9e14bb},
        {"everything", picture, 0x5f4f737a},
    };

    for (size_t i = 0; i < sizeof all / sizeof all[0]; i++) {
        uint32_t sum = all[i].draw();
        CHECK(sum == all[i].want);
        if (sum != all[i].want)
            printf("coregraphics: the checksum of %s is 0x%08x\n", all[i].name, (unsigned)sum);
    }
}

int main(void)
{
    geometry();
    transforms();
    colors();
    paths();
    images();
    contexts();
    states();
    strokes();
    clips();
    shared_rasteriser();
    pictures();
    return finish("coregraphics");
}
