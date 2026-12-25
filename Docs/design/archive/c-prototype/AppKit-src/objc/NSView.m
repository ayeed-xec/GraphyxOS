/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#import <AppKit/NSView.h>

#include "../../src/Bridge.h"
#import "ObjectPrivate.h"

@implementation NSView

- (void *)implementation
{
    return _impl;
}

- (instancetype)initWithFrame:(CGRect)frame
{
    self = [super init];
    if (self == nil)
        return nil;
    _impl = bridge_view_create(frame);
    if (_impl == NULL) {
        [self release];
        return nil;
    }
    _ownsImpl = 1;
    /* The C tree hands back parent, hit and indexed subviews as C pointers; the
     * reverse map is how each one is found again as the object it belongs to. */
    bridge_view_set_object(_impl, self);
    return self;
}

- (instancetype)adoptImpl:(void *)impl
{
    self = [super init];
    if (self == nil || impl == NULL) {
        if (self != nil)
            [self release];
        return nil;
    }
    _impl = impl;
    _ownsImpl = 0;
    bridge_view_set_object(impl, self);
    return self;
}

+ (instancetype)viewWithFrame:(CGRect)frame
{
    return [[[self alloc] initWithFrame:frame] autorelease];
}

- (void)dealloc
{
    if (_impl != NULL && _ownsImpl) {
        bridge_view_release(_impl);
    }
    _impl = NULL;
    [super dealloc];
}

- (CGRect)frame
{
    return bridge_view_frame(_impl);
}

- (void)setFrame:(CGRect)frame
{
    bridge_view_set_frame(_impl, frame);
}

- (CGRect)bounds
{
    return bridge_view_bounds(_impl);
}

- (CGRect)frameInWindow
{
    return bridge_view_frame_in_window(_impl);
}

- (void)addSubview:(NSView *)view
{
    if (view == nil)
        return;
    bridge_view_add_subview(_impl, [view implementation]);
    view->_superviewRef = self;
}

- (void)removeFromSuperview
{
    bridge_view_remove_from_superview(_impl);
    _superviewRef = nil;
}

- (NSView *)superview
{
    if (_superviewRef != nil)
        return _superviewRef;
    return (NSView *)bridge_view_object(bridge_view_superview(_impl));
}

- (NSUInteger)subviewCount
{
    return (NSUInteger)bridge_view_subview_count(_impl);
}

- (NSView *)subviewAtIndex:(NSUInteger)index
{
    return (NSView *)bridge_view_object(bridge_view_subview_at(_impl, (size_t)index));
}

- (BOOL)isHidden
{
    return bridge_view_is_hidden(_impl) ? YES : NO;
}

- (void)setHidden:(BOOL)hidden
{
    bridge_view_set_hidden(_impl, hidden != NO);
}

- (BOOL)needsDisplay
{
    return bridge_view_needs_display(_impl) ? YES : NO;
}

- (void)setNeedsDisplay:(BOOL)needed
{
    bridge_view_set_needs_display(_impl, needed != NO);
}

- (void)setBackgroundColorRed:(CGFloat)red
                        green:(CGFloat)green
                         blue:(CGFloat)blue
                        alpha:(CGFloat)alpha
{
    bridge_view_set_background(_impl, red, green, blue, alpha);
}

- (NSView *)hitTest:(CGPoint)point
{
    return (NSView *)bridge_view_object(bridge_view_hit_test(_impl, point));
}

- (BOOL)acceptsFirstResponder
{
    return YES;
}

@end
