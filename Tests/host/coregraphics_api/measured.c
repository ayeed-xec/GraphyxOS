// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// The rules that were measured on macOS 26.3 and that the documentation does not give. Every
// expected value is from a line of Tests/probes/coregraphics/{geometry,types,data,bitmap,gstate,
// image}, whose check is named above it.

#include <CoreFoundation/CoreFoundation.h>
#include <CoreGraphics/CoreGraphics.h>
#include <math.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "check.h"

static const CGBitmapInfo rgba = (CGBitmapInfo)kCGImageAlphaPremultipliedLast;

static bool number_is(CGFloat got, CGFloat want)
{
    return isnan(want) ? isnan(got) : got == want;
}

static bool rect_is(CGRect rect, CGFloat x, CGFloat y, CGFloat width, CGFloat height)
{
    return number_is(rect.origin.x, x) && number_is(rect.origin.y, y) &&
           number_is(rect.size.width, width) && number_is(rect.size.height, height);
}

static void rects(void)
{
    const CGRect ordinary = CGRectMake(10, 20, 30, 40), inner = CGRectMake(15, 25, 5, 5);
    const CGRect touching = CGRectMake(40, 20, 10, 40), odd = CGRectMake(NAN, 20, 30, 40);
    const CGRect line = CGRectMake(20, 30, 0, 10), point = CGRectMake(20, 30, 0, 0);
    CGRect slice, rest;

    // rect-is, rect-standardize and rect-integral: null whatever its size, which stays as it is
    // only in the last one
    CHECK(CGRectIsNull(CGRectMake(INFINITY, INFINITY, 10, 10)) &&
          rect_is(CGRectStandardize(CGRectMake(INFINITY, INFINITY, 10, 10)), INFINITY, INFINITY, 0,
                  0) &&
          rect_is(CGRectIntegral(CGRectMake(INFINITY, INFINITY, 10, 10)), INFINITY, INFINITY, 10,
                  10));
    // rect-union
    CHECK(rect_is(CGRectUnion(CGRectMake(40, 60, -30, -40), CGRectNull), 40, 60, -30, -40));
    // rect-intersection
    CHECK(rect_is(CGRectIntersection(ordinary, touching), 40, 20, 0, 40));
    CHECK(CGRectIsNull(CGRectIntersection(inner, touching)));
    // rect-intersects
    CHECK(!CGRectIntersectsRect(ordinary, touching) && CGRectIntersectsRect(ordinary, line) &&
          CGRectIntersectsRect(ordinary, point) && CGRectIntersectsRect(line, line) &&
          CGRectIntersectsRect(point, point));
    CHECK(CGRectIntersectsRect(ordinary, odd) && CGRectIntersectsRect(odd, odd) &&
          !CGRectIntersectsRect(odd, CGRectMake(1.25, -2.75, 3.5, 4.125)) &&
          !CGRectIntersectsRect(CGRectInfinite, CGRectNull));
    // rect-divide
    CGRectDivide(ordinary, &slice, &rest, NAN, CGRectMinXEdge);
    CHECK(rect_is(slice, 10, 20, NAN, 40) && rect_is(rest, NAN, 20, NAN, 40));
    CGRectDivide(ordinary, &slice, &rest, INFINITY, CGRectMinYEdge);
    CHECK(rect_is(slice, 10, 20, 30, 40) && rect_is(rest, 10, 60, 30, 0));
}

// dictionary
static void dictionaries(void)
{
    const void *keys[] = {CFSTR("X"), CFSTR("Y")};
    const void *strings[] = {CFSTR("3"), CFSTR("3")};
    const double x = 1.5;
    CFNumberRef number = CFNumberCreate(NULL, kCFNumberDoubleType, &x);
    const void *numbers[] = {number};
    CFDictionaryRef only_x = CFDictionaryCreate(
        NULL, keys, numbers, 1, &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks);
    CFDictionaryRef text = CFDictionaryCreate(
        NULL, keys, strings, 2, &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks);
    CGPoint point = {7, 7};
    CGSize size = {7, 7};
    CGRect rect = {{7, 7}, {7, 7}};

    CHECK(!CGPointMakeWithDictionaryRepresentation(only_x, &point) && point.x == 1.5 &&
          point.y == 7);
    CHECK(!CGSizeMakeWithDictionaryRepresentation(only_x, &size) && size.width == 7 &&
          size.height == 7);
    CHECK(!CGRectMakeWithDictionaryRepresentation(only_x, &rect) && rect_is(rect, 1.5, 7, 7, 7));
    // macOS aborts here; this is ours.
    point = CGPointMake(7, 7);
    CHECK(!CGPointMakeWithDictionaryRepresentation(text, &point) && point.x == 7 && point.y == 7);
    CFRelease(text);
    CFRelease(only_x);
    CFRelease(number);
}

static bool transform_is(CGAffineTransform t, CGFloat a, CGFloat b, CGFloat c, CGFloat d,
                         CGFloat tx, CGFloat ty)
{
    return number_is(t.a, a) && number_is(t.b, b) && number_is(t.c, c) && number_is(t.d, d) &&
           number_is(t.tx, tx) && number_is(t.ty, ty);
}

// The last bits are those of the Mac with the same processor: arm64 multiplies and adds with one
// rounding, x86_64 with two.
static void transforms(void)
{
    const CGAffineTransform fractional = {0.1, 0.2, 0.3, 0.7, 1.1, 1.3};
    const CGAffineTransform general = {2, 3, 5, 7, 11, 13}, flat = {1, 2, 2, 4, 5, 6};
    const CGRect rect = CGRectMake(1.25, -2.75, 3.5, 4.125);
    const CGRect huge = CGRectMake(1e308, -1e308, 1e308, 1e308);
    CGAffineTransformComponents parts;

    // transform-invert: only a determinant of exactly 0 has no inverse.
    CHECK(transform_is(CGAffineTransformInvert(general), -7, 3, 5, -2, 12, -7));
    CHECK(transform_is(CGAffineTransformInvert(flat), 1, 2, 2, 4, 5, 6));
    CHECK(transform_is(CGAffineTransformInvert(CGAffineTransformMake(1e-150, 0, 0, 1e-150, 1, 2)),
                       9.9999999999999998e+149, 0, 0, 9.9999999999999998e+149,
                       -9.9999999999999998e+149, -2e+150));
    CHECK(transform_is(CGAffineTransformInvert(CGAffineTransformMake(1e-160, 0, 0, 1e-160, 1, 2)),
                       INFINITY, NAN, NAN, INFINITY, NAN, NAN));
#if defined(AFFINE_FUSED) || defined(__aarch64__)
    CHECK(transform_is(CGAffineTransformInvert(fractional), 69.999999999999986, -20,
                       -29.999999999999993, 10, -37.999999999999993, 9.0000000000000018));
    // transform-apply
    CHECK(rect_is(CGRectApplyAffineTransform(rect, fractional), 0.40000000000000013,
                  -0.37499999999999978, 1.5874999999999999, 3.5874999999999995));
    CHECK(rect_is(CGRectApplyAffineTransform(huge, general), -INFINITY, -INFINITY, INFINITY,
                  INFINITY));
#else
    CHECK(transform_is(CGAffineTransformInvert(fractional), 70.000000000000028, -20.000000000000014,
                       -30.000000000000014, 10.000000000000007, -38.000000000000021,
                       9.0000000000000089));
    CHECK(rect_is(CGRectApplyAffineTransform(rect, fractional), 0.40000000000000013,
                  -0.37499999999999978, 1.5874999999999999, 3.5875000000000004));
    CHECK(rect_is(CGRectApplyAffineTransform(huge, general), NAN, NAN, NAN, NAN));
#endif
    // transform-decompose
    parts = CGAffineTransformDecompose(CGAffineTransformMake(0, 0, 0, 0, 1, 2));
    CHECK(parts.scale.width == 0 && parts.scale.height == 0 && parts.horizontalShear == 0 &&
          parts.rotation == 0 && parts.translation.dx == 1 && parts.translation.dy == 2);
    parts = CGAffineTransformDecompose(CGAffineTransformMake(0, 0, 3, 4, 5, 6));
    CHECK(parts.scale.width == 0 && parts.scale.height == 4 && parts.horizontalShear == 0.75 &&
          parts.rotation == 0);
    parts = CGAffineTransformDecompose(general);
    CHECK(fabs(parts.scale.width + 3.6055512754639891) < 1e-14 &&
          fabs(parts.scale.height - 0.27735009811261491) < 1e-14 &&
          fabs(parts.horizontalShear + 30.999999999999961) < 1e-12 &&
          fabs(parts.rotation + 2.158798930342464) < 1e-14);
}

// The description with every address replaced by *.
static bool describes(CFTypeRef object, const char *want)
{
    CFStringRef text = CFCopyDescription(object);
    char got[1024], plain[1024];
    size_t length = 0;

    if (!CFStringGetCString(text, got, sizeof(got), kCFStringEncodingUTF8))
        got[0] = '\0';
    CFRelease(text);
    for (const char *p = got; *p != '\0'; length++) {
        plain[length] = *p;
        if (strncmp(p, "0x", 2) == 0) {
            plain[length] = '*';
            p += 2 + strspn(p + 2, "0123456789abcdefABCDEF");
        }
        else
            p++;
    }
    plain[length] = '\0';
    if (strcmp(plain, want) != 0)
        printf("got: %s\n", plain);
    return strcmp(plain, want) == 0;
}

#define SRGB_TEXT                                                                                  \
    "<CGColorSpace *> (kCGColorSpaceICCBased; kCGColorSpaceModelRGB; sRGB IEC61966-2.1)"

static void colors(void)
{
    CGColorSpaceRef srgb = CGColorSpaceCreateWithName(kCGColorSpaceSRGB);
    CGColorSpaceRef extended = CGColorSpaceCreateWithName(kCGColorSpaceExtendedSRGB);
    CGColorSpaceRef device[3] = {CGColorSpaceCreateDeviceRGB(), CGColorSpaceCreateDeviceGray(),
                                 CGColorSpaceCreateDeviceCMYK()};
    const CFStringRef names[3] = {CFSTR("kCGColorSpaceDeviceRGB"), CFSTR("kCGColorSpaceDeviceGray"),
                                  CFSTR("kCGColorSpaceDeviceCMYK")};
    const CGFloat out_of_range[4] = {1.5, -0.5, 0.5, 2};
    CGColorRef color, same;

    // space
    for (int i = 0; i < 3; i++) {
        CFStringRef name = CGColorSpaceCopyName(device[i]);

        CHECK(name != NULL && CFEqual(name, names[i]));
        CFRelease(name);
    }
    // color: limited unless the space is extended, alpha always
    color = CGColorCreate(srgb, out_of_range);
    CHECK(memcmp(CGColorGetComponents(color), (CGFloat[]){1, 0, 0.5, 1}, 4 * sizeof(CGFloat)) == 0);
    CGColorRelease(color);
    color = CGColorCreate(extended, out_of_range);
    CHECK(memcmp(CGColorGetComponents(color), (CGFloat[]){1.5, -0.5, 0.5, 1},
                 4 * sizeof(CGFloat)) == 0);
    same = CGColorCreateCopyWithAlpha(color, 1);
    CHECK(same == color);
    CGColorRelease(same);
    CGColorRelease(color);
    // description
    CHECK(describes(srgb, SRGB_TEXT));
    color = CGColorCreateSRGB(0.25, 0.5, 0.75, 1);
    CHECK(describes(color, "<CGColor *> [" SRGB_TEXT "] headroom = 1.000000 ( 0.25 0.5 0.75 1 )"));
    CGColorRelease(color);
    for (int i = 0; i < 3; i++)
        CGColorSpaceRelease(device[i]);
    CGColorSpaceRelease(extended);
    CGColorSpaceRelease(srgb);
}

// ---- data ----

static char calls[512];

static void record(const char *format, ...)
{
    size_t used = strlen(calls);
    va_list arguments;

    va_start(arguments, format);
    vsnprintf(calls + used, sizeof(calls) - used, format, arguments);
    va_end(arguments);
}

static bool called(const char *want)
{
    bool same = strcmp(calls, want) == 0;

    if (!same)
        printf("calls: %s\n", calls);
    calls[0] = '\0';
    return same;
}

static uint8_t pixels[10000];

static size_t get_bytes(void *info, void *buffer, size_t count)
{
    size_t *position = info, left = sizeof(pixels) - *position;
    size_t given = count < left ? count : left;

    memcpy(buffer, pixels + *position, given);
    *position += given;
    record("get(%zu)=%zu ", count, given);
    return given;
}

static off_t skip(void *info, off_t count)
{
    *(size_t *)info += (size_t)count;
    record("skip ");
    return count;
}

static void rewind_source(void *info)
{
    *(size_t *)info = 0;
    record("rewind ");
}

static void release_info(void *info)
{
    (void)info;
    record("release-info ");
}

static const void *get_pointer(void *info)
{
    (void)info;
    record("pointer ");
    return pixels;
}

static void release_pointer(void *info, const void *pointer)
{
    (void)info;
    record(pointer == (const void *)pixels ? "release-pointer " : "wrong-pointer ");
}

static size_t get_at(void *info, void *buffer, off_t position, size_t count)
{
    (void)info;
    memcpy(buffer, pixels + position, count);
    record("at(%lld,%zu) ", (long long)position, count);
    return count;
}

static void release_data(void *info, const void *data, size_t size)
{
    (void)info;
    record(data == (const void *)pixels ? "release-data(%zu) " : "wrong-data(%zu) ", size);
}

static void providers(void)
{
    const CGDataProviderSequentialCallbacks sequential = {0, get_bytes, skip, rewind_source,
                                                          release_info};
    const CGDataProviderDirectCallbacks by_pointer = {0, get_pointer, release_pointer, NULL,
                                                      release_info};
    const CGDataProviderDirectCallbacks by_position = {0, NULL, NULL, get_at, release_info};
    size_t position = 0;
    CGDataProviderRef provider;
    CFDataRef data, copy;

    for (size_t i = 0; i < sizeof(pixels); i++)
        pixels[i] = (uint8_t)(i * 7);
    // sequential
    provider = CGDataProviderCreateSequential(&position, &sequential);
    CHECK(CGDataProviderGetInfo(provider) == &position);
    data = CGDataProviderCopyData(provider);
    CHECK(CFDataGetLength(data) == 10000 &&
          memcmp(CFDataGetBytePtr(data), pixels, sizeof(pixels)) == 0);
    CHECK(called("rewind get(65536)=10000 get(55536)=0 rewind "));
    CFRelease(data);
    CGDataProviderRelease(provider);
    CHECK(called("release-info "));
    // direct: the data is the provider's own memory and gives it back
    provider = CGDataProviderCreateDirect(&position, 10000, &by_pointer);
    CHECK(CGDataProviderGetInfo(provider) == &position);
    data = CGDataProviderCopyData(provider);
    CHECK(CFDataGetBytePtr(data) == pixels && called("pointer "));
    CFRelease(data);
    CHECK(called("release-pointer "));
    CGDataProviderRelease(provider);
    CHECK(called("release-info "));
    provider = CGDataProviderCreateDirect(NULL, 10000, &by_position);
    data = CGDataProviderCopyData(provider);
    CHECK(CFDataGetBytePtr(data) != pixels &&
          memcmp(CFDataGetBytePtr(data), pixels, sizeof(pixels)) == 0 && called("at(0,10000) "));
    CFRelease(data);
    CGDataProviderRelease(provider);
    CHECK(called("release-info "));
    // with-data; the data may outlive the provider
    provider = CGDataProviderCreateWithData(NULL, pixels, sizeof(pixels), release_data);
    data = CGDataProviderCopyData(provider);
    CHECK(CFDataGetBytePtr(data) == pixels);
    CGDataProviderRelease(provider);
    CHECK(called("")); // ours: no line has this order, and the data must stay readable
    CFRelease(data);
    CHECK(called("release-data(10000) "));
    // cfdata and info
    data = CFDataCreate(NULL, pixels, 64);
    provider = CGDataProviderCreateWithCFData(data);
    CHECK(CFGetRetainCount(data) == 2 && CGDataProviderGetInfo(provider) == (void *)data);
    copy = CGDataProviderCopyData(provider);
    CHECK(CFEqual(copy, data));
    CFRelease(copy);
    CGDataProviderRelease(provider);
    CHECK(CFGetRetainCount(data) == 1);
    CFRelease(data);
}

// file
static void files(const char *folder)
{
    char name[1024];
    CGDataProviderRef provider;
    CFDataRef data;
    FILE *file;

    snprintf(name, sizeof(name), "%s/measured-%ld", folder, (long)getpid());
    CHECK(CGDataProviderCreateWithFilename(name) == NULL); // there is none yet
    file = fopen(name, "wbx");
    CHECK(file != NULL);
    if (file == NULL)
        return;
    CHECK(CGDataProviderCreateWithFilename(name) == NULL);
    fwrite(pixels, 1, 100, file);
    fclose(file);
    provider = CGDataProviderCreateWithFilename(name);
    data = CGDataProviderCopyData(provider);
    CHECK(data != NULL && CFDataGetLength(data) == 100 &&
          memcmp(CFDataGetBytePtr(data), pixels, 100) == 0);
    CFRelease(data);
    CGDataProviderRelease(provider);
    CHECK(CGDataProviderCreateWithFilename(folder) == NULL); // ours: a folder has no bytes
}

// ---- contexts ----

static CGContextRef create_context(CFStringRef name, size_t width, size_t height, size_t row,
                                   CGBitmapInfo info)
{
    CGColorSpaceRef space =
        name != NULL ? CGColorSpaceCreateWithName(name) : CGColorSpaceCreateDeviceGray();
    CGContextRef context = CGBitmapContextCreate(NULL, width, height, 8, row, space, info);

    CGColorSpaceRelease(space);
    return context;
}

static bool row_allowed(CFStringRef name, size_t row, CGBitmapInfo info)
{
    CGContextRef context = create_context(name, 4, 1, row, info);
    bool made = context != NULL;

    CGContextRelease(context);
    return made;
}

static int given_back;

static void give_back(void *info, void *data)
{
    (void)info;
    (void)data;
    given_back++;
}

static void contexts(void)
{
    // pixel-formats: 0.5, 0.25, 0.125 with alpha 0.5, over nothing
    static const struct {
        uint32_t info;
        uint8_t bytes[4];
    } formats[] = {
        {kCGImageAlphaNoneSkipLast, {0x80, 0x40, 0x20, 0x80}},
        {(uint32_t)kCGImageAlphaNoneSkipLast | kCGBitmapByteOrder32Little,
         {0x80, 0x20, 0x40, 0x80}},
        {kCGImageAlphaNoneSkipFirst, {0x80, 0x80, 0x40, 0x20}},
        {(uint32_t)kCGImageAlphaNoneSkipFirst | kCGBitmapByteOrder32Little,
         {0x20, 0x40, 0x80, 0x80}},
    };
    CGContextRef c;
    CGImageRef image;
    uint8_t bytes[4] = {0};
    CGColorSpaceRef gray = CGColorSpaceCreateDeviceGray();

    for (size_t i = 0; i < sizeof(formats) / sizeof(formats[0]); i++) {
        c = create_context(kCGColorSpaceSRGB, 1, 1, 0, formats[i].info);
        CGContextSetRGBFillColor(c, 1, 0.5, 0.25, 0.5);
        CGContextFillRect(c, CGRectMake(0, 0, 1, 1));
        CHECK(memcmp(CGBitmapContextGetData(c), formats[i].bytes, 4) == 0);
        CGContextRelease(c);
    }
    c = create_context(NULL, 1, 1, 0, rgba);
    CHECK(c != NULL && CGBitmapContextGetBitsPerPixel(c) == 16);
    CGContextSetGrayFillColor(c, 1, 0.5);
    CGContextFillRect(c, CGRectMake(0, 0, 1, 1));
    CHECK(memcmp(CGBitmapContextGetData(c), (uint8_t[]){0x80, 0x80}, 2) == 0);
    CGContextRelease(c);
    // row
    for (size_t width = 1; width <= 9; width++) {
        c = create_context(kCGColorSpaceSRGB, width, 1, 0, rgba);
        CHECK(CGBitmapContextGetBytesPerRow(c) == (width <= 8 ? 32 : 64));
        CGContextRelease(c);
    }
    // row-given
    CHECK(!row_allowed(kCGColorSpaceSRGB, 15, rgba) && row_allowed(kCGColorSpaceSRGB, 16, rgba) &&
          !row_allowed(kCGColorSpaceSRGB, 18, rgba) && row_allowed(kCGColorSpaceSRGB, 20, rgba));
    CHECK(!row_allowed(NULL, 3, (CGBitmapInfo)kCGImageAlphaNone) &&
          row_allowed(NULL, 5, (CGBitmapInfo)kCGImageAlphaNone));
    // with-data: the memory is given back with the context, whatever images there are
    c = CGBitmapContextCreateWithData(bytes, 4, 1, 8, 4, gray, (CGBitmapInfo)kCGImageAlphaNone,
                                      give_back, NULL);
    image = CGBitmapContextCreateImage(c);
    CGContextRelease(c);
    CHECK(given_back == 1);
    CGImageRelease(image);
    CHECK(given_back == 1);
    CGColorSpaceRelease(gray);
}

static void states(void)
{
    CGContextRef c = create_context(kCGColorSpaceSRGB, 8, 8, 0, rgba);
    CGRect square = CGRectMake(0, 0, 8, 8);
    const uint8_t *bytes = CGBitmapContextGetData(c);

    // ctm
    CHECK(transform_is(CGContextGetUserSpaceToDeviceSpaceTransform(c), 1, 0, 0, -1, 0, 8));
    CHECK(transform_is(CGContextGetCTM(c), 1, 0, 0, 1, 0, 0));
    CHECK(rect_is(CGContextConvertRectToDeviceSpace(c, CGRectMake(1, 2, 3, 1)), 1, 5, 3, 1));
    // no-point
    CGContextAddLineToPoint(c, 1, 2);
    CGContextClosePath(c);
    CHECK(CGContextIsPathEmpty(c) && CGContextCopyPath(c) == NULL);
    // fill-empty: a clip with no path changes nothing
    CGContextBeginPath(c);
    CGContextClip(c);
    CGContextEOClip(c);
    CHECK(CGRectEqualToRect(CGContextGetClipBoundingBox(c), square));
    CGContextFillRect(c, square);
    CHECK(bytes[3] == 255 && bytes[7 * CGBitmapContextGetBytesPerRow(c) + 31] == 255);
    CGContextRelease(c);
}

// ---- images ----

static void keep_data(void *info, const void *data, size_t size)
{
    (void)info;
    (void)data;
    (void)size;
}

static bool image_made(size_t component, size_t pixel, CFStringRef name, CGBitmapInfo info,
                       CGBitmapInfo *result)
{
    CGDataProviderRef provider =
        CGDataProviderCreateWithData(NULL, pixels, sizeof(pixels), keep_data);
    CGColorSpaceRef space =
        name != NULL ? CGColorSpaceCreateWithName(name) : CGColorSpaceCreateDeviceGray();
    CGImageRef image = CGImageCreate(2, 2, component, pixel, (2 * pixel + 7) / 8, space, info,
                                     provider, NULL, true, kCGRenderingIntentDefault);
    bool made = image != NULL;

    if (result != NULL)
        *result = CGImageGetBitmapInfo(image);
    CGImageRelease(image);
    CGColorSpaceRelease(space);
    CGDataProviderRelease(provider);
    return made;
}

static void images(void)
{
    const CGBitmapInfo none = (CGBitmapInfo)kCGImageAlphaNone;
    const CGBitmapInfo skip_first = (CGBitmapInfo)kCGImageAlphaNoneSkipFirst;
    CGBitmapInfo info;
    CGDataProviderRef provider = CGDataProviderCreateWithData(NULL, pixels, 40, keep_data);
    CGColorSpaceRef srgb = CGColorSpaceCreateWithName(kCGColorSpaceSRGB);
    CGImageRef image, copy;

    // create
    CHECK(image_made(1, 1, NULL, none, NULL) && !image_made(1, 2, NULL, none, NULL) &&
          !image_made(8, 32, NULL, none, NULL));
    CHECK(image_made(8, 24, kCGColorSpaceSRGB, none, NULL) &&
          !image_made(8, 32, kCGColorSpaceSRGB, none, NULL) &&
          !image_made(8, 24, kCGColorSpaceSRGB, rgba, NULL));
    CHECK(image_made(8, 32, kCGColorSpaceSRGB, rgba | (CGBitmapInfo)kCGBitmapByteOrder32Little,
                     NULL) &&
          !image_made(8, 32, kCGColorSpaceSRGB, rgba | (CGBitmapInfo)kCGBitmapByteOrder16Little,
                      NULL));
    CHECK(image_made(5, 16, kCGColorSpaceSRGB, skip_first, &info) && info == 0x10006);
    CHECK(!image_made(5, 16, kCGColorSpaceSRGB, none, NULL));
    CHECK(image_made(16, 64, kCGColorSpaceSRGB, rgba | (CGBitmapInfo)kCGBitmapFloatComponents,
                     &info) &&
          info == 0x3101);
    CHECK(image_made(32, 128, kCGColorSpaceSRGB, rgba | (CGBitmapInfo)kCGBitmapFloatComponents,
                     &info) &&
          info == 0x4101);
    // provider-short: two and a half rows of four
    CHECK(CGImageCreate(4, 4, 8, 32, 16, srgb, rgba, provider, NULL, true,
                        kCGRenderingIntentDefault) == NULL);
    // copy
    image =
        CGImageCreate(4, 2, 8, 32, 16, srgb, rgba, provider, NULL, true, kCGRenderingIntentDefault);
    copy = CGImageCreateCopy(image);
    CHECK(copy != image && CGImageGetDataProvider(copy) == CGImageGetDataProvider(image));
    CGImageRelease(copy);
    copy = CGImageCreateCopyWithColorSpace(image, srgb);
    CHECK(copy == image);
    CGImageRelease(copy);
    CGImageRelease(image);
    CGColorSpaceRelease(srgb);
    CGDataProviderRelease(provider);
}

// The one argument is a folder for a file.
int main(int argc, char **argv)
{
    rects();
    dictionaries();
    transforms();
    colors();
    providers();
    files(argc > 1 ? argv[1] : ".");
    contexts();
    states();
    images();
    return finish("coregraphics_api, as measured");
}
