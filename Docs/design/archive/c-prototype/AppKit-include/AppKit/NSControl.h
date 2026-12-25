/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * NSControl and NSButton.
 *
 * Target-action is dispatched on this side: the C core's control state machine
 * holds an enabled flag, a title, a state and a click, and a click is delivered
 * to an Objective-C target as a selector. The C core's action slot is a C
 * function pointer with no knowledge of classes, so the class keeps the target
 * and the selector and the core keeps only "the control was activated".
 *
 * NSString and NSButtonType arrive with Foundation and replace the UTF-8 title
 * and the NSInteger type; the names here say so rather than pretending.
 */
#ifndef APPKIT_NSCONTROL_H
#define APPKIT_NSCONTROL_H

#import <AppKit/NSView.h>

@interface NSControl : NSView {
    id _target;
    SEL _action;
}

- (void)setTarget:(id)target;
- (id)target;
- (void)setAction:(SEL)action;
- (SEL)action;

/* Sends the action to the target. Darwin's -sendAction:to: goes through
 * NSApplication so a nil target can be resolved up the responder chain; that
 * resolution belongs with the chain, so this one sends only where it is told. */
- (void)sendAction:(SEL)action to:(id)target;

@end

@interface NSButton : NSControl

+ (instancetype)buttonWithTitleUTF8:(const char *)title frame:(CGRect)frame;
- (instancetype)initWithTitleUTF8:(const char *)title frame:(CGRect)frame;

- (const char *)titleUTF8;
- (void)setTitleUTF8:(const char *)title;

/* Darwin's NSButtonTypeSwitch is 3 and is the checkbox; the type is a number
 * here only until NSButtonType exists. */
- (NSInteger)state;
- (void)setState:(NSInteger)state;
- (void)setButtonType:(NSInteger)type;

- (BOOL)isEnabled;
- (void)setEnabled:(BOOL)enabled;

@end

#endif /* APPKIT_NSCONTROL_H */
