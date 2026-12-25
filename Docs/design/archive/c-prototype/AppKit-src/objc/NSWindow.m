/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#import <AppKit/NSView.h>
#import <AppKit/NSWindow.h>

#include "../../src/Bridge.h"
#import "ObjectPrivate.h"

@implementation NSWindow

- (void *)implementation
{
    return _impl;
}

- (instancetype)initWithContentRect:(CGRect)rect titleUTF8:(const char *)title
{
    self = [super init];
    if (self == nil)
        return nil;
    _impl = bridge_window_create(rect, title != NULL ? title : "");
    if (_impl == NULL) {
        [self release];
        return nil;
    }
    bridge_window_set_object(_impl, self);
    /* The window's content view is the core's, adopted here rather than made:
     * creating a second one would leave the core drawing into a view no object
     * in the application points at. */
    _contentView = [[NSView alloc] adoptImpl:bridge_window_content_view(_impl)];
    return self;
}

- (void)dealloc
{
    if (_impl != NULL) {
        bridge_window_release(_impl);
        _impl = NULL;
    }
    [super dealloc];
}

- (CGRect)frame
{
    return bridge_window_frame(_impl);
}

- (void)setFrame:(CGRect)frame
{
    bridge_window_set_frame(_impl, frame);
}

- (const char *)titleUTF8
{
    return bridge_window_title(_impl);
}

- (void)setTitleUTF8:(const char *)title
{
    if (title != NULL)
        bridge_window_set_title(_impl, title);
}

- (NSView *)contentView
{
    return _contentView;
}

- (void)setContentView:(NSView *)view
{
    _contentView = view;
    bridge_window_set_content_view(_impl, view != nil ? [view implementation] : NULL);
}

- (void)makeKeyAndOrderFront:(id)sender
{
    (void)sender;
    bridge_window_make_key_and_order_front(_impl);
}

- (void)orderOut:(id)sender
{
    (void)sender;
    bridge_window_order_out(_impl);
}

- (BOOL)isVisible
{
    return bridge_window_is_visible(_impl) ? YES : NO;
}

- (void)close
{
    bridge_window_close(_impl);
}

+ (CGFloat)titlebarHeight
{
    return bridge_window_titlebar_height();
}

@end
