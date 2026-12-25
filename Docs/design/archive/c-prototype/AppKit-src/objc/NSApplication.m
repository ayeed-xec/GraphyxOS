/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#import <AppKit/NSApplication.h>
#import <AppKit/NSWindow.h>

#include "../../src/Bridge.h"
#import "ObjectPrivate.h"

@implementation NSApplication

+ (NSApplication *)sharedApplication
{
    /* The C application is the singleton; the object wrapping it is made once
     * and kept for the process's life, which is why it is never released. */
    void *impl = bridge_application_shared();
    if (impl == NULL)
        return nil;
    NSApplication *app = (NSApplication *)bridge_application_object(impl);
    if (app == nil) {
        app = [[NSApplication alloc] init];
        bridge_application_set_object(impl, app);
    }
    return app;
}

- (void)run
{
    bridge_application_run(bridge_application_shared());
}

- (void)stop:(id)sender
{
    (void)sender;
    bridge_application_stop(bridge_application_shared());
}

- (BOOL)isRunning
{
    return bridge_application_is_running(bridge_application_shared()) ? YES : NO;
}

- (void)addWindow:(NSWindow *)window
{
    if (window == nil)
        return;
    bridge_application_add_window(bridge_application_shared(), [window implementation]);
}

- (NSUInteger)windowCount
{
    return (NSUInteger)bridge_application_window_count(bridge_application_shared());
}

- (NSWindow *)windowAtIndex:(NSUInteger)index
{
    return (NSWindow *)bridge_window_object(
        bridge_application_window_at(bridge_application_shared(), (size_t)index));
}

- (NSWindow *)keyWindow
{
    return (NSWindow *)bridge_window_object(
        bridge_application_key_window(bridge_application_shared()));
}

@end
