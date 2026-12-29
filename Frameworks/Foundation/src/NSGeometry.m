/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#include "FoundationPrivate.h"

#include <math.h>

const NSPoint NSZeroPoint = {0, 0};
const NSSize NSZeroSize = {0, 0};
const NSRect NSZeroRect = {{0, 0}, {0, 0}};

BOOL NSEqualPoints(NSPoint aPoint, NSPoint bPoint)
{
    return aPoint.x == bPoint.x && aPoint.y == bPoint.y;
}

BOOL NSEqualSizes(NSSize aSize, NSSize bSize)
{
    return aSize.width == bSize.width && aSize.height == bSize.height;
}

BOOL NSEqualRects(NSRect aRect, NSRect bRect)
{
    return NSEqualPoints(aRect.origin, bRect.origin) && NSEqualSizes(aRect.size, bRect.size);
}

/* Written so that a size that is not a number is empty. */
BOOL NSIsEmptyRect(NSRect aRect)
{
    return !(aRect.size.width > 0 && aRect.size.height > 0);
}

BOOL NSPointInRect(NSPoint aPoint, NSRect aRect)
{
    return aPoint.x >= NSMinX(aRect) && aPoint.x < NSMaxX(aRect) && aPoint.y >= NSMinY(aRect) &&
           aPoint.y < NSMaxY(aRect);
}

NSRect NSInsetRect(NSRect aRect, CGFloat dX, CGFloat dY)
{
    return NSMakeRect(aRect.origin.x + dX, aRect.origin.y + dY, aRect.size.width - 2 * dX,
                      aRect.size.height - 2 * dY);
}

NSRect NSOffsetRect(NSRect aRect, CGFloat dX, CGFloat dY)
{
    return NSMakeRect(aRect.origin.x + dX, aRect.origin.y + dY, aRect.size.width,
                      aRect.size.height);
}

/* The smallest rectangle with whole numbers that has all of this one in it. */
NSRect NSIntegralRect(NSRect aRect)
{
    if (NSIsEmptyRect(aRect))
        return NSZeroRect;

    CGFloat const x = floor(NSMinX(aRect)), y = floor(NSMinY(aRect));
    return NSMakeRect(x, y, ceil(NSMaxX(aRect)) - x, ceil(NSMaxY(aRect)) - y);
}

/* An empty rectangle adds nothing; two of them give the one at 0 without a size. */
NSRect NSUnionRect(NSRect aRect, NSRect bRect)
{
    if (NSIsEmptyRect(aRect))
        return NSIsEmptyRect(bRect) ? NSZeroRect : bRect;
    if (NSIsEmptyRect(bRect))
        return aRect;

    CGFloat const x = fmin(NSMinX(aRect), NSMinX(bRect)), y = fmin(NSMinY(aRect), NSMinY(bRect));
    return NSMakeRect(x, y, fmax(NSMaxX(aRect), NSMaxX(bRect)) - x,
                      fmax(NSMaxY(aRect), NSMaxY(bRect)) - y);
}
