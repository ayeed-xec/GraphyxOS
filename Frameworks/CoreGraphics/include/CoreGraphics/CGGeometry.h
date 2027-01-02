/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#ifndef COREGRAPHICS_CGGEOMETRY_H
#define COREGRAPHICS_CGGEOMETRY_H

#include <CoreFoundation/CFDictionary.h>
#include <CoreGraphics/CGBase.h>

CF_IMPLICIT_BRIDGING_ENABLED
CF_ASSUME_NONNULL_BEGIN

/* CGPoint, CGSize and CGRect are CoreFoundation's. These two have a guard each, so that they can
 * move there too (claim 7). */
#ifndef CGVECTOR_DEFINED
#define CGVECTOR_DEFINED 1
typedef struct CGVector {
    CGFloat dx;
    CGFloat dy;
} CGVector;
#endif

#ifndef CGRECTEDGE_DEFINED
#define CGRECTEDGE_DEFINED 1
typedef CF_ENUM(uint32_t, CGRectEdge) {
    CGRectMinXEdge = 0,
    CGRectMinYEdge = 1,
    CGRectMaxXEdge = 2,
    CGRectMaxYEdge = 3,
};
#endif

/* The rectangle with nothing in it, which is not the same as an empty one (claim 19), and the one
 * without limits. */
CG_EXTERN const CGPoint CGPointZero;
CG_EXTERN const CGSize CGSizeZero;
CG_EXTERN const CGRect CGRectZero;
CG_EXTERN const CGRect CGRectNull;
CG_EXTERN const CGRect CGRectInfinite;

CG_INLINE CGPoint CGPointMake(CGFloat x, CGFloat y)
{
    CGPoint point;
    point.x = x;
    point.y = y;
    return point;
}

CG_INLINE CGSize CGSizeMake(CGFloat width, CGFloat height)
{
    CGSize size;
    size.width = width;
    size.height = height;
    return size;
}

CG_INLINE CGVector CGVectorMake(CGFloat dx, CGFloat dy)
{
    CGVector vector;
    vector.dx = dx;
    vector.dy = dy;
    return vector;
}

/* Keeps a negative width or height as it is. */
CG_INLINE CGRect CGRectMake(CGFloat x, CGFloat y, CGFloat width, CGFloat height)
{
    CGRect rect;
    rect.origin.x = x;
    rect.origin.y = y;
    rect.size.width = width;
    rect.size.height = height;
    return rect;
}

/* Every function below takes the standard form of a rectangle first (claims 17 and 18). */
CG_EXTERN CGRect CGRectStandardize(CGRect rect);
CG_EXTERN CGFloat CGRectGetMinX(CGRect rect);
CG_EXTERN CGFloat CGRectGetMidX(CGRect rect);
CG_EXTERN CGFloat CGRectGetMaxX(CGRect rect);
CG_EXTERN CGFloat CGRectGetMinY(CGRect rect);
CG_EXTERN CGFloat CGRectGetMidY(CGRect rect);
CG_EXTERN CGFloat CGRectGetMaxY(CGRect rect);
CG_EXTERN CGFloat CGRectGetWidth(CGRect rect);
CG_EXTERN CGFloat CGRectGetHeight(CGRect rect);

CG_EXTERN bool CGPointEqualToPoint(CGPoint point1, CGPoint point2);
CG_EXTERN bool CGSizeEqualToSize(CGSize size1, CGSize size2);
CG_EXTERN bool CGRectEqualToRect(CGRect rect1, CGRect rect2);
CG_EXTERN bool CGRectIsEmpty(CGRect rect);
CG_EXTERN bool CGRectIsNull(CGRect rect);
CG_EXTERN bool CGRectIsInfinite(CGRect rect);
/* The minimum edges belong to the rectangle and the maximum edges do not (claim 21). */
CG_EXTERN bool CGRectContainsPoint(CGRect rect, CGPoint point);
CG_EXTERN bool CGRectContainsRect(CGRect rect1, CGRect rect2);
CG_EXTERN bool CGRectIntersectsRect(CGRect rect1, CGRect rect2);

/* CGRectNull when nothing is left (claims 20 and 23). */
CG_EXTERN CGRect CGRectInset(CGRect rect, CGFloat dx, CGFloat dy);
CG_EXTERN CGRect CGRectOffset(CGRect rect, CGFloat dx, CGFloat dy);
CG_EXTERN CGRect CGRectIntersection(CGRect r1, CGRect r2);
CG_EXTERN CGRect CGRectUnion(CGRect r1, CGRect r2);
/* Outwards to whole numbers. */
CG_EXTERN CGRect CGRectIntegral(CGRect rect);
/* Cuts `amount` off at `edge` into `slice`; the rest goes into `remainder`. */
CG_EXTERN void CGRectDivide(CGRect rect, CGRect *slice, CGRect *remainder, CGFloat amount,
                            CGRectEdge edge);

/* Dictionaries with the keys X, Y, Width and Height (claim 25). The second three return false
 * for a dictionary that is not one of them. */
CG_EXTERN CFDictionaryRef CGPointCreateDictionaryRepresentation(CGPoint point);
CG_EXTERN CFDictionaryRef CGSizeCreateDictionaryRepresentation(CGSize size);
CG_EXTERN CFDictionaryRef CGRectCreateDictionaryRepresentation(CGRect rect);
CG_EXTERN bool CGPointMakeWithDictionaryRepresentation(CFDictionaryRef dict, CGPoint *point);
CG_EXTERN bool CGSizeMakeWithDictionaryRepresentation(CFDictionaryRef dict, CGSize *size);
CG_EXTERN bool CGRectMakeWithDictionaryRepresentation(CFDictionaryRef dict, CGRect *rect);

CF_ASSUME_NONNULL_END
CF_IMPLICIT_BRIDGING_DISABLED

#endif
