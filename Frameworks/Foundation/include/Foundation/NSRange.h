/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#ifndef FOUNDATION_NSRANGE_H
#define FOUNDATION_NSRANGE_H

#include <Foundation/NSObjCRuntime.h>

NS_ASSUME_NONNULL_BEGIN

@class NSString;

typedef struct _NSRange {
    NSUInteger location;
    NSUInteger length;
} NSRange;

typedef NSRange *NSRangePointer;

static inline NSRange NSMakeRange(NSUInteger loc, NSUInteger len) NS_AVAILABLE_MAC(10.0)
{
    NSRange r;
    r.location = loc;
    r.length = len;
    return r;
}

static inline NSUInteger NSMaxRange(NSRange range) NS_AVAILABLE_MAC(10.0)
{
    return range.location + range.length;
}

static inline BOOL NSLocationInRange(NSUInteger loc, NSRange range) NS_AVAILABLE_MAC(10.0)
{
    return loc >= range.location && loc - range.location < range.length;
}

static inline BOOL NSEqualRanges(NSRange range1, NSRange range2) NS_AVAILABLE_MAC(10.0)
{
    return range1.location == range2.location && range1.length == range2.length;
}

FOUNDATION_EXPORT NSRange NSUnionRange(NSRange range1, NSRange range2);
FOUNDATION_EXPORT NSRange NSIntersectionRange(NSRange range1, NSRange range2);
FOUNDATION_EXPORT NSString *NSStringFromRange(NSRange range);
FOUNDATION_EXPORT NSRange NSRangeFromString(NSString *string);

NS_ASSUME_NONNULL_END

#endif
