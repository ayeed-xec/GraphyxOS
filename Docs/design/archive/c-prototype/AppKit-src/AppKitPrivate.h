/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/* Shared layout of the AppKit objects: not installed, not exported. */
#ifndef APP_KIT_PRIVATE_H
#define APP_KIT_PRIVATE_H

#include <AppKit/AppKit.h>

typedef enum NSControlKind {
    NSControlKindNone = 0,
    NSControlKindButton,
    NSControlKindTextField,
    NSControlKindSlider,
    NSControlKindProgress,
    NSControlKindLabel,
} NSControlKind;

#define NS_TEXT_CAPACITY 256

typedef struct NSControlState {
    NSControlKind kind;
    void *target;
    NSControlAction action;

    /* button */
    char title[NS_TEXT_CAPACITY];
    bool checkbox;
    bool on;
    bool enabled;
    bool pressed;

    /* text field */
    char text[NS_TEXT_CAPACITY];
    char placeholder[128];
    bool focused;
    size_t cursor;

    /* slider, progress */
    CGFloat minimum;
    CGFloat maximum;
    CGFloat value;

    /* label */
    CGFloat fontSize;
    NSColorRef color;

    NSFontRef font;
} NSControlState;

struct View {
    CGRect frame;
    NSView *superview;
    NSView **subviews;
    size_t subviewCount;
    size_t subviewCapacity;
    bool hidden;
    bool needsDisplay;
    NSColorRef background;
    NSViewDrawFunc draw;
    void *drawInfo;
    NSControlState *control;

    /* Bridge.c's DrawFunc box; bridge_view_release frees it. */
    void *drawBridge;

    /* The Objective-C NSView that owns this object, or NULL. Not owned. */
    void *object;
};

struct Event {
    NSEventType type;
    CGPoint location;
    uint16_t keyCode;
    char characters[16];
};

struct Window {
    CGRect frame;
    char title[128];
    bool visible;
    NSView *contentView;
    NSView *firstResponder;
    NSView *mouseDownView;

    /* The Objective-C NSWindow that owns this object, or NULL. Not owned. */
    void *object;
};

struct Application {
    NSApplicationDelegate delegate;
    NSWindow **windows;
    size_t windowCount;
    size_t windowCapacity;
    NSEvent **events;
    size_t eventCount;
    size_t eventCapacity;
    size_t eventHead;
    bool running;
    bool stopped;

    /* The Objective-C NSApplication that wraps this singleton, or NULL. */
    void *object;
};

/* Internal: the compositor's recursive draw, both taken with the context
 * already translated to `view`'s origin. */
void NSViewDrawSelf(NSView *view, CGContextRef context);
void NSViewDrawTree(NSView *view, CGContextRef context);

/* Internal: controls. */
NSControlState *NSControlStateCreate(NSControlKind kind);
void NSControlStateRelease(NSControlState *state);
void NSControlDraw(NSControlState *state, CGRect bounds, CGContextRef context);
bool NSControlMouseDown(NSControlState *state, NSView *view, CGPoint pointInView);
bool NSControlMouseUp(NSControlState *state, NSView *view, CGPoint pointInView);
bool NSControlKeyDown(NSControlState *state, NSView *view, NSEvent *event);
void NSControlFireAction(NSControlState *state, NSView *view);

#endif /* APP_KIT_PRIVATE_H */
