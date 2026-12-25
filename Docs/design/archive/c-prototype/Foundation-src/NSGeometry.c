/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#include <Foundation/NSGeometry.h>

#include <System/surface.h>

/*
 * The zero-value objects. A const struct object with external linkage is what
 * the Darwin SDK ships these as, so a caller that takes their address (an
 * NSRect *, passed to a setter) sees one shared object, not a fresh temporary.
 */
const NSPoint NSZeroPoint = {0.0, 0.0};
const NSSize NSZeroSize = {0.0, 0.0};
const NSRect NSZeroRect = {{0.0, 0.0}, {0.0, 0.0}};

NSRect NSOffsetRect(NSRect aRect, CGFloat dX, CGFloat dY)
{
    return CGRectOffset(aRect, dX, dY);
}

NSRect NSInsetRect(NSRect aRect, CGFloat dX, CGFloat dY)
{
    return CGRectInset(aRect, dX, dY);
}

/*
 * NSIntegralRect rounds every edge outward to the next whole coordinate —
 * minX down, maxX up — so the result covers everything the operand covered
 * and draws without half-pixel seams. An empty operand has no extent to
 * round, and returns the zero rect rather than a signed-zero shell.
 */
NSRect NSIntegralRect(NSRect aRect)
{
    CGFloat minX, minY, maxX, maxY;

    if (NSIsEmptyRect(aRect)) {
        return NSZeroRect;
    }

    minX = floor(NSMinX(aRect));
    minY = floor(NSMinY(aRect));
    maxX = ceil(NSMaxX(aRect));
    maxY = ceil(NSMaxY(aRect));
    return NSMakeRect(minX, minY, maxX - minX, maxY - minY);
}

/*
 * The union spans both operands. An empty operand carries no extent, so it
 * falls through to the other rect unchanged — including the case where both
 * are empty, which is the zero rect. This is Foundation's documented rule,
 * not CG's: CGRectUnion of two empty operands returns the second operand,
 * while the NS layer promises the zero rect for a union that contains
 * nothing.
 */
NSRect NSUnionRect(NSRect aRect, NSRect bRect)
{
    if (NSIsEmptyRect(aRect) && NSIsEmptyRect(bRect)) {
        return NSZeroRect;
    }
    return CGRectUnion(aRect, bRect);
}

/*
 * The intersection is the overlap, or the zero rect when the operands do not
 * overlap — the NS layer never hands back a negative-extent rect for "no
 * overlap", and CG's null-rect spelling is not part of the NS surface.
 */
NSRect NSIntersectionRect(NSRect aRect, NSRect bRect)
{
    return CGRectIntersection(aRect, bRect);
}

bool NSPointInRect(NSPoint aPoint, NSRect aRect)
{
    return CGRectContainsPoint(aRect, aPoint);
}

/*
 * NSMouseInRect is the same test with one extra rule for flipped
 * coordinates: in a flipped view the mouse reports its position one pixel
 * below where an unflipped test looks for it, so the inclusive bottom edge
 * moves to the top. A flipped rect's y range is therefore open at the bottom
 * and closed at the top instead of the other way round.
 */
bool NSMouseInRect(NSPoint aPoint, NSRect aRect, bool flipped)
{
    CGRect s = CGRectStandardize(aRect);

    if (flipped) {
        return aPoint.x >= s.origin.x && aPoint.x < CGRectGetMaxX(s) && aPoint.y > s.origin.y &&
               aPoint.y <= CGRectGetMaxY(s);
    }
    return NSPointInRect(aPoint, aRect);
}

/*
 * NSContainsRect asks whether aRect encloses bRect entirely. A degenerate
 * inner rect encloses no extent, so the answer is false even when the outer
 * rect would cover it — the SDK documents the empty inner rect as never
 * contained.
 */
bool NSContainsRect(NSRect aRect, NSRect bRect)
{
    if (NSIsEmptyRect(bRect)) {
        return false;
    }
    return CGRectContainsRect(aRect, bRect);
}

bool NSIntersectsRect(NSRect aRect, NSRect bRect)
{
    return !CGRectIsEmpty(CGRectIntersection(aRect, bRect));
}

/*
 * NSDivideRect cuts inRect into slice — the amount-wide band cut from edge —
 * and remainder — everything left. A negative amount is read as a cut of
 * |amount| from the *opposite* edge, so a negative height from NSMinYEdge
 * slices from the bottom, and the remainder keeps its own origin either way.
 * An amount at or beyond the edge's dimension takes the whole rect, leaving
 * the zero rect as the remainder, because there is nothing left to divide.
 */
void NSDivideRect(NSRect inRect, NSRect *slice, NSRect *remainder, CGFloat amount, NSRectEdge edge)
{
    CGFloat width, height;

    inRect = CGRectStandardize(inRect);
    width = CGRectGetWidth(inRect);
    height = CGRectGetHeight(inRect);

    if (amount < 0) {
        amount = -amount;
        edge = (NSRectEdge)(edge ^ 2); /* MinXEdge<->MaxXEdge, MinYEdge<->MaxYEdge */
    }

    if ((edge == NSMinXEdge || edge == NSMaxXEdge) && amount >= width) {
        if (slice != NULL) {
            *slice = inRect;
        }
        if (remainder != NULL) {
            *remainder = NSZeroRect;
        }
        return;
    }
    if ((edge == NSMinYEdge || edge == NSMaxYEdge) && amount >= height) {
        if (slice != NULL) {
            *slice = inRect;
        }
        if (remainder != NULL) {
            *remainder = NSZeroRect;
        }
        return;
    }

    switch (edge) {
    case NSMinXEdge:
        if (slice != NULL) {
            *slice = NSMakeRect(NSMinX(inRect), NSMinY(inRect), amount, height);
        }
        if (remainder != NULL) {
            *remainder =
                NSMakeRect(NSMinX(inRect) + amount, NSMinY(inRect), width - amount, height);
        }
        break;
    case NSMaxXEdge:
        if (slice != NULL) {
            *slice = NSMakeRect(NSMaxX(inRect) - amount, NSMinY(inRect), amount, height);
        }
        if (remainder != NULL) {
            *remainder = NSMakeRect(NSMinX(inRect), NSMinY(inRect), width - amount, height);
        }
        break;
    case NSMinYEdge:
        if (slice != NULL) {
            *slice = NSMakeRect(NSMinX(inRect), NSMinY(inRect), width, amount);
        }
        if (remainder != NULL) {
            *remainder =
                NSMakeRect(NSMinX(inRect), NSMinY(inRect) + amount, width, height - amount);
        }
        break;
    case NSMaxYEdge:
        if (slice != NULL) {
            *slice = NSMakeRect(NSMinX(inRect), NSMaxY(inRect) - amount, width, amount);
        }
        if (remainder != NULL) {
            *remainder = NSMakeRect(NSMinX(inRect), NSMinY(inRect), width, height - amount);
        }
        break;
    }
}
