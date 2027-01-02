/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#ifndef COREGRAPHICS_CGLAYER_H
#define COREGRAPHICS_CGLAYER_H

#include <CoreFoundation/CFDictionary.h>
#include <CoreGraphics/CGBase.h>
#include <CoreGraphics/CGContext.h>
#include <CoreGraphics/CGGeometry.h>

CF_IMPLICIT_BRIDGING_ENABLED
CF_ASSUME_NONNULL_BEGIN

/* A drawing that is kept in the form its context draws fastest. */
typedef struct CF_BRIDGED_TYPE(id) CGLayer *CGLayerRef;

CG_EXTERN CFTypeID CGLayerGetTypeID(void);
CG_EXTERN CGLayerRef _Nullable CGLayerRetain(CGLayerRef _Nullable layer);
CG_EXTERN void CGLayerRelease(CGLayerRef _Nullable layer);

/* `auxiliaryInfo` has no keys yet. */
CG_EXTERN CGLayerRef _Nullable CGLayerCreateWithContext(CGContextRef context, CGSize size,
                                                        CFDictionaryRef _Nullable auxiliaryInfo);
CG_EXTERN CGSize CGLayerGetSize(CGLayerRef _Nullable layer);
/* Draws into the layer. */
CG_EXTERN CGContextRef _Nullable CGLayerGetContext(CGLayerRef _Nullable layer);

CG_EXTERN void CGContextDrawLayerInRect(CGContextRef _Nullable context, CGRect rect,
                                        CGLayerRef _Nullable layer);
CG_EXTERN void CGContextDrawLayerAtPoint(CGContextRef _Nullable context, CGPoint point,
                                         CGLayerRef _Nullable layer);

CF_ASSUME_NONNULL_END
CF_IMPLICIT_BRIDGING_DISABLED

#endif
