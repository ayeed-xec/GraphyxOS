/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#ifndef COREGRAPHICS_CGPATTERN_H
#define COREGRAPHICS_CGPATTERN_H

#include <CoreGraphics/CGAffineTransform.h>
#include <CoreGraphics/CGBase.h>
#include <CoreGraphics/CGGeometry.h>

struct CGContext;

CF_IMPLICIT_BRIDGING_ENABLED
CF_ASSUME_NONNULL_BEGIN

/* A cell that is drawn again and again to cover an area. */
typedef struct CF_BRIDGED_TYPE(id) CGPattern *CGPatternRef;

/* Which gives way when a cell is not a whole number of pixels: the spacing, or the cell. */
typedef CF_ENUM(int32_t, CGPatternTiling) {
    kCGPatternTilingNoDistortion = 0,
    kCGPatternTilingConstantSpacingMinimalDistortion = 1,
    kCGPatternTilingConstantSpacing = 2,
};

/* The context is a CGContextRef: CGContext.h includes this header and not the other way. */
typedef void (*CGPatternDrawPatternCallback)(void *_Nullable info, struct CGContext *context);
typedef void (*CGPatternReleaseInfoCallback)(void *_Nullable info);

/* `version` is 0. */
typedef struct CGPatternCallbacks {
    unsigned int version;
    CGPatternDrawPatternCallback _Nullable drawPattern;
    CGPatternReleaseInfoCallback _Nullable releaseInfo;
} CGPatternCallbacks;

CG_EXTERN CFTypeID CGPatternGetTypeID(void);
CG_EXTERN CGPatternRef _Nullable CGPatternRetain(CGPatternRef _Nullable pattern);
CG_EXTERN void CGPatternRelease(CGPatternRef _Nullable pattern);
/* A pattern that is not coloured is a stencil for the colour it is set with. */
CG_EXTERN CGPatternRef _Nullable CGPatternCreate(void *_Nullable info, CGRect bounds,
                                                 CGAffineTransform matrix, CGFloat xStep,
                                                 CGFloat yStep, CGPatternTiling tiling,
                                                 bool isColored,
                                                 const CGPatternCallbacks *callbacks);

CF_ASSUME_NONNULL_END
CF_IMPLICIT_BRIDGING_DISABLED

#endif
