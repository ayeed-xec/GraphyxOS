// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// Shared by the windowserver probes that open windows. Every query names one window
// that the probe itself, or a child it started, created: no list of the session's
// windows is ever read. Nothing here captures the screen or asks for a permission.

#ifndef WINDOWSERVER_WS_H
#define WINDOWSERVER_WS_H

#import <AppKit/AppKit.h>
#import <QuartzCore/QuartzCore.h>
#include <mach/mach_time.h>
#include <time.h>

#include "../probe.h"

// run.sh links Foundation only, so the object file itself names what else it needs.
__asm__(".linker_option \"-framework\", \"AppKit\"");
__asm__(".linker_option \"-framework\", \"QuartzCore\"");
__asm__(".linker_option \"-framework\", \"CoreGraphics\"");

// Seconds on the clock that NSEvent, CADisplayLink and CACurrentMediaTime use.
static inline double ws_now(void)
{
    return (double)clock_gettime_nsec_np(CLOCK_UPTIME_RAW) / 1e9;
}

// Runs the event loop, delivering events, for at least `seconds`.
static inline void ws_spin(double seconds)
{
    double end = ws_now() + seconds;
    do {
        @autoreleasepool {
            NSEvent *event =
                [NSApp nextEventMatchingMask:NSEventMaskAny
                                   untilDate:[NSDate dateWithTimeIntervalSinceNow:0.005]
                                      inMode:NSDefaultRunLoopMode
                                     dequeue:YES];
            if (event != nil)
                [NSApp sendEvent:event];
        }
    } while (ws_now() < end);
}

// Runs the event loop until the condition holds; false when it never did.
static inline BOOL ws_until(double limit, BOOL (^condition)(void))
{
    double end = ws_now() + limit;
    while (!condition()) {
        if (ws_now() > end)
            return NO;
        ws_spin(0);
    }
    return YES;
}

// What the window server says of one of our own windows, on screen or not, or nil when
// it knows no such window. Only the one number given is ever asked about.
static inline NSDictionary *ws_info(CGWindowID number)
{
    const void *numbers[] = {(const void *)(uintptr_t)number};
    CFArrayRef array = CFArrayCreate(NULL, numbers, 1, NULL);
    NSArray *list = CFBridgingRelease(CGWindowListCreateDescriptionFromArray(array));
    CFRelease(array);
    return list.firstObject;
}

// Whether CGWindowListCopyWindowInfo, asked for this one window, lists it.
static inline BOOL ws_listed(CGWindowID number)
{
    NSArray *list = CFBridgingRelease(
        CGWindowListCopyWindowInfo(kCGWindowListOptionIncludingWindow, number));
    return list.count > 0;
}

static inline CGRect ws_bounds(NSDictionary *info)
{
    CGRect r = CGRectNull;
    CFDictionaryRef d = (__bridge CFDictionaryRef)info[(__bridge NSString *)kCGWindowBounds];
    if (d != NULL)
        CGRectMakeWithDictionaryRepresentation(d, &r);
    return r;
}

static inline BOOL ws_onscreen(NSDictionary *info)
{
    return [info[(__bridge NSString *)kCGWindowIsOnscreen] boolValue];
}

// One line with every key the server reports, except the owner's process number.
static inline void ws_report(const char *check, const char *step, CGWindowID number)
{
    NSDictionary *info = ws_info(number);
    if (info == nil) {
        probe_note(check, "step=%s exists=no listed=%d", step, ws_listed(number));
        return;
    }
    CGRect r = ws_bounds(info);
    probe_note(check,
               "step=%s exists=yes listed=%d onscreen=%s layer=%d alpha=%g bounds=%g,%g,%gx%g sharing=%d "
               "store=%d memory=%lld",
               step, ws_listed(number),
               info[(__bridge NSString *)kCGWindowIsOnscreen] ? (ws_onscreen(info) ? "1" : "0")
                                                              : "absent",
               [info[(__bridge NSString *)kCGWindowLayer] intValue],
               [info[(__bridge NSString *)kCGWindowAlpha] doubleValue], r.origin.x, r.origin.y,
               r.size.width, r.size.height,
               [info[(__bridge NSString *)kCGWindowSharingState] intValue],
               [info[(__bridge NSString *)kCGWindowStoreType] intValue],
               [info[(__bridge NSString *)kCGWindowMemoryUsage] longLongValue]);
}

static inline NSWindow *ws_window(NSRect rect, NSWindowStyleMask style)
{
    NSWindow *w = [[NSWindow alloc] initWithContentRect:rect
                                              styleMask:style
                                                backing:NSBackingStoreBuffered
                                                  defer:NO];
    w.releasedWhenClosed = NO;
    w.restorable = NO;
    w.animationBehavior = NSWindowAnimationBehaviorNone;
    w.title = @"probe";
    w.backgroundColor = [NSColor systemTealColor];
    return w;
}

static inline void ws_app(NSApplicationActivationPolicy policy)
{
    [NSApplication sharedApplication];
    [NSApp setActivationPolicy:policy];
    [NSApp finishLaunching];
    ws_spin(0.1);
}

static inline int ws_double_order(const void *a, const void *b)
{
    double x = *(const double *)a;
    double y = *(const double *)b;
    return (x > y) - (x < y);
}

// Prints the least, median, 95th percentile and worst of n samples, in place sorted.
static inline void ws_stats(const char *check, const char *what, double *v, size_t n,
                            const char *unit)
{
    if (n == 0) {
        probe_note(check, "what=%s runs=0", what);
        return;
    }
    qsort(v, n, sizeof(*v), ws_double_order);
    double median = n % 2 ? v[n / 2] : (v[n / 2 - 1] + v[n / 2]) / 2;
    size_t p95 = (n * 95 + 99) / 100 - 1;
    probe_note(check, "what=%s runs=%zu unit=%s min=%.3f median=%.3f p95=%.3f worst=%.3f", what, n,
               unit, v[0], median, v[p95], v[n - 1]);
}

#endif
