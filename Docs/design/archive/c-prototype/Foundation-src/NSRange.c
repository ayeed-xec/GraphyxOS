/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#include <Foundation/NSRange.h>

/*
 * The intersection rule the Darwin SDK documents: ranges that do not overlap
 * yield {NSNotFound, 0}. Overlap is measured with unsigned arithmetic only —
 * a location at NSNotFound is an empty range by definition, and one operand
 * at NSNotFound must fall through to the no-overlap answer rather than wrap
 * into a huge intersection.
 */
NSRange NSIntersectionRange(NSRange a, NSRange b)
{
    NSRange empty = {NSNotFound, 0};
    NSUInteger max_start, min_end;

    if (a.length == 0 || b.length == 0) {
        return empty;
    }
    if (a.location == NSNotFound || b.location == NSNotFound) {
        return empty;
    }

    max_start = a.location < b.location ? b.location : a.location;
    min_end = NSMaxRange(a) < NSMaxRange(b) ? NSMaxRange(a) : NSMaxRange(b);
    if (max_start >= min_end) {
        return empty;
    }
    return NSMakeRange(max_start, min_end - max_start);
}

/*
 * The union spans both ranges end to end; it is the smallest range containing
 * both, so a gap between the operands is spanned, not skipped — the SDK
 * documents the spanning behaviour for NSUnionRange.
 */
NSRange NSUnionRange(NSRange a, NSRange b)
{
    NSUInteger min_start, max_end;

    if (a.length == 0 && a.location == NSNotFound) {
        return b;
    }
    if (b.length == 0 && b.location == NSNotFound) {
        return a;
    }
    if (a.length == 0) {
        return NSMakeRange(a.location < b.location ? a.location : b.location, 0);
    }
    if (b.length == 0) {
        return NSMakeRange(b.location < a.location ? b.location : a.location, 0);
    }

    min_start = a.location < b.location ? a.location : b.location;
    max_end = NSMaxRange(a) > NSMaxRange(b) ? NSMaxRange(a) : NSMaxRange(b);
    return NSMakeRange(min_start, max_end - min_start);
}
