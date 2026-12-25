/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * AppKit — the window, view and control layer of the UI runtime.
 *
 * The public surface follows AppKit's names and ownership rules so that moving
 * an app off Apple's AppKit is a compile, not a rewrite. What is here is the
 * headless half: a view tree, a compositor that renders a window into a bitmap,
 * an event queue and the controls a preferences-style app draws. The window
 * server link (SkyLight, T4) replaces the snapshot with a surface hand-off and
 * does not change this header.
 *
 * Coordinates are flipped (origin top-left, y grows down) in every view; the
 * compositor maps them to the bitmap one-to-one.
 */
#ifndef APP_KIT_H
#define APP_KIT_H

#include <CoreGraphics/CoreGraphics.h>
#include <CoreText/CoreText.h>

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __OBJC__

#include <AppKit/NSApplication.h>
#include <AppKit/NSControl.h>
#include <AppKit/NSResponder.h>
#include <AppKit/NSView.h>
#include <AppKit/NSWindow.h>

#else

typedef struct View NSView;
typedef struct Window NSWindow;
typedef struct Application NSApplication;
typedef struct Event NSEvent;

/* Colours and fonts ---------------------------------------------------- */

typedef CGColorRef NSColorRef;

NSColorRef NSColorRGB(CGFloat r, CGFloat g, CGFloat b, CGFloat a);
NSColorRef NSColorGray(CGFloat gray, CGFloat a);
NSColorRef NSColorLabel(void);
NSColorRef NSColorSecondaryLabel(void);
NSColorRef NSColorWindowBackground(void);
NSColorRef NSColorControlBackground(void);
NSColorRef NSColorControlBorder(void);
NSColorRef NSColorControlAccent(void);
NSColorRef NSColorSeparator(void);

typedef CTFontRef NSFontRef;

NSFontRef NSFontSystemFontOfSize(CGFloat size);
NSFontRef NSFontBoldSystemFontOfSize(CGFloat size);
NSFontRef NSFontMonospacedSystemFontOfSize(CGFloat size);
void NSFontRelease(NSFontRef font);

/* Events --------------------------------------------------------------- */

typedef enum NSEventType {
    NSEventTypeMouseDown = 1,
    NSEventTypeMouseUp = 2,
    NSEventTypeMouseMoved = 3,
    NSEventTypeKeyDown = 4,
} NSEventType;

NSEvent *NSEventMouseCreate(NSEventType type, CGPoint locationInWindow);
NSEvent *NSEventKeyCreate(uint16_t keyCode, const char *characters);
void NSEventRelease(NSEvent *event);
NSEventType NSEventGetType(NSEvent *event);
CGPoint NSEventLocationInWindow(NSEvent *event);
const char *NSEventCharacters(NSEvent *event);
uint16_t NSEventKeyCode(NSEvent *event);

/* Views ---------------------------------------------------------------- */

typedef void (*NSViewDrawFunc)(NSView *view, CGContextRef context, void *info);

NSView *NSViewCreateWithFrame(CGRect frame);
void NSViewRelease(NSView *view);

void NSViewAddSubview(NSView *parent, NSView *child);
void NSViewRemoveFromSuperview(NSView *view);
NSView *NSViewSuperview(NSView *view);
size_t NSViewSubviewCount(NSView *view);
NSView *NSViewSubviewAt(NSView *view, size_t index);

CGRect NSViewFrame(NSView *view);
void NSViewSetFrame(NSView *view, CGRect frame);
CGRect NSViewBounds(NSView *view);
CGRect NSViewFrameInWindow(NSView *view);

void NSViewSetHidden(NSView *view, bool hidden);
bool NSViewIsHidden(NSView *view);
void NSViewSetNeedsDisplay(NSView *view, bool needed);
bool NSViewNeedsDisplay(NSView *view);
void NSViewSetBackgroundColor(NSView *view, NSColorRef color);
NSColorRef NSViewBackgroundColor(NSView *view);
void NSViewSetDrawFunc(NSView *view, NSViewDrawFunc draw, void *info);

/** The view under a point given in window content coordinates, or NULL. */
NSView *NSViewHitTest(NSView *view, CGPoint pointInRoot);

bool NSViewAcceptsFirstResponder(NSView *view);
void NSViewMouseDown(NSView *view, NSEvent *event);
void NSViewMouseUp(NSView *view, NSEvent *event);
void NSViewKeyDown(NSView *view, NSEvent *event);

/* Controls ------------------------------------------------------------- */

/* Each control is an NSView with private state; these aliases keep the call
 * sites reading like AppKit's. */
typedef NSView NSButton;
typedef NSView NSTextField;
typedef NSView NSSlider;
typedef NSView NSProgressIndicator;
typedef NSView NSLabel;

typedef void (*NSControlAction)(void *target, void *sender);

void NSControlSetTargetAction(NSView *control, void *target, NSControlAction action);

NSButton *NSButtonCreateWithFrame(CGRect frame, const char *title);
void NSButtonSetTitle(NSButton *button, const char *title);
const char *NSButtonTitle(NSButton *button);
void NSButtonSetCheckbox(NSButton *button, bool checkbox);
bool NSButtonIsCheckbox(NSButton *button);
void NSButtonSetState(NSButton *button, bool on);
bool NSButtonGetState(NSButton *button);
void NSButtonSetEnabled(NSButton *button, bool enabled);
bool NSButtonIsEnabled(NSButton *button);

NSTextField *NSTextFieldCreateWithFrame(CGRect frame, const char *string);
void NSTextFieldSetStringValue(NSTextField *field, const char *value);
const char *NSTextFieldStringValue(NSTextField *field);
void NSTextFieldSetPlaceholder(NSTextField *field, const char *placeholder);

NSLabel *NSLabelCreateWithFrame(CGRect frame, const char *text);
void NSLabelSetStringValue(NSLabel *label, const char *text);
const char *NSLabelStringValue(NSLabel *label);
void NSLabelSetFontSize(NSLabel *label, CGFloat size);
void NSLabelSetColor(NSLabel *label, NSColorRef color);

NSSlider *NSSliderCreateWithFrame(CGRect frame, CGFloat minimum, CGFloat maximum, CGFloat value);
CGFloat NSSliderGetValue(NSSlider *slider);
void NSSliderSetValue(NSSlider *slider, CGFloat value);

NSProgressIndicator *NSProgressIndicatorCreateWithFrame(CGRect frame);
void NSProgressIndicatorSetDoubleValue(NSProgressIndicator *indicator, CGFloat value);
CGFloat NSProgressIndicatorDoubleValue(NSProgressIndicator *indicator);

/* Windows -------------------------------------------------------------- */

CGFloat NSWindowTitlebarHeight(void);

NSWindow *NSWindowCreate(CGRect contentRect, const char *title);
void NSWindowRelease(NSWindow *window);

void NSWindowSetContentView(NSWindow *window, NSView *view);
NSView *NSWindowContentView(NSWindow *window);
void NSWindowSetTitle(NSWindow *window, const char *title);
const char *NSWindowTitle(NSWindow *window);
CGRect NSWindowFrame(NSWindow *window);
void NSWindowSetFrame(NSWindow *window, CGRect frame);

void NSWindowMakeKeyAndOrderFront(NSWindow *window);
void NSWindowOrderOut(NSWindow *window);
bool NSWindowIsVisible(NSWindow *window);
void NSWindowClose(NSWindow *window);

/** Renders the window (titlebar included) into an image the caller releases. */
CGImageRef NSWindowSnapshot(NSWindow *window);
/** Reads a pixel from a snapshot: RGBA at (x, y), y down. */
bool NSWindowSnapshotPixel(CGImageRef image, size_t x, size_t y, CGFloat rgba[4]);

void NSWindowDispatchEvent(NSWindow *window, NSEvent *event);

/* Application ---------------------------------------------------------- */

typedef struct NSApplicationDelegate {
    void (*applicationDidFinishLaunching)(NSApplication *application, void *info);
    void (*applicationWillTerminate)(NSApplication *application, void *info);
    bool (*applicationShouldTerminateAfterLastWindowClosed)(NSApplication *application);
    void *info;
} NSApplicationDelegate;

NSApplication *NSApplicationShared(void);
void NSApplicationSetDelegate(NSApplication *application, const NSApplicationDelegate *delegate);

void NSApplicationAddWindow(NSApplication *application, NSWindow *window);
size_t NSApplicationWindowCount(NSApplication *application);
NSWindow *NSApplicationWindowAt(NSApplication *application, size_t index);
NSWindow *NSApplicationKeyWindow(NSApplication *application);

void NSApplicationPostEvent(NSApplication *application, NSEvent *event);
/** Drains the queue, dispatching each event to the key window. Returns the
 *  number of events dispatched; stops early once NSApplicationStop is called. */
size_t NSApplicationRun(NSApplication *application);
void NSApplicationStop(NSApplication *application);
bool NSApplicationIsRunning(NSApplication *application);

#endif /* __OBJC__ */

#endif /* APP_KIT_H */
