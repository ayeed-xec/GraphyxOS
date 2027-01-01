/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#ifndef COREGRAPHICS_CGIMAGE_H
#define COREGRAPHICS_CGIMAGE_H

#include <CoreFoundation/CFString.h>
#include <CoreGraphics/CGBase.h>
#include <CoreGraphics/CGColorSpace.h>
#include <CoreGraphics/CGDataProvider.h>
#include <CoreGraphics/CGGeometry.h>

CF_IMPLICIT_BRIDGING_ENABLED
CF_ASSUME_NONNULL_BEGIN

/* Pixels and how to read them. An image never changes. */
typedef struct CF_BRIDGED_TYPE(id) CGImage *CGImageRef;

/* Where the alpha is in a pixel, and whether the colours are multiplied by it. "Skip" is room for
 * an alpha that is not used. */
typedef CF_ENUM(uint32_t, CGImageAlphaInfo) {
    kCGImageAlphaNone = 0,
    kCGImageAlphaPremultipliedLast = 1,
    kCGImageAlphaPremultipliedFirst = 2,
    kCGImageAlphaLast = 3,
    kCGImageAlphaFirst = 4,
    kCGImageAlphaNoneSkipLast = 5,
    kCGImageAlphaNoneSkipFirst = 6,
    /* No colours: a mask. */
    kCGImageAlphaOnly = 7,
};

/* The unit that a pixel is stored in, and its byte order. */
typedef CF_ENUM(uint32_t, CGImageByteOrderInfo) {
    kCGImageByteOrderDefault = 0 << 12,
    kCGImageByteOrder16Little = 1 << 12,
    kCGImageByteOrder32Little = 2 << 12,
    kCGImageByteOrder16Big = 3 << 12,
    kCGImageByteOrder32Big = 4 << 12,
/* The order of the machine. */
#if defined(__BIG_ENDIAN__) && __BIG_ENDIAN__
    kCGImageByteOrder16Host = kCGImageByteOrder16Big,
    kCGImageByteOrder32Host = kCGImageByteOrder32Big,
#else
    kCGImageByteOrder16Host = kCGImageByteOrder16Little,
    kCGImageByteOrder32Host = kCGImageByteOrder32Little,
#endif
    kCGImageByteOrderMask = 0x7000,
};

/* How the components of a pixel are packed: each in its own bytes, or several in a unit of 16 or 32
 * bits. */
typedef CF_ENUM(uint32_t, CGImagePixelFormatInfo) {
    kCGImagePixelFormatPacked = 0 << 16,
    kCGImagePixelFormatRGB555 = 1 << 16,
    kCGImagePixelFormatRGB565 = 2 << 16,
    kCGImagePixelFormatRGB101010 = 3 << 16,
    kCGImagePixelFormatRGBCIF10 = 4 << 16,
    kCGImagePixelFormatMask = 0xF0000,
};

/* One CGImageAlphaInfo, one byte order and one pixel format, and whether components are floating
 * point. */
typedef CF_OPTIONS(uint32_t, CGBitmapInfo) {
    kCGBitmapAlphaInfoMask = 0x1F,
    kCGBitmapFloatInfoMask = 0xF00,
    kCGBitmapFloatComponents = 1 << 8,
    kCGBitmapByteOrderMask = kCGImageByteOrderMask,
    kCGBitmapByteOrderDefault = kCGImageByteOrderDefault,
    kCGBitmapByteOrder16Little = kCGImageByteOrder16Little,
    kCGBitmapByteOrder32Little = kCGImageByteOrder32Little,
    kCGBitmapByteOrder16Big = kCGImageByteOrder16Big,
    kCGBitmapByteOrder32Big = kCGImageByteOrder32Big,
};

static const CGBitmapInfo kCGBitmapByteOrder16Host = (CGBitmapInfo)kCGImageByteOrder16Host;
static const CGBitmapInfo kCGBitmapByteOrder32Host = (CGBitmapInfo)kCGImageByteOrder32Host;

CG_EXTERN CFTypeID CGImageGetTypeID(void);
CG_EXTERN CGImageRef _Nullable CGImageRetain(CGImageRef _Nullable image);
CG_EXTERN void CGImageRelease(CGImageRef _Nullable image);

/* `decode` holds the two ends of each component's range; NULL is the usual range. */
CG_EXTERN CGImageRef _Nullable CGImageCreate(size_t width, size_t height, size_t bitsPerComponent,
                                             size_t bitsPerPixel, size_t bytesPerRow,
                                             CGColorSpaceRef space, CGBitmapInfo bitmapInfo,
                                             CGDataProviderRef _Nullable provider,
                                             const CGFloat *_Nullable decode,
                                             bool shouldInterpolate, CGColorRenderingIntent intent);
CG_EXTERN CGImageRef _Nullable CGImageCreateWithContentHeadroom(
    float headroom, size_t width, size_t height, size_t bitsPerComponent, size_t bitsPerPixel,
    size_t bytesPerRow, CGColorSpaceRef space, CGBitmapInfo bitmapInfo, CGDataProviderRef provider,
    const CGFloat *_Nullable decode, bool shouldInterpolate, CGColorRenderingIntent intent)
    API_AVAILABLE(macos(15.0));
/* One component, painted with the fill colour; a sample of 0 paints fully (claim 72). */
CG_EXTERN CGImageRef _Nullable CGImageMaskCreate(size_t width, size_t height,
                                                 size_t bitsPerComponent, size_t bitsPerPixel,
                                                 size_t bytesPerRow, CGDataProviderRef provider,
                                                 const CGFloat *_Nullable decode,
                                                 bool shouldInterpolate);
CG_EXTERN CGImageRef _Nullable CGImageCreateWithJPEGDataProvider(CGDataProviderRef source,
                                                                 const CGFloat *_Nullable decode,
                                                                 bool shouldInterpolate,
                                                                 CGColorRenderingIntent intent);
CG_EXTERN CGImageRef _Nullable CGImageCreateWithPNGDataProvider(CGDataProviderRef source,
                                                                const CGFloat *_Nullable decode,
                                                                bool shouldInterpolate,
                                                                CGColorRenderingIntent intent);

CG_EXTERN CGImageRef _Nullable CGImageCreateCopy(CGImageRef _Nullable image);
/* The part inside `rect`, which is in pixels; NULL if there is none (claim 74). */
CG_EXTERN CGImageRef _Nullable CGImageCreateWithImageInRect(CGImageRef _Nullable image,
                                                            CGRect rect);
/* `mask` is a mask, or an image whose grey values are used as an alpha. */
CG_EXTERN CGImageRef _Nullable CGImageCreateWithMask(CGImageRef _Nullable image, CGImageRef mask);
/* A smallest and a largest value for each component; a pixel between them all is clear. */
CG_EXTERN CGImageRef _Nullable CGImageCreateWithMaskingColors(CGImageRef _Nullable image,
                                                              const CGFloat *_Nullable components);
/* The same bytes read in another space, not converted. */
CG_EXTERN CGImageRef _Nullable CGImageCreateCopyWithColorSpace(CGImageRef _Nullable image,
                                                               CGColorSpaceRef _Nullable space);

CG_EXTERN bool CGImageIsMask(CGImageRef _Nullable image);
CG_EXTERN size_t CGImageGetWidth(CGImageRef _Nullable image);
CG_EXTERN size_t CGImageGetHeight(CGImageRef _Nullable image);
CG_EXTERN size_t CGImageGetBitsPerComponent(CGImageRef _Nullable image);
CG_EXTERN size_t CGImageGetBitsPerPixel(CGImageRef _Nullable image);
CG_EXTERN size_t CGImageGetBytesPerRow(CGImageRef _Nullable image);
/* NULL for a mask. */
CG_EXTERN CGColorSpaceRef _Nullable CGImageGetColorSpace(CGImageRef _Nullable image);
CG_EXTERN CGImageAlphaInfo CGImageGetAlphaInfo(CGImageRef _Nullable image);
CG_EXTERN CGDataProviderRef _Nullable CGImageGetDataProvider(CGImageRef _Nullable image);
CG_EXTERN const CGFloat *_Nullable CGImageGetDecode(CGImageRef _Nullable image);
CG_EXTERN bool CGImageGetShouldInterpolate(CGImageRef _Nullable image);
CG_EXTERN CGColorRenderingIntent CGImageGetRenderingIntent(CGImageRef _Nullable image);
CG_EXTERN CGBitmapInfo CGImageGetBitmapInfo(CGImageRef _Nullable image);
CG_EXTERN CGImageByteOrderInfo CGImageGetByteOrderInfo(CGImageRef _Nullable image)
    API_AVAILABLE(macos(10.14));
CG_EXTERN CGImagePixelFormatInfo CGImageGetPixelFormatInfo(CGImageRef _Nullable image)
    API_AVAILABLE(macos(10.14));
/* NULL for an image that did not come from a file. */
CG_EXTERN CFStringRef _Nullable CGImageGetUTType(CGImageRef _Nullable image)
    API_AVAILABLE(macos(10.11));

/* Headroom is how much brighter than white the brightest pixel may be, as a factor. "Get"
 * returns what the image was given, "calculate" looks at the pixels. */
CG_EXTERN CGImageRef _Nullable CGImageCreateCopyWithContentHeadroom(float headroom,
                                                                    CGImageRef image)
    API_AVAILABLE(macos(15.0));
CG_EXTERN float CGImageGetContentHeadroom(CGImageRef _Nullable image) API_AVAILABLE(macos(15.0));
CG_EXTERN float CGImageCalculateContentHeadroom(CGImageRef _Nullable image)
    API_AVAILABLE(macos(26.0));
CG_EXTERN CGImageRef _Nullable CGImageCreateCopyWithContentAverageLightLevel(
    CGImageRef _Nullable image, float avll) API_AVAILABLE(macos(26.0));
CG_EXTERN float CGImageGetContentAverageLightLevel(CGImageRef _Nullable image)
    API_AVAILABLE(macos(26.0));
CG_EXTERN float CGImageCalculateContentAverageLightLevel(CGImageRef _Nullable image)
    API_AVAILABLE(macos(26.0));
CG_EXTERN CGImageRef _Nullable CGImageCreateCopyWithCalculatedHDRStats(CGImageRef _Nullable image)
    API_AVAILABLE(macos(26.0));
CG_EXTERN bool CGImageShouldToneMap(CGImageRef _Nullable image) API_AVAILABLE(macos(15.0));
CG_EXTERN bool CGImageContainsImageSpecificToneMappingMetadata(CGImageRef _Nullable image)
    API_AVAILABLE(macos(15.0));

CF_ASSUME_NONNULL_END
CF_IMPLICIT_BRIDGING_DISABLED

#endif
