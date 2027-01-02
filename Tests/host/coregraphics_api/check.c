// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// What the program of the boot image (Tests/images/userland/coregraphics.c, which this suite runs
// too) does not ask: wrong calls, values that are not numbers, objects that outlive each other,
// several threads at once, and that nothing is left over.

#include <CoreFoundation/CoreFoundation.h>
#include <CoreGraphics/CoreGraphics.h>
#include <math.h>
#include <pthread.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "api/objects.h"
#include "cf_standin.h"
#include "check.h"

static CGContextRef create_context(size_t width, size_t height)
{
    CGColorSpaceRef space = CGColorSpaceCreateDeviceRGB();
    CGContextRef context = CGBitmapContextCreate(NULL, width, height, 8, 0, space,
                                                 (CGBitmapInfo)kCGImageAlphaPremultipliedLast);

    CGColorSpaceRelease(space);
    return context;
}

static uint64_t ink(CGContextRef context)
{
    const uint8_t *bytes = CGBitmapContextGetData(context);
    size_t size = CGBitmapContextGetBytesPerRow(context) * CGBitmapContextGetHeight(context);
    uint64_t sum = 0;

    for (size_t i = 0; i < size; i++)
        sum += bytes[i];
    return sum;
}

// Programs pass NULL after a create that failed. The pointer is volatile so that the compiler
// does not see it.
static void null_arguments(void)
{
    void *volatile none = NULL;
    CGContextRef c = none;
    CGImageRef image = none;
    CGPathRef path = none;

    CGContextSaveGState(c);
    CGContextRestoreGState(c);
    CGContextFillRect(c, CGRectMake(0, 0, 1, 1));
    CGContextAddRect(c, CGRectZero);
    CGContextSetLineWidth(c, 1);
    CGContextSetFillColorWithColor(c, none);
    CGContextClip(c);
    CGContextStrokePath(c);
    CGContextClearRect(c, CGRectInfinite);
    CGContextFlush(c);
    CHECK(CGContextIsPathEmpty(c) && CGRectIsNull(CGContextGetClipBoundingBox(c)));
    CHECK(CGBitmapContextGetData(c) == NULL && CGBitmapContextGetWidth(c) == 0 &&
          CGBitmapContextCreateImage(c) == NULL);
    CHECK(CGImageGetWidth(image) == 0 && CGImageGetDataProvider(image) == NULL &&
          CGImageCreateCopy(image) == NULL);
    CHECK(CGPathIsEmpty(path) && CGPathCreateCopy(path) == NULL &&
          CGRectIsNull(CGPathGetBoundingBox(path)));
    CHECK(CGColorSpaceGetNumberOfComponents(none) == 0 &&
          CGColorSpaceGetModel(none) == kCGColorSpaceModelUnknown &&
          CGColorCreate(none, none) == NULL);
    CGPathRelease(path);
    CGImageRelease(image);
    CGContextRelease(c);
    CGDataProviderRelease(none);
    CGDataConsumerRelease(none);
    CGColorSpaceRelease(none);
}

// An immutable path stays as it is, whoever calls a builder on it.
static void immutable_path(void)
{
    CGPathRef rect = CGPathCreateWithRect(CGRectMake(0, 0, 4, 4), NULL);
    CGPathRef copy = CGPathCreateCopy(rect);

    CGPathAddLineToPoint((CGMutablePathRef)rect, NULL, 100, 100);
    CHECK(CGPathEqualToPath(rect, copy) && CGRectGetMaxX(CGPathGetBoundingBox(rect)) == 4);
    CGPathRelease(copy);
    CGPathRelease(rect);
}

// Nothing that is not a number may be drawn, move what follows it, or end the process.
static void not_numbers(void)
{
    static const double odd[] = {NAN, INFINITY, -INFINITY, 1e308, -1e308, 5e-324};
    CGContextRef c = create_context(16, 16);
    uint64_t before;

    CGContextSetRGBFillColor(c, 1, 1, 1, 1);
    CGContextSaveGState(c);
    for (size_t i = 0; i < 3; i++) {
        CGContextFillRect(c, CGRectMake(odd[i], 0, 4, 4));
        CGContextFillRect(c, CGRectMake(0, 0, NAN, 4));
        CGContextMoveToPoint(c, 1, 1);
        CGContextAddLineToPoint(c, odd[i], 9);
        CGContextAddLineToPoint(c, 9, 9);
        CGContextFillPath(c);
    }
    CHECK(ink(c) == 0);
    for (size_t i = 0; i < sizeof(odd) / sizeof(odd[0]); i++) {
        CGContextSaveGState(c);
        CGContextSetLineWidth(c, odd[i]);
        CGContextSetMiterLimit(c, odd[i]);
        CGContextSetLineDash(c, odd[i], &odd[i], 1);
        CGContextScaleCTM(c, odd[i], 1);
        CGContextAddArc(c, odd[i], 2, odd[i], 0, odd[i], 0);
        CGContextAddCurveToPoint(c, odd[i], 0, 0, odd[i], 5, 5);
        CGContextStrokePath(c);
        CGContextClipToRect(c, CGRectMake(odd[i], odd[i], odd[i], odd[i]));
        CGContextAddEllipseInRect(c, CGRectMake(0, odd[i], 4, 4));
        CGContextReplacePathWithStrokedPath(c);
        CGContextClip(c);
        (void)CGContextGetClipBoundingBox(c);
        CGContextRestoreGState(c);
    }
    CGContextRestoreGState(c);
    CGContextClearRect(c, CGRectInfinite);
    before = ink(c);
    CGContextFillRect(c, CGRectMake(0, 0, 1, 1));
    CHECK(before == 0 && ink(c) == 4 * 255);
    CGContextSetRGBFillColor(c, NAN, 2, -1, 1);
    CGContextFillRect(c, CGRectMake(0, 15, 1, 1));
    CHECK(memcmp(CGBitmapContextGetData(c), (uint8_t[]){0, 255, 0, 255}, 4) == 0);
    CGContextRelease(c);
}

static void deep_states(void)
{
    CGContextRef c = create_context(4, 4);

    for (int i = 0; i < 10000; i++) {
        CGContextSaveGState(c);
        CGContextTranslateCTM(c, 1, 0);
    }
    for (int i = 0; i < 5000; i++)
        CGContextRestoreGState(c);
    CHECK(CGContextGetCTM(c).tx == 5000);
    CGContextRelease(c); // with 5000 states still saved
}

// Objects in an order that a program may release them in.
static void lifetimes(void)
{
    CGContextRef c = create_context(8, 8);
    CGColorRef color = CGColorCreateSRGB(0, 1, 0, 1);
    CGImageRef first, second;
    CFDataRef data;

    CGContextSetFillColorWithColor(c, color);
    CGColorRelease(color);
    CGContextFillRect(c, CGRectMake(0, 0, 8, 8));
    first = CGBitmapContextCreateImage(c);
    second = CGBitmapContextCreateImage(c);
    CGContextClearRect(c, CGRectMake(0, 0, 8, 8));
    CGContextRelease(c);
    data = CGDataProviderCopyData(CGImageGetDataProvider(first));
    CGImageRelease(first);
    CHECK(CFDataGetBytePtr(data)[1] == 255);
    CFRelease(data);
    data = CGDataProviderCopyData(CGImageGetDataProvider(second));
    CGImageRelease(second);
    CHECK(CFDataGetBytePtr(data)[1] == 255 && CFDataGetBytePtr(data)[3] == 255);
    CFRelease(data);
}

static int given_back;

static void give_back(void *info, void *data)
{
    (void)info;
    free(data);
    given_back++;
}

static void caller_memory(void)
{
    CGColorSpaceRef gray = CGColorSpaceCreateDeviceGray();
    void *bytes = calloc(1, 64);
    CGContextRef c = CGBitmapContextCreateWithData(
        bytes, 8, 8, 8, 8, gray, (CGBitmapInfo)kCGImageAlphaNone, give_back, NULL);

    CGContextRetain(c);
    CGContextRelease(c);
    CHECK(given_back == 0);
    CGContextRelease(c);
    CHECK(given_back == 1);
    CGColorSpaceRelease(gray);
}

// First use of every type and shared object from several threads, one context each, one path for
// all.
// A crop of a crop of a crop, and so on, is as good as the first.
static void many_crops(void)
{
    enum { ROWS = 100000 };
    CGColorSpaceRef gray = CGColorSpaceCreateDeviceGray();
    uint8_t *bytes = malloc(2 * ROWS);
    CGDataProviderRef provider, part, inner;
    CGImageRef image;
    CFDataRef data;
    struct provider_bytes got;

    CHECK(bytes != NULL);
    for (size_t i = 0; i < 2 * ROWS; i++)
        bytes[i] = (uint8_t)(i * 7 + i / 256);
    provider = CGDataProviderCreateWithData(NULL, bytes, 2 * ROWS, NULL);
    image = CGImageCreate(2, ROWS, 8, 8, 2, gray, (CGBitmapInfo)kCGImageAlphaNone, provider, NULL,
                          false, kCGRenderingIntentDefault);
    for (size_t left = ROWS - 1; left > 0; left--) {
        CGImageRef less = CGImageCreateWithImageInRect(image, CGRectMake(0, 1, 2, (CGFloat)left));

        CGImageRelease(image);
        image = less;
    }
    CHECK(CGImageGetHeight(image) == 1);
    data = CGDataProviderCopyData(CGImageGetDataProvider(image));
    CHECK(CFDataGetLength(data) == 2 &&
          memcmp(CFDataGetBytePtr(data), bytes + 2 * (ROWS - 1), 2) == 0);
    CFRelease(data);
    CGImageRelease(image);

    // A part never gives what lies behind the part it was made of.
    part = provider_create_part(provider, 10, 20);
    inner = provider_create_part(part, 15, 20);
    CHECK(provider_bytes_get(inner, &got) && got.size == 5 && got.bytes == bytes + 25);
    provider_bytes_release(inner, &got);
    CGDataProviderRelease(inner);
    inner = provider_create_part(part, SIZE_MAX, 20);
    CHECK(provider_bytes_get(inner, &got) && got.size == 0);
    provider_bytes_release(inner, &got);
    CGDataProviderRelease(part);
    CGDataProviderRelease(inner);
    CGDataProviderRelease(provider);
    CGColorSpaceRelease(gray);
    free(bytes);
}

static void *draw_in_thread(void *argument)
{
    CGPathRef shared = argument;
    uint64_t sum = 0;

    for (int i = 0; i < 50; i++) {
        CGColorSpaceRef p3 = CGColorSpaceCreateWithName(kCGColorSpaceDisplayP3);
        CGColorRef white = CGColorCreateCopyByMatchingToColorSpace(
            p3, kCGRenderingIntentDefault, CGColorGetConstantColor(kCGColorWhite), NULL);
        CGContextRef c = create_context(32, 32);

        CGContextSetFillColorWithColor(c, white);
        CGContextAddPath(c, shared);
        CGContextFillPath(c);
        sum += ink(c) + (CGPathGetPathBoundingBox(shared).size.width == 20);
        CGContextRelease(c);
        CGColorRelease(white);
        CGColorSpaceRelease(p3);
    }
    return (void *)(uintptr_t)sum;
}

static void threads(void)
{
    CGPathRef circle = CGPathCreateWithEllipseInRect(CGRectMake(5, 5, 20, 20), NULL);
    pthread_t thread[6];
    void *result[6];

    for (int i = 0; i < 6; i++)
        pthread_create(&thread[i], NULL, draw_in_thread, (void *)circle);
    for (int i = 0; i < 6; i++)
        pthread_join(thread[i], &result[i]);
    for (int i = 1; i < 6; i++)
        CHECK(result[i] == result[0]);
    CHECK((uintptr_t)result[0] % 1000000 != 0);
    CGPathRelease(circle);
}

int main(void)
{
    threads(); // first, so that the threads race for the first use
    null_arguments();
    immutable_path();
    not_numbers();
    deep_states();
    lifetimes();
    caller_memory();
    many_crops();
    // Colour spaces and the constant colours live as long as the process.
    CHECK(cf_live_objects(CGContextGetTypeID()) == 0);
    CHECK(cf_live_objects(CGPathGetTypeID()) == 0);
    CHECK(cf_live_objects(CGImageGetTypeID()) == 0 &&
          cf_live_objects(CGDataProviderGetTypeID()) == 0);
    CHECK(cf_live_objects(CGColorGetTypeID()) == 1); // kCGColorWhite
    CHECK(cf_live_objects(CFDataGetTypeID()) == 0);
    return finish("coregraphics_api");
}
