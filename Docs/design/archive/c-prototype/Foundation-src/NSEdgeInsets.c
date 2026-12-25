/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#include <Foundation/Foundation.h>

/*
 * NSEdgeInsetsEqual compares the four fields exactly. The Darwin SDK documents
 * it as an equality test, not an approximate one: a layout pass asks whether the
 * insets changed, and a fuzzy answer would re-lay out on every pass.
 */
const NSEdgeInsets NSEdgeInsetsZero = {0, 0, 0, 0};

NSEdgeInsets NSEdgeInsetsMake(CGFloat top, CGFloat left, CGFloat bottom, CGFloat right)
{
    NSEdgeInsets insets;

    insets.top = top;
    insets.left = left;
    insets.bottom = bottom;
    insets.right = right;
    return insets;
}

bool NSEdgeInsetsEqual(NSEdgeInsets a, NSEdgeInsets b)
{
    return a.top == b.top && a.left == b.left && a.bottom == b.bottom && a.right == b.right;
}
