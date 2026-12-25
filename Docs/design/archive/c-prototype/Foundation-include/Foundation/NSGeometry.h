/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * NSGeometry — the point, size and rectangle Foundation puts under AppKit.
 *
 * On the Darwin SDK the types *are* the CoreGraphics ones: NSRect is CGRect
 * typedef for typedef, so a CGRect flows into an NSRect-taking API and back
 * with no conversion. The algebra follows the same rule — NSOffsetRect and
 * NSInsetRect are CG's own functions, and the predicates agree — because a
 * Mac app that mixes CGRect and NSRect freely is exercising the property the
 * SDK guarantees, not an accident we happen to reproduce.
 *
 * The NS layer adds what CoreGraphics does not carry: NSDivideRect and the
 * zero-value objects, and the empty rules Foundation documents for its own
 * algebra (an empty operand never invents geometry: union falls through to
 * the other rect, intersection collapses to the zero rect).
 *
 * The predicates are `bool`, matching the rest of this tree's C headers; the
 * Objective-C surface spells the same answers BOOL.
 */
#ifndef FOUNDATION_NSGEOMETRY_H
#define FOUNDATION_NSGEOMETRY_H

#include <CoreGraphics/CoreGraphics.h>

typedef CGPoint NSPoint;
typedef CGSize NSSize;
typedef CGRect NSRect;

typedef NSPoint *NSPointPointer;
typedef NSSize *NSSizePointer;
typedef NSRect *NSRectPointer;
typedef NSPoint NSPointArray;
typedef NSSize NSSizeArray;
typedef NSRect NSRectArray;

/*
 * NSRectEdge — the side of a rectangle NSDivideRect cuts from. The values
 * match the Darwin SDK's enumeration, so a table indexed by edge survives
 * the port unchanged.
 */
typedef enum NSRectEdge {
    NSMinXEdge = 0,
    NSMinYEdge = 1,
    NSMaxXEdge = 2,
    NSMaxYEdge = 3
} NSRectEdge;

/* Constructors and accessors — arithmetic, so they are header inline, the
   way the Darwin SDK writes them. */
static inline NSPoint NSMakePoint(CGFloat x, CGFloat y)
{
    NSPoint p;

    p.x = x;
    p.y = y;
    return p;
}

static inline NSSize NSMakeSize(CGFloat width, CGFloat height)
{
    NSSize s;

    s.width = width;
    s.height = height;
    return s;
}

static inline NSRect NSMakeRect(CGFloat x, CGFloat y, CGFloat width, CGFloat height)
{
    NSRect r;

    r.origin.x = x;
    r.origin.y = y;
    r.size.width = width;
    r.size.height = height;
    return r;
}

static inline CGFloat NSMinX(NSRect aRect)
{
    return CGRectGetMinX(aRect);
}

static inline CGFloat NSMinY(NSRect aRect)
{
    return CGRectGetMinY(aRect);
}

static inline CGFloat NSMaxX(NSRect aRect)
{
    return CGRectGetMaxX(aRect);
}

static inline CGFloat NSMaxY(NSRect aRect)
{
    return CGRectGetMaxY(aRect);
}

static inline CGFloat NSMidX(NSRect aRect)
{
    return CGRectGetMidX(aRect);
}

static inline CGFloat NSMidY(NSRect aRect)
{
    return CGRectGetMidY(aRect);
}

static inline CGFloat NSWidth(NSRect aRect)
{
    return CGRectGetWidth(aRect);
}

static inline CGFloat NSHeight(NSRect aRect)
{
    return CGRectGetHeight(aRect);
}

static inline bool NSEqualPoints(NSPoint aPoint, NSPoint bPoint)
{
    return aPoint.x == bPoint.x && aPoint.y == bPoint.y;
}

static inline bool NSEqualSizes(NSSize aSize, NSSize bSize)
{
    return aSize.width == bSize.width && aSize.height == bSize.height;
}

static inline bool NSEqualRects(NSRect aRect, NSRect bRect)
{
    return NSEqualPoints(aRect.origin, bRect.origin) && NSEqualSizes(aRect.size, bRect.size);
}

static inline bool NSIsEmptyRect(NSRect aRect)
{
    return aRect.size.width <= 0 || aRect.size.height <= 0;
}

extern const NSPoint NSZeroPoint;
extern const NSSize NSZeroSize;
extern const NSRect NSZeroRect;

/* The rectangle algebra Foundation exports as functions. */
NSRect NSOffsetRect(NSRect aRect, CGFloat dX, CGFloat dY);
NSRect NSInsetRect(NSRect aRect, CGFloat dX, CGFloat dY);
NSRect NSIntegralRect(NSRect aRect);
NSRect NSUnionRect(NSRect aRect, NSRect bRect);
NSRect NSIntersectionRect(NSRect aRect, NSRect bRect);
bool NSPointInRect(NSPoint aPoint, NSRect aRect);
bool NSMouseInRect(NSPoint aPoint, NSRect aRect, bool flipped);
bool NSContainsRect(NSRect aRect, NSRect bRect);
bool NSIntersectsRect(NSRect aRect, NSRect bRect);
void NSDivideRect(NSRect inRect, NSRect *slice, NSRect *remainder, CGFloat amount, NSRectEdge edge);

#endif /* FOUNDATION_NSGEOMETRY_H */
