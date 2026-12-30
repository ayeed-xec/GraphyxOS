/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#ifndef FOUNDATION_NSGEOMETRY_H
#define FOUNDATION_NSGEOMETRY_H

#include <CoreFoundation/CFCGTypes.h>
#include <Foundation/NSObjCRuntime.h>

@class NSString;

NS_ASSUME_NONNULL_BEGIN

/* The same types under their older names, so that a value of one is a value of the other. */
typedef CGPoint NSPoint;
typedef CGSize NSSize;
typedef CGRect NSRect;

typedef NS_ENUM(NSUInteger, NSRectEdge) {
    NSRectEdgeMinX = 0,
    NSRectEdgeMinY = 1,
    NSRectEdgeMaxX = 2,
    NSRectEdgeMaxY = 3,
    NSMinXEdge = 0,
    NSMinYEdge = 1,
    NSMaxXEdge = 2,
    NSMaxYEdge = 3,
};

typedef struct NSEdgeInsets {
    CGFloat top;
    CGFloat left;
    CGFloat bottom;
    CGFloat right;
} NSEdgeInsets;

/* Which way each edge, or the size, goes to a whole number. */
typedef NS_OPTIONS(unsigned long long, NSAlignmentOptions) {
    NSAlignMinXInward = 1ULL << 0,
    NSAlignMinYInward = 1ULL << 1,
    NSAlignMaxXInward = 1ULL << 2,
    NSAlignMaxYInward = 1ULL << 3,
    NSAlignWidthInward = 1ULL << 4,
    NSAlignHeightInward = 1ULL << 5,
    NSAlignMinXOutward = 1ULL << 8,
    NSAlignMinYOutward = 1ULL << 9,
    NSAlignMaxXOutward = 1ULL << 10,
    NSAlignMaxYOutward = 1ULL << 11,
    NSAlignWidthOutward = 1ULL << 12,
    NSAlignHeightOutward = 1ULL << 13,
    NSAlignMinXNearest = 1ULL << 16,
    NSAlignMinYNearest = 1ULL << 17,
    NSAlignMaxXNearest = 1ULL << 18,
    NSAlignMaxYNearest = 1ULL << 19,
    NSAlignWidthNearest = 1ULL << 20,
    NSAlignHeightNearest = 1ULL << 21,
    /* The y axis goes down, so that half way is rounded the other way. */
    NSAlignRectFlipped = 1ULL << 63,
    NSAlignAllEdgesInward = NSAlignMinXInward | NSAlignMaxXInward | NSAlignMinYInward |
                            NSAlignMaxYInward,
    NSAlignAllEdgesOutward = NSAlignMinXOutward | NSAlignMaxXOutward | NSAlignMinYOutward |
                             NSAlignMaxYOutward,
    NSAlignAllEdgesNearest = NSAlignMinXNearest | NSAlignMaxXNearest | NSAlignMinYNearest |
                             NSAlignMaxYNearest,
};

typedef NSPoint *NSPointPointer;
typedef NSSize *NSSizePointer;
typedef NSRect *NSRectPointer;

FOUNDATION_EXPORT const NSPoint NSZeroPoint;
FOUNDATION_EXPORT const NSSize NSZeroSize;
FOUNDATION_EXPORT const NSRect NSZeroRect;
FOUNDATION_EXPORT const NSEdgeInsets NSEdgeInsetsZero;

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

static inline NSEdgeInsets NSEdgeInsetsMake(CGFloat top, CGFloat left, CGFloat bottom,
                                            CGFloat right) NS_AVAILABLE_MAC(10.10)
{
    NSEdgeInsets e;
    e.top = top;
    e.left = left;
    e.bottom = bottom;
    e.right = right;
    return e;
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

static inline NSRect NSRectFromCGRect(CGRect cgrect) NS_AVAILABLE_MAC(10.5)
{
    return cgrect;
}

static inline CGRect NSRectToCGRect(NSRect nsrect) NS_AVAILABLE_MAC(10.5)
{
    return nsrect;
}

static inline NSPoint NSPointFromCGPoint(CGPoint cgpoint) NS_AVAILABLE_MAC(10.5)
{
    return cgpoint;
}

static inline CGPoint NSPointToCGPoint(NSPoint nspoint) NS_AVAILABLE_MAC(10.5)
{
    return nspoint;
}

static inline NSSize NSSizeFromCGSize(CGSize cgsize) NS_AVAILABLE_MAC(10.5)
{
    return cgsize;
}

static inline CGSize NSSizeToCGSize(NSSize nssize) NS_AVAILABLE_MAC(10.5)
{
    return nssize;
}

FOUNDATION_EXPORT BOOL NSEqualPoints(NSPoint aPoint, NSPoint bPoint);
FOUNDATION_EXPORT BOOL NSEqualSizes(NSSize aSize, NSSize bSize);
FOUNDATION_EXPORT BOOL NSEqualRects(NSRect aRect, NSRect bRect);
FOUNDATION_EXPORT BOOL NSIsEmptyRect(NSRect aRect);
FOUNDATION_EXPORT BOOL NSEdgeInsetsEqual(NSEdgeInsets aInsets, NSEdgeInsets bInsets)
    API_AVAILABLE(macos(10.10));

FOUNDATION_EXPORT BOOL NSPointInRect(NSPoint aPoint, NSRect aRect);
/* `flipped` says that the y axis goes down. */
FOUNDATION_EXPORT BOOL NSMouseInRect(NSPoint aPoint, NSRect aRect, BOOL flipped);
FOUNDATION_EXPORT BOOL NSContainsRect(NSRect aRect, NSRect bRect);
FOUNDATION_EXPORT BOOL NSIntersectsRect(NSRect aRect, NSRect bRect);

FOUNDATION_EXPORT NSRect NSInsetRect(NSRect aRect, CGFloat dX, CGFloat dY);
FOUNDATION_EXPORT NSRect NSOffsetRect(NSRect aRect, CGFloat dX, CGFloat dY);
FOUNDATION_EXPORT NSRect NSIntegralRect(NSRect aRect);
FOUNDATION_EXPORT NSRect NSIntegralRectWithOptions(NSRect aRect, NSAlignmentOptions opts)
    API_AVAILABLE(macos(10.7));
FOUNDATION_EXPORT NSRect NSUnionRect(NSRect aRect, NSRect bRect);
FOUNDATION_EXPORT NSRect NSIntersectionRect(NSRect aRect, NSRect bRect);
FOUNDATION_EXPORT void NSDivideRect(NSRect inRect, NSRect *slice, NSRect *rem, CGFloat amount,
                                    NSRectEdge edge);

/* The texts are "{x, y}" and "{{x, y}, {width, height}}". */
FOUNDATION_EXPORT NSString *NSStringFromPoint(NSPoint aPoint);
FOUNDATION_EXPORT NSString *NSStringFromSize(NSSize aSize);
FOUNDATION_EXPORT NSString *NSStringFromRect(NSRect aRect);
FOUNDATION_EXPORT NSPoint NSPointFromString(NSString *aString);
FOUNDATION_EXPORT NSSize NSSizeFromString(NSString *aString);
FOUNDATION_EXPORT NSRect NSRectFromString(NSString *aString);

NS_ASSUME_NONNULL_END

#endif
