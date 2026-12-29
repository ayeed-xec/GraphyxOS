/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#ifndef FOUNDATION_NSGEOMETRY_H
#define FOUNDATION_NSGEOMETRY_H

#include <Foundation/NSObjCRuntime.h>

NS_ASSUME_NONNULL_BEGIN

#ifndef CGFLOAT_DEFINED
#define CGFLOAT_DEFINED 1
typedef double CGFloat;
#endif

typedef struct _NSPoint {
    CGFloat x;
    CGFloat y;
} NSPoint;

typedef struct _NSSize {
    CGFloat width;
    CGFloat height;
} NSSize;

typedef struct _NSRect {
    NSPoint origin;
    NSSize size;
} NSRect;

typedef NSPoint *NSPointPointer;
typedef NSSize *NSSizePointer;
typedef NSRect *NSRectPointer;

static const NSPoint NSZeroPoint = {0.0, 0.0};
static const NSSize NSZeroSize = {0.0, 0.0};
static const NSRect NSZeroRect = {{0.0, 0.0}, {0.0, 0.0}};

static inline NSPoint NSMakePoint(CGFloat x, CGFloat y) NS_AVAILABLE_MAC(10.0)
{
    NSPoint p;
    p.x = x;
    p.y = y;
    return p;
}

static inline NSSize NSMakeSize(CGFloat w, CGFloat h) NS_AVAILABLE_MAC(10.0)
{
    NSSize s;
    s.width = w;
    s.height = h;
    return s;
}

static inline NSRect NSMakeRect(CGFloat x, CGFloat y, CGFloat w, CGFloat h) NS_AVAILABLE_MAC(10.0)
{
    NSRect r;
    r.origin.x = x;
    r.origin.y = y;
    r.size.width = w;
    r.size.height = h;
    return r;
}

static inline CGFloat NSMaxX(NSRect aRect) NS_AVAILABLE_MAC(10.0)
{
    return aRect.origin.x + aRect.size.width;
}

static inline CGFloat NSMaxY(NSRect aRect) NS_AVAILABLE_MAC(10.0)
{
    return aRect.origin.y + aRect.size.height;
}

static inline CGFloat NSMidX(NSRect aRect) NS_AVAILABLE_MAC(10.0)
{
    return aRect.origin.x + aRect.size.width * 0.5;
}

static inline CGFloat NSMidY(NSRect aRect) NS_AVAILABLE_MAC(10.0)
{
    return aRect.origin.y + aRect.size.height * 0.5;
}

static inline CGFloat NSMinX(NSRect aRect) NS_AVAILABLE_MAC(10.0)
{
    return aRect.origin.x;
}

static inline CGFloat NSMinY(NSRect aRect) NS_AVAILABLE_MAC(10.0)
{
    return aRect.origin.y;
}

static inline CGFloat NSWidth(NSRect aRect) NS_AVAILABLE_MAC(10.0)
{
    return aRect.size.width;
}

static inline CGFloat NSHeight(NSRect aRect) NS_AVAILABLE_MAC(10.0)
{
    return aRect.size.height;
}

static inline BOOL NSPointInRect(NSPoint aPoint, NSRect aRect) NS_AVAILABLE_MAC(10.0)
{
    return aPoint.x >= NSMinX(aRect) && aPoint.x < NSMaxX(aRect) && aPoint.y >= NSMinY(aRect) &&
           aPoint.y < NSMaxY(aRect);
}

static inline BOOL NSEqualPoints(NSPoint aPoint, NSPoint bPoint) NS_AVAILABLE_MAC(10.0)
{
    return aPoint.x == bPoint.x && aPoint.y == bPoint.y;
}

static inline BOOL NSEqualSizes(NSSize aSize, NSSize bSize) NS_AVAILABLE_MAC(10.0)
{
    return aSize.width == bSize.width && aSize.height == bSize.height;
}

static inline BOOL NSEqualRects(NSRect aRect, NSRect bRect) NS_AVAILABLE_MAC(10.0)
{
    return NSEqualPoints(aRect.origin, bRect.origin) && NSEqualSizes(aRect.size, bRect.size);
}

static inline BOOL NSIsEmptyRect(NSRect aRect) NS_AVAILABLE_MAC(10.0)
{
    return NSWidth(aRect) <= 0.0 || NSHeight(aRect) <= 0.0;
}

static inline NSRect NSInsetRect(NSRect aRect, CGFloat dX, CGFloat dY) NS_AVAILABLE_MAC(10.0)
{
    aRect.origin.x += dX;
    aRect.origin.y += dY;
    aRect.size.width -= 2.0 * dX;
    aRect.size.height -= 2.0 * dY;
    return aRect;
}

static inline NSRect NSOffsetRect(NSRect aRect, CGFloat dX, CGFloat dY) NS_AVAILABLE_MAC(10.0)
{
    aRect.origin.x += dX;
    aRect.origin.y += dY;
    return aRect;
}

static inline NSRect NSIntegralRect(NSRect aRect) NS_AVAILABLE_MAC(10.0)
{
    if (aRect.size.width <= 0.0 || aRect.size.height <= 0.0) {
        return NSZeroRect;
    }
    NSRect r;
    CGFloat minX = aRect.origin.x;
    CGFloat minY = aRect.origin.y;
    CGFloat maxX = NSMaxX(aRect);
    CGFloat maxY = NSMaxY(aRect);
    r.origin.x = (CGFloat)(long)minX;
    r.origin.y = (CGFloat)(long)minY;
    r.size.width = (CGFloat)(long)maxX - (CGFloat)(long)minX;
    r.size.height = (CGFloat)(long)maxY - (CGFloat)(long)minY;
    if (minX < 0.0 && minX != (CGFloat)(long)minX) {
        r.origin.x -= 1.0;
        r.size.width += 1.0;
    }
    if (minY < 0.0 && minY != (CGFloat)(long)minY) {
        r.origin.y -= 1.0;
        r.size.height += 1.0;
    }
    if (maxX > 0.0 && maxX != (CGFloat)(long)maxX) {
        r.size.width += 1.0;
    }
    if (maxY > 0.0 && maxY != (CGFloat)(long)maxY) {
        r.size.height += 1.0;
    }
    return r;
}

static inline NSRect NSUnionRect(NSRect aRect, NSRect bRect) NS_AVAILABLE_MAC(10.0)
{
    if (NSIsEmptyRect(aRect)) {
        return bRect;
    }
    if (NSIsEmptyRect(bRect)) {
        return aRect;
    }
    NSRect r;
    CGFloat minX = NSMinX(aRect) < NSMinX(bRect) ? NSMinX(aRect) : NSMinX(bRect);
    CGFloat minY = NSMinY(aRect) < NSMinY(bRect) ? NSMinY(aRect) : NSMinY(bRect);
    CGFloat maxX = NSMaxX(aRect) > NSMaxX(bRect) ? NSMaxX(aRect) : NSMaxX(bRect);
    CGFloat maxY = NSMaxY(aRect) > NSMaxY(bRect) ? NSMaxY(aRect) : NSMaxY(bRect);
    r.origin.x = minX;
    r.origin.y = minY;
    r.size.width = maxX - minX;
    r.size.height = maxY - minY;
    return r;
}

NS_ASSUME_NONNULL_END

#endif
