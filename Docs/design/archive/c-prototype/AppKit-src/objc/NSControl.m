/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#import <AppKit/NSControl.h>

#include "../../src/Bridge.h"

#include <objc/message.h>

@implementation NSControl

- (void)setTarget:(id)target
{
    _target = target;
}

- (id)target
{
    return _target;
}

- (void)setAction:(SEL)action
{
    _action = action;
}

- (SEL)action
{
    return _action;
}

- (void)sendAction:(SEL)action to:(id)target
{
    if (target != nil && action != NULL)
        ((void (*)(id, SEL, id))objc_msgSend)(target, action, self);
}

@end

@implementation NSButton

+ (instancetype)buttonWithTitleUTF8:(const char *)title frame:(CGRect)frame
{
    return [[[self alloc] initWithTitleUTF8:title frame:frame] autorelease];
}

- (instancetype)initWithTitleUTF8:(const char *)title frame:(CGRect)frame
{
    self = [super initWithFrame:frame];
    if (self == nil)
        return nil;
    /* The core makes the button half of the control and its view half in one
     * object; adopting its view here would mean two C views for one button. */
    void *button = bridge_button_create(frame, title != NULL ? title : "");
    if (button == NULL) {
        [self release];
        return nil;
    }
    bridge_view_release(self->_impl);
    self->_impl = button;
    bridge_view_set_object(button, self);
    return self;
}

- (const char *)titleUTF8
{
    return bridge_button_title(_impl);
}

- (void)setTitleUTF8:(const char *)title
{
    if (title != NULL)
        bridge_button_set_title(_impl, title);
}

- (NSInteger)state
{
    return bridge_button_get_state(_impl) ? 1 : 0;
}

- (void)setState:(NSInteger)state
{
    bridge_button_set_state(_impl, state != 0);
}

- (void)setButtonType:(NSInteger)type
{
    /* 3 is Darwin's NSButtonTypeSwitch, the checkbox. */
    bridge_button_set_checkbox(_impl, type == 3);
}

- (BOOL)isEnabled
{
    return bridge_button_is_enabled(_impl) ? YES : NO;
}

- (void)setEnabled:(BOOL)enabled
{
    bridge_button_set_enabled(_impl, enabled != NO);
}

@end
