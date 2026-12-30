/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * CoreGraphics — the drawing half of the UI runtime.
 *
 * The public model is Quartz's: a CGContext holds a transform, a clip, a fill
 * and a stroke colour and a path, and drawing is immediate. The backing store
 * here is a CPU bitmap; the GPU backend and the window server arrive in T4, and
 * both draw through this same header so AppKit above does not change.
 *
 * Bitmaps are RGBA8, straight alpha, first pixel top-left. The CPU renderer
 * works in device pixels: every coordinate this header takes is transformed by
 * the context matrix before anything is rasterised.
 */
#ifndef CORE_GRAPHICS_H
#define CORE_GRAPHICS_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* CoreFoundation/CFCGTypes.h has the same four types, for Foundation; the guard is its own. */
#ifndef CFCGTYPES_DEFINED
typedef double CGFloat;
#endif

/*
 * NSInteger/NSUInteger — the signed and unsigned machine words the Foundation
 * seam is typed in. Defined beside CGFloat so every framework that includes
 * CoreGraphics sees one definition, the way the Darwin SDK anchors both to
 * CoreGraphics' base types; the guard keeps a second include honest.
 */
#ifndef NSINTEGER_DEFINED
#define NSINTEGER_DEFINED
#if defined(__LP64__) || defined(__LLP64__)
typedef long NSInteger;
typedef unsigned long NSUInteger;
#else
typedef int NSInteger;
typedef unsigned int NSUInteger;
#endif
#endif

#ifndef CFCGTYPES_DEFINED
#define CFCGTYPES_DEFINED 1
typedef struct CGPoint {
    CGFloat x;
    CGFloat y;
} CGPoint;

typedef struct CGSize {
    CGFloat width;
    CGFloat height;
} CGSize;

typedef struct CGRect {
    CGPoint origin;
    CGSize size;
} CGRect;
#endif

typedef struct CGAffineTransform {
    CGFloat a, b, c, d;
    CGFloat tx, ty;
} CGAffineTransform;

/* Geometry ------------------------------------------------------------- */

CGPoint CGPointMake(CGFloat x, CGFloat y);
CGSize CGSizeMake(CGFloat width, CGFloat height);
CGRect CGRectMake(CGFloat x, CGFloat y, CGFloat width, CGFloat height);

CGFloat CGRectGetMinX(CGRect r);
CGFloat CGRectGetMinY(CGRect r);
CGFloat CGRectGetMaxX(CGRect r);
CGFloat CGRectGetMaxY(CGRect r);
CGFloat CGRectGetWidth(CGRect r);
CGFloat CGRectGetHeight(CGRect r);
CGFloat CGRectGetMidX(CGRect r);
CGFloat CGRectGetMidY(CGRect r);

CGRect CGRectStandardize(CGRect r);
CGRect CGRectIntersection(CGRect a, CGRect b);
CGRect CGRectUnion(CGRect a, CGRect b);
CGRect CGRectInset(CGRect r, CGFloat dx, CGFloat dy);
CGRect CGRectOffset(CGRect r, CGFloat dx, CGFloat dy);
bool CGRectContainsPoint(CGRect r, CGPoint p);
bool CGRectContainsRect(CGRect outer, CGRect inner);
bool CGRectIntersectsRect(CGRect a, CGRect b);
bool CGRectIsEmpty(CGRect r);
bool CGRectEqualToRect(CGRect a, CGRect b);
bool CGPointEqualToPoint(CGPoint a, CGPoint b);
bool CGSizeEqualToSize(CGSize a, CGSize b);
CGRect CGRectIntegral(CGRect r);

CGAffineTransform CGAffineTransformIdentity(void);
CGAffineTransform CGAffineTransformMakeTranslation(CGFloat tx, CGFloat ty);
CGAffineTransform CGAffineTransformMakeScale(CGFloat sx, CGFloat sy);
CGAffineTransform CGAffineTransformConcat(CGAffineTransform a, CGAffineTransform b);
CGPoint CGPointApplyAffineTransform(CGPoint p, CGAffineTransform t);

/* Colour --------------------------------------------------------------- */

typedef struct CGColor CGColor;
typedef CGColor *CGColorRef;

CGColorRef CGColorCreateRGBA(CGFloat r, CGFloat g, CGFloat b, CGFloat a);
CGColorRef CGColorCreateGray(CGFloat gray, CGFloat a);
/** Retained colours live for the life of the process; this is the NSScreen-era
 *  allocator rule and it keeps call sites free of lifetime bookkeeping. */
void CGColorRelease(CGColorRef color);
void CGColorGetComponents(CGColorRef color, CGFloat out[4]);
bool CGColorEqualToColor(CGColorRef a, CGColorRef b);

/* Bitmaps -------------------------------------------------------------- */

typedef struct CGImage CGImage;
typedef CGImage *CGImageRef;

CGImageRef CGImageCreate(size_t width, size_t height);
CGImageRef CGImageCreateWithClear(size_t width, size_t height, CGColorRef color);
void CGImageRelease(CGImageRef image);
size_t CGImageGetWidth(CGImageRef image);
size_t CGImageGetHeight(CGImageRef image);
/** RGBA8, straight alpha, `CGImageGetBytesPerRow` bytes per row. */
uint8_t *CGImageGetData(CGImageRef image);
size_t CGImageGetBytesPerRow(CGImageRef image);

/** Encodes a PNG (stored deflate, no zlib dependency) into memory: sets *data to
 *  a malloc'd buffer the caller frees and *len to its size, returning 0. */
int CGImagePNGData(CGImageRef image, uint8_t **data, size_t *len);

/* Contexts ------------------------------------------------------------- */

typedef struct CGContext CGContext;
typedef CGContext *CGContextRef;

/** A context that draws into `image`. The initial clip is the image bounds. */
CGContextRef CGContextCreate(CGImageRef image);
void CGContextRelease(CGContextRef context);

CGImageRef CGContextGetImage(CGContextRef context);
size_t CGContextGetWidth(CGContextRef context);
size_t CGContextGetHeight(CGContextRef context);

void CGContextSaveGState(CGContextRef context);
void CGContextRestoreGState(CGContextRef context);

void CGContextSetFillColor(CGContextRef context, CGColorRef color);
void CGContextSetStrokeColor(CGContextRef context, CGColorRef color);
void CGContextSetFillRGBColor(CGContextRef context, CGFloat r, CGFloat g, CGFloat b, CGFloat a);
void CGContextSetStrokeRGBColor(CGContextRef context, CGFloat r, CGFloat g, CGFloat b, CGFloat a);
void CGContextSetLineWidth(CGContextRef context, CGFloat width);
CGFloat CGContextGetLineWidth(CGContextRef context);

CGAffineTransform CGContextGetCTM(CGContextRef context);
void CGContextConcatCTM(CGContextRef context, CGAffineTransform t);
void CGContextTranslateCTM(CGContextRef context, CGFloat tx, CGFloat ty);
void CGContextScaleCTM(CGContextRef context, CGFloat sx, CGFloat sy);

void CGContextClipToRect(CGContextRef context, CGRect rect);
CGRect CGContextGetClipBoundingBox(CGContextRef context);

/* Paths: one polygon per subpath; a moveTo starts a new subpath, and a fill
 * covers each subpath (even-odd across subpaths is not needed by AppKit's
 * drawing of controls, windows or text). */
void CGContextBeginPath(CGContextRef context);
void CGContextMoveToPoint(CGContextRef context, CGFloat x, CGFloat y);
void CGContextAddLineToPoint(CGContextRef context, CGFloat x, CGFloat y);
void CGContextAddRect(CGContextRef context, CGRect rect);
void CGContextAddEllipseInRect(CGContextRef context, CGRect rect);
void CGContextClosePath(CGContextRef context);

void CGContextFillPath(CGContextRef context);
void CGContextStrokePath(CGContextRef context);
void CGContextFillRect(CGContextRef context, CGRect rect);
void CGContextStrokeRect(CGContextRef context, CGRect rect);
void CGContextClearRect(CGContextRef context, CGRect rect);

#endif /* CORE_GRAPHICS_H */
