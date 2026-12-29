/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#ifndef FOUNDATION_NSGEOMETRY_H
#define FOUNDATION_NSGEOMETRY_H

#include <CoreFoundation/CFCGTypes.h>
#include <Foundation/NSObjCRuntime.h>

NS_ASSUME_NONNULL_BEGIN

/* The same types under their older names, so that a value of one is a value of the other. */
typedef CGPoint NSPoint;
typedef CGSize NSSize;
typedef CGRect NSRect;

typedef NSPoint *NSPointPointer;
typedef NSSize *NSSizePointer;
typedef NSRect *NSRectPointer;

FOUNDATION_EXPORT const NSPoint NSZeroPoint;
FOUNDATION_EXPORT const NSSize NSZeroSize;
FOUNDATION_EXPORT const NSRect NSZeroRect;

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

FOUNDATION_EXPORT BOOL NSEqualPoints(NSPoint aPoint, NSPoint bPoint);
FOUNDATION_EXPORT BOOL NSEqualSizes(NSSize aSize, NSSize bSize);
FOUNDATION_EXPORT BOOL NSEqualRects(NSRect aRect, NSRect bRect);
FOUNDATION_EXPORT BOOL NSIsEmptyRect(NSRect aRect);
FOUNDATION_EXPORT BOOL NSPointInRect(NSPoint aPoint, NSRect aRect);
FOUNDATION_EXPORT NSRect NSInsetRect(NSRect aRect, CGFloat dX, CGFloat dY);
FOUNDATION_EXPORT NSRect NSOffsetRect(NSRect aRect, CGFloat dX, CGFloat dY);
FOUNDATION_EXPORT NSRect NSIntegralRect(NSRect aRect);
FOUNDATION_EXPORT NSRect NSUnionRect(NSRect aRect, NSRect bRect);

NS_ASSUME_NONNULL_END

#endif
