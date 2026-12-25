/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * Foundation — the constants the census says apps link against first.
 *
 * This header carries the part of cut B-F1 (Docs/design/15-foundation.md §5)
 * that needs no string substrate: NSEdgeInsets is four CGFloats, so its zero
 * value is a struct object and its two functions are code. Every other B-F1
 * constant — NSKeyedArchiveRootObjectKey, NSDebugDescriptionErrorKey,
 * NSFileImmutable, the NSURLError keys, NSProcessInfoThermalStateDidChange —
 * is an `NSString *const`, and cannot land before CoreFoundation's CFString and
 * the NSString bridge exist. A constant pointing at memory that is not an
 * object makes an app crash rather than fail to link, which is why doc 15
 * orders B-F1 after the CF/string substrate.
 *
 * CGFloat comes from CoreGraphics, the way the Darwin SDK declares these
 * insets; the census puts both symbols in Foundation's dylib, so the tree puts
 * them here.
 */
#ifndef FOUNDATION_H
#define FOUNDATION_H

#include <stdbool.h>

#include <CoreGraphics/CoreGraphics.h>
#include <Foundation/NSGeometry.h>
#include <Foundation/NSRange.h>
#include <Foundation/NSString.h>

typedef struct NSEdgeInsets {
    CGFloat top;
    CGFloat left;
    CGFloat bottom;
    CGFloat right;
} NSEdgeInsets;

extern const NSEdgeInsets NSEdgeInsetsZero;

NSEdgeInsets NSEdgeInsetsMake(CGFloat top, CGFloat left, CGFloat bottom, CGFloat right);
bool NSEdgeInsetsEqual(NSEdgeInsets a, NSEdgeInsets b);

#endif /* FOUNDATION_H */
