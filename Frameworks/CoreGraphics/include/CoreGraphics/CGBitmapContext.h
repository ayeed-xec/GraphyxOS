/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#ifndef COREGRAPHICS_CGBITMAPCONTEXT_H
#define COREGRAPHICS_CGBITMAPCONTEXT_H

#include <CoreFoundation/CFDictionary.h>
#include <CoreFoundation/CFError.h>
#include <CoreGraphics/CGBase.h>
#include <CoreGraphics/CGContext.h>

CF_IMPLICIT_BRIDGING_ENABLED
CF_ASSUME_NONNULL_BEGIN

typedef void (*CGBitmapContextReleaseDataCallback)(void *_Nullable releaseInfo,
                                                   void *_Nullable data);

/* With no `data` the context has its own memory, and a `bytesPerRow` of 0 lets it choose
 * (claim 50). The first row in memory is the top one (claim 51). */
CG_EXTERN CGContextRef _Nullable CGBitmapContextCreate(void *_Nullable data, size_t width,
                                                       size_t height, size_t bitsPerComponent,
                                                       size_t bytesPerRow,
                                                       CGColorSpaceRef _Nullable space,
                                                       CGBitmapInfo bitmapInfo);
CG_EXTERN CGContextRef _Nullable CGBitmapContextCreateWithData(
    void *_Nullable data, size_t width, size_t height, size_t bitsPerComponent, size_t bytesPerRow,
    CGColorSpaceRef _Nullable space, CGBitmapInfo bitmapInfo,
    CGBitmapContextReleaseDataCallback _Nullable releaseCallback, void *_Nullable releaseInfo);

/* NULL or 0 from a context that is not a bitmap. */
CG_EXTERN void *_Nullable CGBitmapContextGetData(CGContextRef _Nullable context);
CG_EXTERN size_t CGBitmapContextGetWidth(CGContextRef _Nullable context);
CG_EXTERN size_t CGBitmapContextGetHeight(CGContextRef _Nullable context);
CG_EXTERN size_t CGBitmapContextGetBitsPerComponent(CGContextRef _Nullable context);
CG_EXTERN size_t CGBitmapContextGetBitsPerPixel(CGContextRef _Nullable context);
CG_EXTERN size_t CGBitmapContextGetBytesPerRow(CGContextRef _Nullable context);
CG_EXTERN CGColorSpaceRef _Nullable CGBitmapContextGetColorSpace(CGContextRef _Nullable context);
CG_EXTERN CGImageAlphaInfo CGBitmapContextGetAlphaInfo(CGContextRef _Nullable context);
CG_EXTERN CGBitmapInfo CGBitmapContextGetBitmapInfo(CGContextRef _Nullable context);
/* The pixels as they are now (claim 54). */
CG_EXTERN CGImageRef _Nullable CGBitmapContextCreateImage(CGContextRef _Nullable context);

/* For a context that picks its format when it knows what is drawn. The values of the first three
 * types are not documented and wait for coregraphics/types:enum. */
typedef uint32_t CGColorModel;
typedef uint32_t CGComponent;
typedef uint32_t CGBitmapLayout;

/* What was drawn. */
typedef struct {
    CGComponent deepestImageComponent;
    CGColorModel contentColorModels;
    bool hasWideGamut;
    bool hasTransparency;
    float largestContentHeadroom;
} CGContentInfo;

/* The format picked for it. Incomplete until coregraphics/types:layout gives the order of its
 * fields. */
typedef struct CGBitmapParameters CGBitmapParameters;

typedef struct CF_BRIDGED_TYPE(id) CGRenderingBufferProvider *CGRenderingBufferProviderRef;

#ifdef __BLOCKS__
CG_EXTERN CGContextRef _Nullable CGBitmapContextCreateAdaptive(
    size_t width, size_t height, CFDictionaryRef _Nullable auxiliaryInfo,
    bool (^_Nullable onResolve)(const CGContentInfo *_Nonnull info,
                                CGBitmapParameters *_Nonnull parameters),
    CGRenderingBufferProviderRef _Nullable (^_Nullable onAllocate)(
        const CGContentInfo *_Nonnull info, const CGBitmapParameters *_Nonnull parameters),
    void (^_Nullable onFree)(CGRenderingBufferProviderRef _Nullable provider,
                             const CGContentInfo *_Nonnull info,
                             const CGBitmapParameters *_Nonnull parameters),
    void (^_Nullable onError)(CFErrorRef _Nullable error, const CGContentInfo *_Nonnull info,
                              const CGBitmapParameters *_Nonnull parameters))
    API_AVAILABLE(macos(26.0));
#endif

CF_ASSUME_NONNULL_END
CF_IMPLICIT_BRIDGING_DISABLED

#endif
