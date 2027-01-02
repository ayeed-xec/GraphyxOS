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

struct ramp {
    unsigned calls, released;
    CGFloat last;
};

static void ramp_evaluate(void *info, const CGFloat *in, CGFloat *out)
{
    struct ramp *ramp = info;

    ramp->calls++;
    ramp->last = in[0];
    out[0] = 2 * in[0];
    out[1] = -in[0];
    out[2] = NAN;
}

static void ramp_release(void *info)
{
    ((struct ramp *)info)->released++;
}

static void functions(void)
{
    static const CGFloat domain[2] = {0.25, 0.75}, range[8] = {0, 1, 0, 1, 0.5, 1, 0, 1};
    const CGFunctionCallbacks calls = {0, ramp_evaluate, ramp_release};
    const CGFunctionCallbacks newer = {1, ramp_evaluate, ramp_release}, empty = {0, NULL, NULL};
    CGColorSpaceRef rgb = CGColorSpaceCreateDeviceRGB(), gray = CGColorSpaceCreateDeviceGray();
    const CGPoint a = {0, 0}, b = {8, 8};
    struct ramp ramp = {0, 0, 0};
    CGFloat out[4] = {9, 9, 9, 9};
    CGFunctionRef function;
    CGShadingRef shading;
    void *volatile none = NULL;

    CHECK(CGFunctionCreate(&ramp, 1, domain, 4, range, none) == NULL);
    CHECK(CGFunctionCreate(&ramp, 1, domain, 4, range, &newer) == NULL);
    CHECK(CGFunctionCreate(&ramp, 1, domain, 4, range, &empty) == NULL);
    CHECK(CGFunctionCreate(&ramp, 0, domain, 4, range, &calls) == NULL);
    CHECK(CGFunctionCreate(&ramp, 1, domain, 0, range, &calls) == NULL);
    CHECK(CGFunctionCreate(&ramp, 1, domain, SIZE_MAX / 2, NULL, &calls) == NULL);
    CHECK(ramp.released == 0);

    function = CGFunctionCreate(&ramp, 1, domain, 4, range, &calls);
    CHECK(function != NULL && CFGetTypeID(function) == CGFunctionGetTypeID());
    function_evaluate(function, 0.5, out);
    CHECK(ramp.last == 0.5 && out[0] == 1 && out[1] == 0 && out[2] == 0.5 && out[3] == 0);
    function_evaluate(function, 7, out);
    CHECK(ramp.last == 0.75 && out[0] == 1);
    function_evaluate(function, NAN, out);
    CHECK(ramp.last == 0.25 && out[0] == 0.5 && ramp.calls == 3);

    CHECK(CGShadingCreateAxial(none, a, b, function, true, true) == NULL);
    CHECK(CGShadingCreateAxial(rgb, a, b, none, true, true) == NULL);
    CHECK(CGShadingCreateAxial(gray, a, b, function, true, true) == NULL); // 4 numbers, not 2
    CHECK(CGShadingCreateAxialWithContentHeadroom(NAN, rgb, a, b, function, 0, 0) == NULL);
    CHECK(CGShadingCreateAxialWithContentHeadroom(0.5f, rgb, a, b, function, 0, 0) == NULL);
    shading = CGShadingCreateRadialWithContentHeadroom(4, rgb, a, 1, b, 2, function, true, false);
    CHECK(shading != NULL && CFGetTypeID(shading) == CGShadingGetTypeID() &&
          CGShadingGetContentHeadroom(shading) == 4 && ramp.calls == 3);
    CHECK(CGShadingRetain(shading) == shading && CFGetRetainCount(shading) == 2);
    CGShadingRelease(shading);

    // The shading keeps the function, and the function its information, until the last is gone.
    CGFunctionRelease(function);
    CHECK(ramp.released == 0);
    CGShadingRelease(shading);
    CHECK(ramp.released == 1);
    CGFunctionRelease(none);
    CGShadingRelease(none);
    CHECK(CGFunctionRetain(none) == NULL && CGShadingRetain(none) == NULL);
    CGColorSpaceRelease(rgb);
    CGColorSpaceRelease(gray);
}

static void gradients(void)
{
    static const CGFloat parts[12] = {1, 0, 0, 1, 0, 1, 0, 1, 0, 0, 1, 0.5};
    static const CGFloat places[3] = {0, 0.25, 1};
    CGColorSpaceRef srgb = CGColorSpaceCreateWithName(kCGColorSpaceSRGB);
    CGColorRef red = CGColorCreateSRGB(1, 0, 0, 0.5), gray;
    const void *items[2] = {red, NULL};
    CFArrayRef array;
    CGGradientRef gradient;
    void *volatile none = NULL;

    CHECK(CGGradientCreateWithColorComponents(none, parts, places, 3) == NULL);
    CHECK(CGGradientCreateWithColorComponents(srgb, none, places, 3) == NULL);
    CHECK(CGGradientCreateWithColorComponents(srgb, parts, places, 0) == NULL);
    CHECK(CGGradientCreateWithColorComponents(srgb, parts, NULL, SIZE_MAX / 40) == NULL);
    CHECK(CGGradientCreateWithContentHeadroom(-1, srgb, parts, places, 3) == NULL);
    CHECK(CGGradientCreateWithColors(srgb, none, places) == NULL);

    gradient = CGGradientCreateWithColorComponents(srgb, parts, places, 3);
    CHECK(gradient != NULL && CFGetTypeID(gradient) == CGGradientGetTypeID());
    CHECK(gradient->count == 3 && gradient->parts == 4 && gradient->space == srgb);
    CHECK(memcmp(gradient->values, places, sizeof(places)) == 0 &&
          memcmp(gradient->values + 3, parts, sizeof(parts)) == 0);
    CHECK(CGGradientRetain(gradient) == gradient && CFGetRetainCount(gradient) == 2);
    CGGradientRelease(gradient);
    CGGradientRelease(gradient);

    gradient = CGGradientCreateWithContentHeadroom(2, srgb, parts, NULL, 3);
    CHECK(gradient->values[0] == 0 && gradient->values[1] == 0.5 && gradient->values[2] == 1 &&
          CGGradientGetContentHeadroom(gradient) == 2);
    CGGradientRelease(gradient);
    // One colour needs a place, and no place is outside 0 to 1.
    CHECK(CGGradientCreateWithColorComponents(srgb, parts, NULL, 1) == NULL);
    gradient = CGGradientCreateWithColorComponents(srgb, parts, places + 1, 1);
    CHECK(gradient->values[0] == 0.25 && gradient->values[1] == 1);
    CGGradientRelease(gradient);
    CHECK(CGGradientCreateWithColorComponents(srgb, parts, (CGFloat[2]){-0.5, 1}, 2) == NULL);
    CHECK(CGGradientCreateWithColorComponents(srgb, parts, (CGFloat[2]){0, 1.5}, 2) == NULL);
    // Colours beyond the space are limited at once.
    gradient = CGGradientCreateWithColorComponents(srgb, (CGFloat[4]){1.5, -1, NAN, 2}, places, 1);
    CHECK(gradient->values[1] == 1 && gradient->values[2] == 0 && gradient->values[3] == 0 &&
          gradient->values[4] == 1);
    CGGradientRelease(gradient);

    // Colours of other spaces are converted; without a space all are.
    gray = CGColorCreateGenericGrayGamma2_2(1, 0.25);
    items[1] = gray;
    array = CFArrayCreate(NULL, items, 2, &kCFTypeArrayCallBacks);
    gradient = CGGradientCreateWithColors(srgb, array, NULL);
    CHECK(gradient->parts == 4 && gradient->values[2] == 1 && gradient->values[3] == 0 &&
          gradient->values[5] == 0.5 && gradient->values[6] > 0.999 &&
          gradient->values[7] > 0.999 && gradient->values[9] == 0.25);
    CGGradientRelease(gradient);
    gradient = CGGradientCreateWithColors(NULL, array, NULL);
    CHECK(gradient->parts == 4 && gradient->values[5] == 0.5);
    CGGradientRelease(gradient);
    CFRelease(array);

    // What is not a colour is refused.
    items[1] = srgb;
    array = CFArrayCreate(NULL, items, 2, &kCFTypeArrayCallBacks);
    CHECK(CGGradientCreateWithColors(srgb, array, NULL) == NULL);
    CFRelease(array);
    CHECK(CGGradientRetain(none) == NULL && CGGradientGetContentHeadroom(none) == 0);
    CGGradientRelease(none);
    CGColorRelease(gray);
    CGColorRelease(red);
    CGColorSpaceRelease(srgb);
}

// The byte of a channel of a picture 64 wide with R, G, B and alpha, row 0 at the top.
static int byte_at(const uint8_t *pixels, int x, int y, int channel)
{
    return pixels[(y * 64 + x) * 4 + channel];
}

struct intruder {
    CGContextRef context;
    CGShadingRef shading;
    size_t calls;
};

// Draws into the context that is being shaded, changes its state and gives both back.
static void intrude(void *info, const CGFloat *in, CGFloat *out)
{
    struct intruder *intruder = info;

    if (intruder->calls++ == 0) {
        CGContextFillRect(intruder->context, CGRectMake(0, 0, 64, 64));
        CGContextClipToRect(intruder->context, CGRectMake(0, 0, 1, 1));
        CGContextSetAlpha(intruder->context, 0);
        CGShadingRelease(intruder->shading);
        CGContextRelease(intruder->context);
    }
    out[0] = in[0];
    out[3] = 1;
}

// A place that is not a number is kept, and the gradient paints nothing.
static void gradient_without_numbers(CGContextRef c, CGColorSpaceRef rgb)
{
    static const CGFloat colors[8] = {1, 0, 0, 1, 0, 0, 1, 1}, places[2] = {0, NAN};
    CGGradientRef gradient = CGGradientCreateWithColorComponents(rgb, colors, places, 2);

    CHECK(gradient != NULL);
    CGContextDrawLinearGradient(c, gradient, CGPointMake(0, 0), CGPointMake(64, 0), 3);
    CGGradientRelease(gradient);
}

static void count_evaluate(void *info, const CGFloat *in, CGFloat *out)
{
    ++*(size_t *)info;
    out[0] = out[1] = out[2] = in[0];
}

// A function may leave the alpha out, which is then 1, and a shading calls it for one drawing and
// not again for a second one of the same length.
static void draw_shading_twice(void)
{
    static uint8_t pixels[64 * 64 * 4];
    const CGFunctionCallbacks calls = {0, count_evaluate, NULL};
    CGColorSpaceRef rgb = CGColorSpaceCreateDeviceRGB();
    CGContextRef c = CGBitmapContextCreate(pixels, 64, 64, 8, 256, rgb,
                                           (uint32_t)kCGImageAlphaPremultipliedLast);
    size_t count = 0;
    CGFunctionRef function = CGFunctionCreate(&count, 1, NULL, 3, NULL, &calls);
    CGShadingRef shading =
        CGShadingCreateAxial(rgb, CGPointMake(0, 0), CGPointMake(64, 0), function, false, false);

    CGContextDrawShading(c, shading);
    CHECK(count == 80 && byte_at(pixels, 63, 5, 3) == 255 && byte_at(pixels, 63, 5, 1) >= 252);
    CGContextDrawShading(c, shading);
    CHECK(count == 80);
    CGContextScaleCTM(c, 2, 2);
    CGContextDrawShading(c, shading);
    CHECK(count == 80 + 144);
    CGShadingRelease(shading);
    CGFunctionRelease(function);
    CGContextRelease(c);
    CGColorSpaceRelease(rgb);
}

static void draw_gradients(void)
{
    static const CGFloat red_blue[8] = {1, 0, 0, 1, 0, 0, 1, 1};
    const CGFunctionCallbacks calls = {0, intrude, NULL};
    CGColorSpaceRef rgb = CGColorSpaceCreateDeviceRGB();
    CGGradientRef gradient = CGGradientCreateWithColorComponents(rgb, red_blue, NULL, 2);
    static uint8_t pixels[64 * 64 * 4], whole[64 * 64 * 4];
    CGContextRef c = CGBitmapContextCreate(pixels, 64, 64, 8, 256, rgb,
                                           (uint32_t)kCGImageAlphaPremultipliedLast);
    struct intruder intruder = {c, NULL, 0};
    void *volatile none = NULL;
    CGFunctionRef function;

    // Across: pixel x has the place (x + 0.5 - 16) / 32, and outside nothing is painted. 32 pixels
    // have 46 colours between the ends, and dithering moves a byte by less than a step.
    CGContextDrawLinearGradient(c, gradient, CGPointMake(16, 0), CGPointMake(48, 0), 0);
    CHECK(byte_at(pixels, 15, 9, 3) == 0 && byte_at(pixels, 48, 9, 3) == 0);
    for (int x = 16; x < 48; x++) {
        double place = (ceil((x + 0.5 - 16) / 32 * 46) - 0.5) / 46;

        CHECK(fabs(byte_at(pixels, x, 9, 0) - 255 * (1 - place)) < 1);
        CHECK(fabs(byte_at(pixels, x, 9, 2) - 255 * place) < 1);
        CHECK(byte_at(pixels, x, 9, 1) == 0 && byte_at(pixels, x, 9, 3) == 255);
    }
    CGContextDrawLinearGradient(c, gradient, CGPointMake(16, 0), CGPointMake(48, 0),
                                kCGGradientDrawsBeforeStartLocation |
                                    kCGGradientDrawsAfterEndLocation);
    CHECK(byte_at(pixels, 0, 0, 0) == 255 && byte_at(pixels, 63, 63, 2) == 255);

    // Up: user space has y up, so that the start is the lowest row.
    CGContextDrawLinearGradient(c, gradient, CGPointMake(0, 0), CGPointMake(0, 64), 0);
    CHECK(byte_at(pixels, 5, 63, 0) >= 252 && byte_at(pixels, 5, 0, 2) >= 252);

    // A picture in parts, each with a clip, is the whole picture.
    CGContextClearRect(c, CGRectMake(0, 0, 64, 64));
    CGContextDrawRadialGradient(c, gradient, CGPointMake(30, 31), 3, CGPointMake(33, 30), 28, 0);
    CHECK(byte_at(pixels, 30, 32, 3) == 0 && byte_at(pixels, 33, 15, 3) == 255);
    memcpy(whole, pixels, sizeof whole);
    CGContextClearRect(c, CGRectMake(0, 0, 64, 64));
    for (int i = 0; i < 64; i += 8) {
        CGContextSaveGState(c);
        CGContextClipToRect(c, CGRectMake(i, 0, 8, 64));
        CGContextDrawRadialGradient(c, gradient, CGPointMake(30, 31), 3, CGPointMake(33, 30), 28,
                                    0);
        CGContextRestoreGState(c);
    }
    CHECK(memcmp(whole, pixels, sizeof whole) == 0);

    // The clip's coverage and the state's alpha count.
    CGContextClearRect(c, CGRectMake(0, 0, 64, 64));
    CGContextSaveGState(c);
    CGContextClipToRect(c, CGRectMake(0.5, 0, 20, 64));
    CGContextSetAlpha(c, 0.5);
    CGContextDrawConicGradient(c, gradient, CGPointMake(32, 32), 0);
    CGContextRestoreGState(c);
    CHECK(byte_at(pixels, 0, 3, 3) == 64 && byte_at(pixels, 5, 3, 3) == 128);
    CHECK(byte_at(pixels, 20, 3, 3) == 64 && byte_at(pixels, 21, 3, 3) == 0);

    // Nothing to paint, and nothing at all.
    memcpy(whole, pixels, sizeof whole);
    CGContextDrawLinearGradient(c, gradient, CGPointMake(70, 1), CGPointMake(70, 1), 0);
    CGContextDrawLinearGradient(c, gradient, CGPointMake(NAN, 1), CGPointMake(1, 1), 3);
    CGContextDrawRadialGradient(c, gradient, CGPointMake(9, 9), 0, CGPointMake(9, 9), 0, 3);
    CGContextDrawLinearGradient(c, none, CGPointMake(0, 0), CGPointMake(64, 0), 3);
    CGContextDrawShading(c, none);
    CGContextDrawLinearGradient(none, gradient, CGPointMake(0, 0), CGPointMake(64, 0), 3);
    CGContextDrawShading(none, none);
    CHECK(memcmp(whole, pixels, sizeof whole) == 0);

    gradient_without_numbers(c, rgb);
    CHECK(memcmp(whole, pixels, sizeof whole) == 0);

    // What the function of a shading does to the context is not undone, and does not matter.
    function = CGFunctionCreate(&intruder, 1, NULL, 4, NULL, &calls);
    intruder.shading =
        CGShadingCreateAxial(rgb, CGPointMake(0, 0), CGPointMake(64, 0), function, false, false);
    CGFunctionRelease(function);
    CGContextDrawShading(c, intruder.shading);
    CHECK(intruder.calls > 1 && byte_at(pixels, 63, 7, 0) >= 252 && byte_at(pixels, 0, 7, 0) <= 3);
    CHECK(byte_at(pixels, 40, 40, 3) == 255);
    CGGradientRelease(gradient);
    CGColorSpaceRelease(rgb);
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
    functions();
    gradients();
    draw_gradients();
    draw_shading_twice();
    // Colour spaces and the constant colours live as long as the process.
    CHECK(cf_live_objects(CGContextGetTypeID()) == 0);
    CHECK(cf_live_objects(CGPathGetTypeID()) == 0);
    CHECK(cf_live_objects(CGImageGetTypeID()) == 0 &&
          cf_live_objects(CGDataProviderGetTypeID()) == 0);
    CHECK(cf_live_objects(CGColorGetTypeID()) == 1); // kCGColorWhite
    CHECK(cf_live_objects(CFDataGetTypeID()) == 0);
    CHECK(cf_live_objects(CGGradientGetTypeID()) == 0 &&
          cf_live_objects(CGShadingGetTypeID()) == 0 &&
          cf_live_objects(CGFunctionGetTypeID()) == 0);
    return finish("coregraphics_api");
}
