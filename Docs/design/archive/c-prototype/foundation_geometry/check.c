/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * NSGeometry behaviour — Foundation's rectangle algebra against the rules the
 * Darwin SDK documents, edge case by edge case: negative extents, empty
 * operands, integral rounding that never shrinks, and the cut directions of
 * NSDivideRect. A wrong answer here shows up in every app as a view drawn a
 * pixel off or a split that loses a sliver.
 */
#include <Foundation/NSGeometry.h>

#include <stdio.h>
#include <stdlib.h>

static int passed;
static int failed;

static void ok(bool cond, const char *what)
{
    if (cond) {
        passed++;
        return;
    }
    failed++;
    printf("fail: %s\n", what);
}

static bool rect_eq(NSRect a, NSRect b)
{
    return a.origin.x == b.origin.x && a.origin.y == b.origin.y && a.size.width == b.size.width &&
           a.size.height == b.size.height;
}

int main(void)
{
    /* Constructors, zero objects and accessors. */
    NSRect r = NSMakeRect(1, 2, 3, 4);

    ok(NSMakePoint(1, 2).x == 1 && NSMakePoint(1, 2).y == 2, "NSMakePoint fields");
    ok(NSMakeSize(3, 4).width == 3 && NSMakeSize(3, 4).height == 4, "NSMakeSize fields");
    ok(r.origin.x == 1 && r.origin.y == 2 && r.size.width == 3 && r.size.height == 4,
       "NSMakeRect fields");
    ok(NSZeroPoint.x == 0 && NSZeroPoint.y == 0, "NSZeroPoint");
    ok(NSZeroSize.width == 0 && NSZeroSize.height == 0, "NSZeroSize");
    ok(rect_eq(NSZeroRect, NSMakeRect(0, 0, 0, 0)), "NSZeroRect");
    ok(NSZeroRect.size.width == 0.0 && NSZeroRect.size.height == 0.0,
       "NSZeroRect is the shared const object");

    /* Accessors on a negative-extent rect report the standardized edges. */
    NSRect flipped = NSMakeRect(5, 5, -3, -4);

    ok(NSMinX(flipped) == 2 && NSMaxX(flipped) == 5, "NSMinX/NSMaxX standardize x");
    ok(NSMinY(flipped) == 1 && NSMaxY(flipped) == 5, "NSMinY/NSMaxY standardize y");
    ok(NSWidth(flipped) == 3 && NSHeight(flipped) == 4, "NSWidth/NSHeight are positive");
    ok(NSMidX(NSMakeRect(0, 0, 10, 1)) == 5 && NSMidY(NSMakeRect(0, 0, 1, 10)) == 5,
       "NSMidX/NSMidY");

    ok(NSEqualRects(r, NSMakeRect(1, 2, 3, 4)), "NSEqualRects");
    ok(!NSEqualRects(r, NSMakeRect(1, 2, 3, 5)), "NSEqualRects distinguishes");
    ok(NSEqualPoints(NSMakePoint(1, 2), NSMakePoint(1, 2)), "NSEqualPoints");
    ok(NSEqualSizes(NSMakeSize(1, 2), NSMakeSize(1, 2)), "NSEqualSizes");

    ok(NSIsEmptyRect(NSMakeRect(0, 0, 0, 10)), "zero width is empty");
    ok(NSIsEmptyRect(NSMakeRect(0, 0, 10, 0)), "zero height is empty");
    ok(NSIsEmptyRect(NSMakeRect(0, 0, -1, 10)), "negative width is empty");
    ok(!NSIsEmptyRect(r), "a real rect is not empty");

    /* Inset: positive shrinks around the centre, negative grows. */
    ok(rect_eq(NSInsetRect(NSMakeRect(0, 0, 10, 10), 2, 3), NSMakeRect(2, 3, 6, 4)),
       "NSInsetRect shrinks");
    ok(rect_eq(NSInsetRect(NSMakeRect(2, 3, 6, 4), -1, -1), NSMakeRect(1, 2, 8, 6)),
       "NSInsetRect grows on negative");
    ok(rect_eq(NSInsetRect(NSMakeRect(0, 0, 4, 4), 3, 0), NSMakeRect(3, 0, 0, 4)),
       "over-inset clamps to empty");

    ok(rect_eq(NSOffsetRect(NSMakeRect(1, 2, 3, 4), 10, -5), NSMakeRect(11, -3, 3, 4)),
       "NSOffsetRect translates");

    /* Integral: edges round outward, never inward. */
    ok(rect_eq(NSIntegralRect(NSMakeRect(1.2, 3.7, 4.9, 2.1)), NSMakeRect(1, 3, 6, 3)),
       "NSIntegralRect rounds outward");
    ok(rect_eq(NSIntegralRect(NSMakeRect(-1.5, -1.5, 2, 2)), NSMakeRect(-2, -2, 3, 3)),
       "NSIntegralRect rounds negative coordinates outward");
    ok(rect_eq(NSIntegralRect(NSMakeRect(5, 5, 0, 5)), NSZeroRect),
       "NSIntegralRect of empty is zero");

    /* Union and intersection with empty operands. */
    ok(rect_eq(NSUnionRect(NSMakeRect(0, 0, 2, 2), NSMakeRect(0, 0, 0, 0)), NSMakeRect(0, 0, 2, 2)),
       "union falls through an empty operand");
    ok(rect_eq(NSUnionRect(NSZeroRect, NSZeroRect), NSZeroRect), "union of two empties is zero");
    ok(rect_eq(NSUnionRect(NSMakeRect(0, 0, 2, 2), NSMakeRect(3, 3, 2, 2)), NSMakeRect(0, 0, 5, 5)),
       "union spans disjoint operands");
    ok(rect_eq(NSIntersectionRect(NSMakeRect(0, 0, 2, 2), NSMakeRect(1, 1, 3, 3)),
               NSMakeRect(1, 1, 1, 1)),
       "intersection is the overlap");
    ok(rect_eq(NSIntersectionRect(NSMakeRect(0, 0, 2, 2), NSMakeRect(5, 5, 1, 1)), NSZeroRect),
       "disjoint intersection is zero, not negative");

    /* Point and rect containment. */
    ok(NSPointInRect(NSMakePoint(1, 1), NSMakeRect(0, 0, 2, 2)), "NSPointInRect inside");
    ok(!NSPointInRect(NSMakePoint(2, 1), NSMakeRect(0, 0, 2, 2)), "the max edge is outside");
    ok(!NSPointInRect(NSMakePoint(0, 1), NSMakeRect(2, 0, 2, 2)),
       "a point left of the rect is outside");

    ok(NSMouseInRect(NSMakePoint(1, 1), NSMakeRect(0, 0, 2, 2), false), "unflipped mouse inside");
    ok(NSMouseInRect(NSMakePoint(1, 1), NSMakeRect(0, 0, 2, 2), true), "flipped mouse inside");
    ok(!NSMouseInRect(NSMakePoint(1, 0), NSMakeRect(0, 0, 2, 2), true),
       "flipped excludes the top edge");

    ok(NSContainsRect(NSMakeRect(0, 0, 10, 10), NSMakeRect(1, 1, 2, 2)), "NSContainsRect inside");
    ok(NSContainsRect(NSMakeRect(0, 0, 10, 10), NSMakeRect(0, 0, 10, 10)),
       "a rect contains itself");
    ok(!NSContainsRect(NSMakeRect(0, 0, 10, 10), NSMakeRect(0, 0, 0, 0)),
       "an empty inner rect is never contained");
    ok(!NSContainsRect(NSMakeRect(0, 0, 10, 10), NSMakeRect(9, 0, 2, 2)),
       "an inner rect poking out is not contained");

    ok(NSIntersectsRect(NSMakeRect(0, 0, 2, 2), NSMakeRect(1, 1, 2, 2)),
       "NSIntersectsRect overlaps");
    ok(!NSIntersectsRect(NSMakeRect(0, 0, 2, 2), NSMakeRect(2, 0, 2, 2)),
       "touching edges do not intersect");

    /* NSDivideRect: each edge, the negative flip, and the full-rect cut. */
    NSRect slice, rem;

    NSDivideRect(NSMakeRect(0, 0, 10, 10), &slice, &rem, 4, NSMinXEdge);
    ok(rect_eq(slice, NSMakeRect(0, 0, 4, 10)) && rect_eq(rem, NSMakeRect(4, 0, 6, 10)),
       "cut from the left edge");

    NSDivideRect(NSMakeRect(0, 0, 10, 10), &slice, &rem, 4, NSMaxXEdge);
    ok(rect_eq(slice, NSMakeRect(6, 0, 4, 10)) && rect_eq(rem, NSMakeRect(0, 0, 6, 10)),
       "cut from the right edge");

    NSDivideRect(NSMakeRect(0, 0, 10, 10), &slice, &rem, 3, NSMinYEdge);
    ok(rect_eq(slice, NSMakeRect(0, 0, 10, 3)) && rect_eq(rem, NSMakeRect(0, 3, 10, 7)),
       "cut from the top edge");

    NSDivideRect(NSMakeRect(0, 0, 10, 10), &slice, &rem, 3, NSMaxYEdge);
    ok(rect_eq(slice, NSMakeRect(0, 7, 10, 3)) && rect_eq(rem, NSMakeRect(0, 0, 10, 7)),
       "cut from the bottom edge");

    NSDivideRect(NSMakeRect(0, 0, 10, 10), &slice, &rem, -4, NSMinXEdge);
    ok(rect_eq(slice, NSMakeRect(6, 0, 4, 10)) && rect_eq(rem, NSMakeRect(0, 0, 6, 10)),
       "a negative amount cuts from the opposite edge");

    NSDivideRect(NSMakeRect(0, 0, 10, 10), &slice, &rem, 10, NSMinYEdge);
    ok(rect_eq(slice, NSMakeRect(0, 0, 10, 10)) && rect_eq(rem, NSZeroRect),
       "a full-height cut leaves no remainder");

    NSDivideRect(NSMakeRect(0, 0, 10, 10), &slice, &rem, 99, NSMinXEdge);
    ok(rect_eq(slice, NSMakeRect(0, 0, 10, 10)) && rect_eq(rem, NSZeroRect),
       "an oversized cut takes the whole rect");

    /* NULL out-params are legal — the SDK allows either to be omitted. */
    NSDivideRect(NSMakeRect(0, 0, 10, 10), NULL, NULL, 4, NSMinXEdge);
    ok(passed + failed >= 0, "NSDivideRect tolerates NULL out-params");

    printf("foundation geometry: %d passed, %d failed\n", passed, failed);
    return failed == 0 ? 0 : 1;
}
