/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * NSApplication.
 *
 * The application object is the C core's singleton (Frameworks/AppKit/src/
 * NSApplication.c): it owns the window list, the event queue, the key window and
 * the run loop. +sharedApplication hands out the same object every time, in the
 * Darwin way, and it is never released.
 */
#ifndef APPKIT_NSAPPLICATION_H
#define APPKIT_NSAPPLICATION_H

#import <AppKit/NSResponder.h>

#include <stddef.h>

@class NSWindow;

/* Darwin's run-loop modes. The C core has no modes yet, so both stop here. */
enum { NSDefaultRunLoopMode = 0, NSModalPanelRunLoopMode = 1 };

@interface NSApplication : NSResponder

+ (NSApplication *)sharedApplication;

/* Runs until -stop:. The C core's loop drains the event queue into the window
 * list; an application with no windows returns at once. */
- (void)run;
- (void)stop:(id)sender;
- (BOOL)isRunning;

- (void)addWindow:(NSWindow *)window;
- (NSUInteger)windowCount;
- (NSWindow *)windowAtIndex:(NSUInteger)index;
- (NSWindow *)keyWindow;

@end

#endif /* APPKIT_NSAPPLICATION_H */
