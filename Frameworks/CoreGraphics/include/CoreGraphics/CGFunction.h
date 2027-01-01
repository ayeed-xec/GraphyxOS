/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#ifndef COREGRAPHICS_CGFUNCTION_H
#define COREGRAPHICS_CGFUNCTION_H

#include <CoreGraphics/CGBase.h>

CF_IMPLICIT_BRIDGING_ENABLED
CF_ASSUME_NONNULL_BEGIN

/* A function from some numbers to some others, for shadings. */
typedef struct CF_BRIDGED_TYPE(id) CGFunction *CGFunctionRef;

typedef void (*CGFunctionEvaluateCallback)(void *_Nullable info, const CGFloat *in, CGFloat *out);
typedef void (*CGFunctionReleaseInfoCallback)(void *_Nullable info);

/* `version` is 0. */
typedef struct CGFunctionCallbacks {
    unsigned int version;
    CGFunctionEvaluateCallback _Nullable evaluate;
    CGFunctionReleaseInfoCallback _Nullable releaseInfo;
} CGFunctionCallbacks;

CG_EXTERN CFTypeID CGFunctionGetTypeID(void);
CG_EXTERN CGFunctionRef _Nullable CGFunctionRetain(CGFunctionRef _Nullable function);
CG_EXTERN void CGFunctionRelease(CGFunctionRef _Nullable function);
/* `domain` and `range` hold a smallest and a largest value for each number; NULL is no limit. */
CG_EXTERN CGFunctionRef _Nullable CGFunctionCreate(void *_Nullable info, size_t domainDimension,
                                                   const CGFloat *_Nullable domain,
                                                   size_t rangeDimension,
                                                   const CGFloat *_Nullable range,
                                                   const CGFunctionCallbacks *callbacks);

CF_ASSUME_NONNULL_END
CF_IMPLICIT_BRIDGING_DISABLED

#endif
