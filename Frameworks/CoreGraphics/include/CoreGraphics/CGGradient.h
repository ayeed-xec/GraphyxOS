/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#ifndef COREGRAPHICS_CGGRADIENT_H
#define COREGRAPHICS_CGGRADIENT_H

#include <CoreFoundation/CFArray.h>
#include <CoreGraphics/CGBase.h>
#include <CoreGraphics/CGColorSpace.h>

CF_IMPLICIT_BRIDGING_ENABLED
CF_ASSUME_NONNULL_BEGIN

/* Colours at places between 0 and 1. */
typedef struct CF_BRIDGED_TYPE(id) CGGradient *CGGradientRef;

/* Whether the end colours go on outside the gradient. */
typedef CF_OPTIONS(uint32_t, CGGradientDrawingOptions) {
    kCGGradientDrawsBeforeStartLocation = 1 << 0,
    kCGGradientDrawsAfterEndLocation = 1 << 1,
};

CG_EXTERN CFTypeID CGGradientGetTypeID(void);
CG_EXTERN CGGradientRef _Nullable CGGradientRetain(CGGradientRef _Nullable gradient);
CG_EXTERN void CGGradientRelease(CGGradientRef _Nullable gradient);

/* `components` holds `count` colours, each with its alpha. NULL `locations` are evenly spaced. */
CG_EXTERN CGGradientRef _Nullable CGGradientCreateWithColorComponents(
    CGColorSpaceRef space, const CGFloat *components, const CGFloat *_Nullable locations,
    size_t count);
CG_EXTERN CGGradientRef _Nullable CGGradientCreateWithContentHeadroom(
    float headroom, CGColorSpaceRef space, const CGFloat *components,
    const CGFloat *_Nullable locations, size_t count) API_AVAILABLE(macos(26.0));
/* An array of CGColor. With no space they are converted to a generic RGB one. */
CG_EXTERN CGGradientRef _Nullable CGGradientCreateWithColors(CGColorSpaceRef _Nullable space,
                                                             CFArrayRef colors,
                                                             const CGFloat *_Nullable locations);

CG_EXTERN float CGGradientGetContentHeadroom(CGGradientRef _Nullable gradient)
    API_AVAILABLE(macos(26.0));

CF_ASSUME_NONNULL_END
CF_IMPLICIT_BRIDGING_DISABLED

#endif
