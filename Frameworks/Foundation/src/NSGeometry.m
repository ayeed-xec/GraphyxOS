/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#include "FoundationPrivate.h"

#include <ctype.h>
#include <math.h>
#include <stdlib.h>
#include <xlocale.h>

const NSPoint NSZeroPoint = {0, 0};
const NSSize NSZeroSize = {0, 0};
const NSRect NSZeroRect = {{0, 0}, {0, 0}};
const NSEdgeInsets NSEdgeInsetsZero = {0, 0, 0, 0};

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

#pragma mark Two rectangles

/* An empty rectangle has nothing in common with any other, and is in none. */
BOOL NSIntersectsRect(NSRect aRect, NSRect bRect)
{
    return !NSIsEmptyRect(aRect) && !NSIsEmptyRect(bRect) && NSMinX(aRect) < NSMaxX(bRect) &&
           NSMinX(bRect) < NSMaxX(aRect) && NSMinY(aRect) < NSMaxY(bRect) &&
           NSMinY(bRect) < NSMaxY(aRect);
}

NSRect NSIntersectionRect(NSRect aRect, NSRect bRect)
{
    if (!NSIntersectsRect(aRect, bRect))
        return NSZeroRect;

    CGFloat const x = fmax(NSMinX(aRect), NSMinX(bRect)), y = fmax(NSMinY(aRect), NSMinY(bRect));
    return NSMakeRect(x, y, fmin(NSMaxX(aRect), NSMaxX(bRect)) - x,
                      fmin(NSMaxY(aRect), NSMaxY(bRect)) - y);
}

BOOL NSContainsRect(NSRect aRect, NSRect bRect)
{
    return !NSIsEmptyRect(aRect) && !NSIsEmptyRect(bRect) && NSMinX(aRect) <= NSMinX(bRect) &&
           NSMinY(aRect) <= NSMinY(bRect) && NSMaxX(aRect) >= NSMaxX(bRect) &&
           NSMaxY(aRect) >= NSMaxY(bRect);
}

/* A pointer is on the pixel below and to the right of its point, so without a flipped y axis the
   lower edge is outside and the upper one inside. */
BOOL NSMouseInRect(NSPoint aPoint, NSRect aRect, BOOL flipped)
{
    if (flipped)
        return NSPointInRect(aPoint, aRect);
    return aPoint.x >= NSMinX(aRect) && aPoint.x < NSMaxX(aRect) && aPoint.y > NSMinY(aRect) &&
           aPoint.y <= NSMaxY(aRect);
}

/* The slice gets all of the rectangle when that is not larger than `amount`. */
void NSDivideRect(NSRect inRect, NSRect *slice, NSRect *rem, CGFloat amount, NSRectEdge edge)
{
    BOOL const across = edge == NSRectEdgeMinX || edge == NSRectEdgeMaxX;
    CGFloat const all = across ? inRect.size.width : inRect.size.height;
    CGFloat const cut = fmin(fmax(amount, 0), fmax(all, 0));
    NSRect first = inRect, second = inRect;

    if (across) {
        first.size.width = cut;
        second.size.width = all - cut;
    }
    else {
        first.size.height = cut;
        second.size.height = all - cut;
    }
    if (edge == NSRectEdgeMinX)
        second.origin.x += cut;
    else if (edge == NSRectEdgeMinY)
        second.origin.y += cut;
    else if (edge == NSRectEdgeMaxX)
        first.origin.x += all - cut;
    else
        first.origin.y += all - cut;
    if (slice != NULL)
        *slice = first;
    if (rem != NULL)
        *rem = second;
}

BOOL NSEdgeInsetsEqual(NSEdgeInsets aInsets, NSEdgeInsets bInsets)
{
    return aInsets.top == bInsets.top && aInsets.left == bInsets.left &&
           aInsets.bottom == bInsets.bottom && aInsets.right == bInsets.right;
}

#pragma mark Whole numbers

enum { INWARD = 1 << 0, OUTWARD = 1 << 8, NEAREST = 1 << 16 };

/* `up` says which way inward is: to larger numbers for the lower edge. */
static CGFloat align(CGFloat value, unsigned ways, BOOL up, BOOL halfDown)
{
    if (ways == NEAREST)
        return halfDown ? ceil(value - 0.5) : floor(value + 0.5);
    return (ways == INWARD) == up ? ceil(value) : floor(value);
}

/* One axis, of which the options name two of the lower edge, the upper edge and the size. */
static BOOL alignAxis(unsigned lower, unsigned upper, unsigned size, BOOL halfDown, CGFloat *origin,
                      CGFloat *length)
{
    CGFloat const min = *origin, max = min + *length;
    CGFloat low = align(min, lower, YES, halfDown);
    CGFloat const high = align(max, upper, NO, halfDown);
    CGFloat const wide = align(*length, size, NO, NO);

    /* No bit, or one: a way for each at most. */
    if ((lower & (lower - 1)) != 0 || (upper & (upper - 1)) != 0 || (size & (size - 1)) != 0 ||
        (lower != 0) + (upper != 0) + (size != 0) != 2)
        return NO;
    if (lower == 0)
        low = high - wide;
    *length = size == 0 ? fmax(high - low, 0) : wide;
    *origin = low;
    return YES;
}

NSRect NSIntegralRectWithOptions(NSRect aRect, NSAlignmentOptions opts)
{
    enum { WAYS = INWARD | OUTWARD | NEAREST };
    BOOL const flipped = (opts & NSAlignRectFlipped) != 0;
    unsigned const bits = (unsigned)opts;

    if (!alignAxis(bits & WAYS, bits >> 2 & WAYS, bits >> 4 & WAYS, NO, &aRect.origin.x,
                   &aRect.size.width) ||
        !alignAxis(bits >> 1 & WAYS, bits >> 3 & WAYS, bits >> 5 & WAYS, flipped, &aRect.origin.y,
                   &aRect.size.height))
        _NSRaise(NSInvalidArgumentException,
                 @"*** NSIntegralRectWithOptions: the options %#llx do not give two of the edges "
                 @"and the size of each axis one way each",
                 (unsigned long long)opts);
    return aRect;
}

#pragma mark Texts

NSString *NSStringFromPoint(NSPoint aPoint)
{
    return [NSString stringWithFormat:@"{%.17g, %.17g}", aPoint.x, aPoint.y];
}

NSString *NSStringFromSize(NSSize aSize)
{
    return [NSString stringWithFormat:@"{%.17g, %.17g}", aSize.width, aSize.height];
}

NSString *NSStringFromRect(NSRect aRect)
{
    return [NSString stringWithFormat:@"{{%.17g, %.17g}, {%.17g, %.17g}}", aRect.origin.x,
                                      aRect.origin.y, aRect.size.width, aRect.size.height];
}

/* A digit, with a point and a sign before it or without. */
static BOOL beginsNumber(char const *text)
{
    text += *text == '+' || *text == '-';
    text += *text == '.';
    return isdigit((unsigned char)*text) != 0;
}

/* The first numbers in the text, 0 for one that is not there. */
static void scanNumbers(NSString *string, CGFloat *numbers, int count)
{
    char const *text = [string UTF8String];

    for (int i = 0; i < count; i++) {
        char *end = NULL;

        numbers[i] = 0;
        while (text != NULL && *text != '\0' && !beginsNumber(text))
            text++;
        if (text == NULL || *text == '\0')
            continue;
        numbers[i] = strtod_l(text, &end, NULL);
        text = end;
    }
}

NSPoint NSPointFromString(NSString *aString)
{
    CGFloat numbers[2];

    scanNumbers(aString, numbers, 2);
    return NSMakePoint(numbers[0], numbers[1]);
}

NSSize NSSizeFromString(NSString *aString)
{
    CGFloat numbers[2];

    scanNumbers(aString, numbers, 2);
    return NSMakeSize(numbers[0], numbers[1]);
}

NSRect NSRectFromString(NSString *aString)
{
    CGFloat numbers[4];

    scanNumbers(aString, numbers, 4);
    return NSMakeRect(numbers[0], numbers[1], numbers[2], numbers[3]);
}
