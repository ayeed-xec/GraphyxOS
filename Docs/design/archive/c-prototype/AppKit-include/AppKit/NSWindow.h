/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * NSWindow.
 *
 * A window owns one C window object: the frame, the titlebar, the content view
 * and the compositor's idea of which window is key all live there
 * (Frameworks/AppKit/src/NSWindow.c). The class holds the C handle and the
 * content view's Objective-C side, so a view put in a window through -setContentView:
 * is the same object the C core believes it holds.
 *
 * The title crosses the seam as UTF-8 because NSString belongs to Foundation and
 * Foundation's string substrate is still landing; -initWithContentRect:title:
 * takes its place as soon as it does.
 */
#ifndef APPKIT_NSWINDOW_H
#define APPKIT_NSWINDOW_H

#import <AppKit/NSResponder.h>
#include <CoreGraphics/CoreGraphics.h>

@class NSView;

@interface NSWindow : NSResponder {
    void *_impl;
    NSView *_contentView;
}

- (instancetype)initWithContentRect:(CGRect)rect titleUTF8:(const char *)title;

- (CGRect)frame;
- (void)setFrame:(CGRect)frame;
- (const char *)titleUTF8;
- (void)setTitleUTF8:(const char *)title;

/* The content view is created with the window and is replaced, never adopted:
 * buying a window from nothing and then finding out it has no view to draw in
 * would make every application's first line conditional. */
- (NSView *)contentView;
- (void)setContentView:(NSView *)view;

- (void)makeKeyAndOrderFront:(id)sender;
- (void)orderOut:(id)sender;
- (BOOL)isVisible;
- (void)close;

/* Height of the titlebar in points: the difference between a window's frame and
 * its content rect. A constant of the window server, so it is asked, not assumed. */
+ (CGFloat)titlebarHeight;

@end

#endif /* APPKIT_NSWINDOW_H */
