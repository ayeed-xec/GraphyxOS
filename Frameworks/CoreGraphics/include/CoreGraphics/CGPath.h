/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#ifndef COREGRAPHICS_CGPATH_H
#define COREGRAPHICS_CGPATH_H

#include <CoreFoundation/CFArray.h>
#include <CoreGraphics/CGAffineTransform.h>
#include <CoreGraphics/CGBase.h>
#include <CoreGraphics/CGGeometry.h>

CF_IMPLICIT_BRIDGING_ENABLED
CF_ASSUME_NONNULL_BEGIN

/* One type for both: a mutable path is a path that its owner may still add to. */
typedef const struct CF_BRIDGED_TYPE(id) CGPath *CGPathRef;
typedef struct CF_BRIDGED_MUTABLE_TYPE(id) CGPath *CGMutablePathRef;

typedef CF_ENUM(int32_t, CGLineJoin) {
    kCGLineJoinMiter = 0,
    kCGLineJoinRound = 1,
    kCGLineJoinBevel = 2,
};

typedef CF_ENUM(int32_t, CGLineCap) {
    kCGLineCapButt = 0,
    kCGLineCapRound = 1,
    kCGLineCapSquare = 2,
};

/* 1, 1, 2, 3 and 0 points, in this order (claim 33). */
typedef CF_ENUM(int32_t, CGPathElementType) {
    kCGPathElementMoveToPoint = 0,
    kCGPathElementAddLineToPoint = 1,
    kCGPathElementAddQuadCurveToPoint = 2,
    kCGPathElementAddCurveToPoint = 3,
    kCGPathElementCloseSubpath = 4,
};

/* `points` is the path's own memory, good only during the call that hands it out. */
typedef struct CGPathElement {
    CGPathElementType type;
    CGPoint *points;
} CGPathElement;

typedef void (*CGPathApplierFunction)(void *_Nullable info, const CGPathElement *element);

CG_EXTERN CFTypeID CGPathGetTypeID(void);
CG_EXTERN CGPathRef _Nullable CGPathRetain(CGPathRef _Nullable path);
CG_EXTERN void CGPathRelease(CGPathRef _Nullable path);

/* Everywhere in this header, a NULL transform is the identity. */
CG_EXTERN CGMutablePathRef CGPathCreateMutable(void);
CG_EXTERN CGPathRef CGPathCreateWithRect(CGRect rect, const CGAffineTransform *_Nullable transform);
CG_EXTERN CGPathRef CGPathCreateWithEllipseInRect(CGRect rect,
                                                  const CGAffineTransform *_Nullable transform);
/* A corner is at most half as wide and half as high as the rectangle (claim 37). */
CG_EXTERN CGPathRef CGPathCreateWithRoundedRect(CGRect rect, CGFloat cornerWidth,
                                                CGFloat cornerHeight,
                                                const CGAffineTransform *_Nullable transform);

CG_EXTERN CGPathRef _Nullable CGPathCreateCopy(CGPathRef _Nullable path);
CG_EXTERN CGMutablePathRef _Nullable CGPathCreateMutableCopy(CGPathRef _Nullable path);
CG_EXTERN CGPathRef _Nullable CGPathCreateCopyByTransformingPath(
    CGPathRef _Nullable path, const CGAffineTransform *_Nullable transform);
CG_EXTERN CGMutablePathRef _Nullable CGPathCreateMutableCopyByTransformingPath(
    CGPathRef _Nullable path, const CGAffineTransform *_Nullable transform);

/* Filling the stroked copy paints what stroking the path would (claim 39). */
CG_EXTERN CGPathRef _Nullable CGPathCreateCopyByStrokingPath(
    CGPathRef _Nullable path, const CGAffineTransform *_Nullable transform, CGFloat lineWidth,
    CGLineCap lineCap, CGLineJoin lineJoin, CGFloat miterLimit);
CG_EXTERN CGPathRef _Nullable CGPathCreateCopyByDashingPath(
    CGPathRef _Nullable path, const CGAffineTransform *_Nullable transform, CGFloat phase,
    const CGFloat *_Nullable lengths, size_t count);
/* Lines only, none further from the curve than the threshold. */
CG_EXTERN CGPathRef _Nullable CGPathCreateCopyByFlattening(CGPathRef _Nullable path,
                                                           CGFloat flatteningThreshold)
    API_AVAILABLE(macos(13.0));

/* The points are transformed as they are added (claim 34). */
CG_EXTERN void CGPathMoveToPoint(CGMutablePathRef _Nullable path,
                                 const CGAffineTransform *_Nullable m, CGFloat x, CGFloat y);
CG_EXTERN void CGPathAddLineToPoint(CGMutablePathRef _Nullable path,
                                    const CGAffineTransform *_Nullable m, CGFloat x, CGFloat y);
CG_EXTERN void CGPathAddQuadCurveToPoint(CGMutablePathRef _Nullable path,
                                         const CGAffineTransform *_Nullable m, CGFloat cpx,
                                         CGFloat cpy, CGFloat x, CGFloat y);
CG_EXTERN void CGPathAddCurveToPoint(CGMutablePathRef _Nullable path,
                                     const CGAffineTransform *_Nullable m, CGFloat cp1x,
                                     CGFloat cp1y, CGFloat cp2x, CGFloat cp2y, CGFloat x,
                                     CGFloat y);
CG_EXTERN void CGPathCloseSubpath(CGMutablePathRef _Nullable path);

CG_EXTERN void CGPathAddRect(CGMutablePathRef _Nullable path, const CGAffineTransform *_Nullable m,
                             CGRect rect);
CG_EXTERN void CGPathAddRects(CGMutablePathRef _Nullable path, const CGAffineTransform *_Nullable m,
                              const CGRect *_Nullable rects, size_t count);
CG_EXTERN void CGPathAddLines(CGMutablePathRef _Nullable path, const CGAffineTransform *_Nullable m,
                              const CGPoint *_Nullable points, size_t count);
CG_EXTERN void CGPathAddEllipseInRect(CGMutablePathRef _Nullable path,
                                      const CGAffineTransform *_Nullable m, CGRect rect);
CG_EXTERN void CGPathAddRoundedRect(CGMutablePathRef _Nullable path,
                                    const CGAffineTransform *_Nullable transform, CGRect rect,
                                    CGFloat cornerWidth, CGFloat cornerHeight);
CG_EXTERN void CGPathAddPath(CGMutablePathRef _Nullable path1, const CGAffineTransform *_Nullable m,
                             CGPathRef _Nullable path2);
/* Angles are radians. A line joins the current point to the start of the arc (claim 36). */
CG_EXTERN void CGPathAddArc(CGMutablePathRef _Nullable path, const CGAffineTransform *_Nullable m,
                            CGFloat x, CGFloat y, CGFloat radius, CGFloat startAngle,
                            CGFloat endAngle, bool clockwise);
CG_EXTERN void CGPathAddRelativeArc(CGMutablePathRef _Nullable path,
                                    const CGAffineTransform *_Nullable matrix, CGFloat x, CGFloat y,
                                    CGFloat radius, CGFloat startAngle, CGFloat delta);
CG_EXTERN void CGPathAddArcToPoint(CGMutablePathRef _Nullable path,
                                   const CGAffineTransform *_Nullable m, CGFloat x1, CGFloat y1,
                                   CGFloat x2, CGFloat y2, CGFloat radius);

CG_EXTERN bool CGPathEqualToPath(CGPathRef _Nullable path1, CGPathRef _Nullable path2);
CG_EXTERN bool CGPathIsEmpty(CGPathRef _Nullable path);
CG_EXTERN bool CGPathIsRect(CGPathRef _Nullable path, CGRect *_Nullable rect);
CG_EXTERN CGPoint CGPathGetCurrentPoint(CGPathRef _Nullable path);
/* The first box holds the control points too, the second only the curve (claim 35). */
CG_EXTERN CGRect CGPathGetBoundingBox(CGPathRef _Nullable path);
CG_EXTERN CGRect CGPathGetPathBoundingBox(CGPathRef _Nullable path);
/* Even-odd rule if `eoFill`, winding rule otherwise (claim 38). */
CG_EXTERN bool CGPathContainsPoint(CGPathRef _Nullable path, const CGAffineTransform *_Nullable m,
                                   CGPoint point, bool eoFill);

CG_EXTERN void CGPathApply(CGPathRef _Nullable path, void *_Nullable info,
                           CGPathApplierFunction function);

#ifdef __BLOCKS__
typedef void (^CGPathApplyBlock)(const CGPathElement *element);

CG_EXTERN void CGPathApplyWithBlock(CGPathRef _Nullable path, CGPathApplyBlock block)
    API_AVAILABLE(macos(10.13));
#endif

/* Set operations on the filled areas. The result never crosses itself. */
CG_EXTERN CGPathRef _Nullable CGPathCreateCopyByNormalizing(CGPathRef _Nullable path,
                                                            bool evenOddFillRule)
    API_AVAILABLE(macos(13.0));
CG_EXTERN CGPathRef _Nullable CGPathCreateCopyByUnioningPath(CGPathRef _Nullable path,
                                                             CGPathRef _Nullable maskPath,
                                                             bool evenOddFillRule)
    API_AVAILABLE(macos(13.0));
CG_EXTERN CGPathRef _Nullable CGPathCreateCopyByIntersectingPath(CGPathRef _Nullable path,
                                                                 CGPathRef _Nullable maskPath,
                                                                 bool evenOddFillRule)
    API_AVAILABLE(macos(13.0));
CG_EXTERN CGPathRef _Nullable CGPathCreateCopyBySubtractingPath(CGPathRef _Nullable path,
                                                                CGPathRef _Nullable maskPath,
                                                                bool evenOddFillRule)
    API_AVAILABLE(macos(13.0));
CG_EXTERN CGPathRef _Nullable CGPathCreateCopyBySymmetricDifferenceOfPath(
    CGPathRef _Nullable path, CGPathRef _Nullable maskPath, bool evenOddFillRule)
    API_AVAILABLE(macos(13.0));
/* The path is a line here, and only `maskPath` an area. */
CG_EXTERN CGPathRef _Nullable CGPathCreateCopyOfLineBySubtractingPath(CGPathRef _Nullable path,
                                                                      CGPathRef _Nullable maskPath,
                                                                      bool evenOddFillRule)
    API_AVAILABLE(macos(13.0));
CG_EXTERN CGPathRef _Nullable CGPathCreateCopyOfLineByIntersectingPath(CGPathRef _Nullable path,
                                                                       CGPathRef _Nullable maskPath,
                                                                       bool evenOddFillRule)
    API_AVAILABLE(macos(13.0));
/* An array of paths, each with its own holes. */
CG_EXTERN CFArrayRef _Nullable CGPathCreateSeparateComponents(CGPathRef _Nullable path,
                                                              bool evenOddFillRule)
    API_AVAILABLE(macos(13.0));
CG_EXTERN bool CGPathIntersectsPath(CGPathRef _Nullable path1, CGPathRef _Nullable path2,
                                    bool evenOddFillRule) API_AVAILABLE(macos(13.0));

CF_ASSUME_NONNULL_END
CF_IMPLICIT_BRIDGING_DISABLED

#endif
