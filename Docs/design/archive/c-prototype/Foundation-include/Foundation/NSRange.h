/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * NSRange — a location and a length, the type every collection and string
 * API shares. The Darwin SDK defines the struct in theFoundation's public
 * surface with four functions; the same four live here with the same
 * semantics:
 *
 * - NSMakeRange, NSMaxRange, NSLocationInRange are arithmetic and total.
 * - NSEqualRanges compares both fields exactly.
 * - NSIntersectionRange is the one with documented subtlety: two ranges that
 *   do not overlap produce {NSNotFound, 0}, and an empty range produced by
 *   touching ends produces {location, 0}. Callers test
 *   NSLocationInRange(NSMaxRange(a), b) rather than eyeball the struct.
 *
 * NSNotFound is defined here rather than in a header of its own because every
 * other range-taking API names it; it is `NSMaxRange`-safe: a range whose
 * location is NSNotFound has length 0 and contains nothing.
 */
#ifndef FOUNDATION_NSSTRING_RANGE_H
#define FOUNDATION_NSSTRING_RANGE_H

#include <CoreGraphics/CoreGraphics.h>

typedef struct NSRange {
    NSUInteger location;
    NSUInteger length;
} NSRange;

typedef NSRange *NSRangePointer;

enum { NSNotFound = (NSUInteger)-1 };

static inline NSRange NSMakeRange(NSUInteger location, NSUInteger length)
{
    NSRange range;

    range.location = location;
    range.length = length;
    return range;
}

static inline NSUInteger NSMaxRange(NSRange range)
{
    /* NSNotFound + 0 == NSNotFound, so an empty not-found range survives
       round-tripping through Max; the overflow is defined for unsigned. */
    return range.location + range.length;
}

static inline bool NSLocationInRange(NSUInteger location, NSRange range)
{
    return location >= range.location && location - range.location < range.length;
}

static inline bool NSEqualRanges(NSRange a, NSRange b)
{
    return a.location == b.location && a.length == b.length;
}

NSRange NSIntersectionRange(NSRange a, NSRange b);
NSRange NSUnionRange(NSRange a, NSRange b);

#endif /* FOUNDATION_NSSTRING_RANGE_H */
