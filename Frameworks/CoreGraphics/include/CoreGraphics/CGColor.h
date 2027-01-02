/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#ifndef COREGRAPHICS_CGCOLOR_H
#define COREGRAPHICS_CGCOLOR_H

#include <CoreFoundation/CFDictionary.h>
#include <CoreFoundation/CFString.h>
#include <CoreGraphics/CGBase.h>
#include <CoreGraphics/CGColorSpace.h>
#include <CoreGraphics/CGPattern.h>

CF_IMPLICIT_BRIDGING_ENABLED
CF_ASSUME_NONNULL_BEGIN

/* A colour space, its components and an alpha (claim 42). It never changes. */
typedef struct CF_BRIDGED_TYPE(id) CGColor *CGColorRef;

CG_EXTERN CFTypeID CGColorGetTypeID(void);
CG_EXTERN CGColorRef _Nullable CGColorRetain(CGColorRef _Nullable color);
CG_EXTERN void CGColorRelease(CGColorRef _Nullable color);

/* `components` ends with the alpha. */
CG_EXTERN CGColorRef _Nullable CGColorCreate(CGColorSpaceRef _Nullable space,
                                             const CGFloat *components);
CG_EXTERN CGColorRef _Nullable CGColorCreateWithPattern(CGColorSpaceRef space, CGPatternRef pattern,
                                                        const CGFloat *components);

/* The headroom is how much brighter than white the colour may be, as a factor. */
CG_EXTERN CGColorRef _Nullable CGColorCreateWithContentHeadroom(float headroom,
                                                                CGColorSpaceRef space, CGFloat red,
                                                                CGFloat green, CGFloat blue,
                                                                CGFloat alpha)
    API_AVAILABLE(macos(26.0));

CG_EXTERN CGColorRef CGColorCreateGenericGray(CGFloat gray, CGFloat alpha);
CG_EXTERN CGColorRef CGColorCreateGenericGrayGamma2_2(CGFloat gray, CGFloat alpha)
    API_AVAILABLE(macos(10.15));
CG_EXTERN CGColorRef CGColorCreateGenericRGB(CGFloat red, CGFloat green, CGFloat blue,
                                             CGFloat alpha);
CG_EXTERN CGColorRef CGColorCreateSRGB(CGFloat red, CGFloat green, CGFloat blue, CGFloat alpha)
    API_AVAILABLE(macos(10.15));
CG_EXTERN CGColorRef CGColorCreateGenericCMYK(CGFloat cyan, CGFloat magenta, CGFloat yellow,
                                              CGFloat black, CGFloat alpha);

/* The names that CGColorGetConstantColor knows. The caller does not own what it returns. */
CG_EXTERN CFStringRef const kCGColorWhite;
CG_EXTERN CFStringRef const kCGColorBlack;
CG_EXTERN CFStringRef const kCGColorClear;
CG_EXTERN CGColorRef _Nullable CGColorGetConstantColor(CFStringRef _Nullable colorName);

CG_EXTERN CGColorRef _Nullable CGColorCreateCopy(CGColorRef _Nullable color);
CG_EXTERN CGColorRef _Nullable CGColorCreateCopyWithAlpha(CGColorRef _Nullable color,
                                                          CGFloat alpha);
CG_EXTERN CGColorRef _Nullable CGColorCreateCopyByMatchingToColorSpace(
    CGColorSpaceRef _Nullable space, CGColorRenderingIntent intent, CGColorRef _Nullable color,
    CFDictionaryRef _Nullable options) API_AVAILABLE(macos(10.11));

CG_EXTERN bool CGColorEqualToColor(CGColorRef _Nullable color1, CGColorRef _Nullable color2);
/* The alpha is counted. */
CG_EXTERN size_t CGColorGetNumberOfComponents(CGColorRef _Nullable color);
/* Lives as long as the colour. */
CG_EXTERN const CGFloat *_Nullable CGColorGetComponents(CGColorRef _Nullable color);
CG_EXTERN CGFloat CGColorGetAlpha(CGColorRef _Nullable color);
CG_EXTERN CGColorSpaceRef _Nullable CGColorGetColorSpace(CGColorRef _Nullable color);
CG_EXTERN CGPatternRef _Nullable CGColorGetPattern(CGColorRef _Nullable color);
CG_EXTERN float CGColorGetContentHeadroom(CGColorRef _Nullable color) API_AVAILABLE(macos(26.0));

CF_ASSUME_NONNULL_END
CF_IMPLICIT_BRIDGING_DISABLED

#endif
