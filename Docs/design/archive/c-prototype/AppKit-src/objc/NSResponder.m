/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#import <AppKit/NSResponder.h>

/*
 * NSObject is declared but not implemented here: its alloc, init, retain,
 * release and dealloc are the runtime's (libobjc's on this host, objc4's on
 * GRAPHYX), and a second class of the same name in our object files would
 * collide with it at load time. A subclass's [super dealloc] reaches the
 * runtime's implementation because that is the class it inherits from.
 */

@implementation NSResponder

- (NSResponder *)nextResponder
{
    return _nextResponder;
}

- (void)setNextResponder:(NSResponder *)responder
{
    _nextResponder = responder;
}

- (BOOL)acceptsFirstResponder
{
    return NO;
}

@end
