/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * NSResponder, and the root class every AppKit object inherits from.
 *
 * NSObject itself belongs to the Objective-C runtime, not to AppKit: Darwin
 * declares it in <objc/NSObject.h> and implements it in libobjc, and on GRAPHYX
 * it arrives with objc4. It is declared here with its isa ivar because a root
 * class declared without ivars puts every subclass ivar at offset 0 over the
 * class pointer -- the object's own class is then read from the first ivar, and
 * the first message send after that reads whatever was stored there.
 */
#ifndef APPKIT_NSRESPONDER_H
#define APPKIT_NSRESPONDER_H

#include <CoreGraphics/CoreGraphics.h>
#include <objc/objc.h>

__attribute__((objc_root_class))
@interface NSObject {
    Class isa;
}
+ (id)alloc;
+ (Class)class;
- (id)init;
- (id)retain;
- (oneway void)release;
- (id)autorelease;
- (void)dealloc;
- (Class)class;
- (BOOL)isKindOfClass:(Class)cls;
@end

@interface NSResponder : NSObject {
    NSResponder *_nextResponder;
}

/* The next object in the responder chain. AppKit installs the window and its
 * content view on this chain; the view tree itself lives in the C core, so this
 * pointer is the only chain link AppKit owns. */
- (NSResponder *)nextResponder;
- (void)setNextResponder:(NSResponder *)responder;

/* Darwin answers NO here and lets NSView and NSWindow override it. */
- (BOOL)acceptsFirstResponder;

@end

#endif /* APPKIT_NSRESPONDER_H */
