/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#ifndef COREGRAPHICS_CGSHADING_H
#define COREGRAPHICS_CGSHADING_H

#include <CoreGraphics/CGBase.h>
#include <CoreGraphics/CGColorSpace.h>
#include <CoreGraphics/CGFunction.h>
#include <CoreGraphics/CGGeometry.h>

CF_IMPLICIT_BRIDGING_ENABLED
CF_ASSUME_NONNULL_BEGIN

/* A gradient whose colours come from a function: one number in, components and alpha out. */
typedef struct CF_BRIDGED_TYPE(id) CGShading *CGShadingRef;

CG_EXTERN CFTypeID CGShadingGetTypeID(void);
CG_EXTERN CGShadingRef _Nullable CGShadingRetain(CGShadingRef _Nullable shading);
CG_EXTERN void CGShadingRelease(CGShadingRef _Nullable shading);

CG_EXTERN CGShadingRef _Nullable CGShadingCreateAxial(CGColorSpaceRef space, CGPoint start,
                                                      CGPoint end, CGFunctionRef function,
                                                      bool extendStart, bool extendEnd);
CG_EXTERN CGShadingRef _Nullable CGShadingCreateAxialWithContentHeadroom(
    float headroom, CGColorSpaceRef space, CGPoint start, CGPoint end, CGFunctionRef function,
    bool extendStart, bool extendEnd) API_AVAILABLE(macos(26.0));
CG_EXTERN CGShadingRef _Nullable CGShadingCreateRadial(CGColorSpaceRef space, CGPoint start,
                                                       CGFloat startRadius, CGPoint end,
                                                       CGFloat endRadius, CGFunctionRef function,
                                                       bool extendStart, bool extendEnd);
CG_EXTERN CGShadingRef _Nullable CGShadingCreateRadialWithContentHeadroom(
    float headroom, CGColorSpaceRef space, CGPoint start, CGFloat startRadius, CGPoint end,
    CGFloat endRadius, CGFunctionRef function, bool extendStart, bool extendEnd)
    API_AVAILABLE(macos(26.0));

CG_EXTERN float CGShadingGetContentHeadroom(CGShadingRef _Nullable shading)
    API_AVAILABLE(macos(26.0));

CF_ASSUME_NONNULL_END
CF_IMPLICIT_BRIDGING_DISABLED

#endif
