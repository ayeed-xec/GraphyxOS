/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * NSView.
 *
 * A view is an Objective-C object that owns one C object: the view tree,
 * layout, drawing and hit testing are the C core's (Frameworks/AppKit/src/
 * NSView.c) and the class is the handle an application sends messages to. The
 * C object outlives every message but is released in -dealloc and nowhere else.
 *
 * Two Darwin spellings are deliberately absent until Foundation lands, and the
 * comments here are the promise that they come back rather than a permanent
 * divergence: -subviews returns an NSArray (today: -subviewCount and
 * -subviewAtIndex:), and -backgroundColor takes an NSColor (today:
 * -setBackgroundColorRed:green:blue:alpha:).
 */
#ifndef APPKIT_NSVIEW_H
#define APPKIT_NSVIEW_H

#import <AppKit/NSResponder.h>
#include <CoreGraphics/CoreGraphics.h>

#include <stddef.h>

@interface NSView : NSResponder {
    void *_impl;
    NSView *_superviewRef;
    /* 1 when -init made the C view and dealloc releases it; 0 for a view
     * adopted from a window, whose C object the window owns. */
    char _ownsImpl;
}

/* Darwin's designated initialiser, and the convenience constructor beside it. */
- (instancetype)initWithFrame:(CGRect)frame;
+ (instancetype)viewWithFrame:(CGRect)frame;

/* Geometry. -bounds is the view's own coordinate space; -frameInWindow walks
 * the tree through the C core, which is the only place the walk is correct. */
- (CGRect)frame;
- (void)setFrame:(CGRect)frame;
- (CGRect)bounds;
- (CGRect)frameInWindow;

/* The view tree. -subviews becomes NSArray-returning when Foundation lands. */
- (void)addSubview:(NSView *)view;
- (void)removeFromSuperview;
- (NSView *)superview;
- (NSUInteger)subviewCount;
- (NSView *)subviewAtIndex:(NSUInteger)index;

/* Redraw and visibility. */
- (BOOL)isHidden;
- (void)setHidden:(BOOL)hidden;
- (BOOL)needsDisplay;
- (void)setNeedsDisplay:(BOOL)needed;
- (void)setBackgroundColorRed:(CGFloat)red
                        green:(CGFloat)green
                         blue:(CGFloat)blue
                        alpha:(CGFloat)alpha;

/* Hit testing: the point is in the receiver's own coordinates, as in Darwin. */
- (NSView *)hitTest:(CGPoint)point;

@end

#endif /* APPKIT_NSVIEW_H */
