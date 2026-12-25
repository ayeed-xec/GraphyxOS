/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * The C object behind an AppKit object, for AppKit's own implementation files.
 *
 * Ivars are @protected the way Darwin declares them, so a class cannot reach
 * into another class's ivars and neither can this tree: -implementation is the one
 * opening, it is declared in a header that is not installed, and nothing outside
 * Frameworks/AppKit/src/objc includes it.
 */
#ifndef APPKIT_OBJECT_PRIVATE_H
#define APPKIT_OBJECT_PRIVATE_H

#import <AppKit/NSView.h>
#import <AppKit/NSWindow.h>

@interface NSView (Private)
- (void *)implementation;
/* Wraps a C view the receiver does not own: the window's content view, which
 * the C window created and will release. */
- (instancetype)adoptImpl:(void *)impl;
@end

@interface NSWindow (Private)
- (void *)implementation;
@end

#endif /* APPKIT_OBJECT_PRIVATE_H */
