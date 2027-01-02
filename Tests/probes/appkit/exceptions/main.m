// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// appkit/exceptions: what an application does when program code raises an exception inside
// its event loop: from an event handler, a timer, a delayed perform, a block on the main
// queue, a view's layout, and a run loop observer. For each: whether the application reported
// it (reportException:), whether the loop went on, and whether the raising timer or observer
// is called again. Each case runs in a process of its own, since a case may end it. The one
// window the layout case needs is fully transparent.
//
// Every case runs twice: as the Mac is set, and with NSApplicationCrashOnExceptions given as
// YES in the child's own argument domain. No default is written: nothing is set outside the
// child's process. A child ends by itself after eight seconds if its loop hangs.
//
// Crash reports: a child takes its own fatal signals and exits, so macOS should write none.
// If a case ends a child in a way that handler does not see, that is one report for the
// case: eighteen at the very most.

#include "../ak.h"

#include <mach-o/dyld.h>
#include <objc/runtime.h>
#include <spawn.h>

extern char **environ;

static int reported; // calls of reportException:
static int raised;   // times the case's code raised
static int again;    // calls of the raising code after its first raise
static const char *kind = "";

static void raise_once(void)
{
    if (raised > 0) {
        again++;
        return;
    }
    raised++;
    probe_note("raise", "kind=%s", kind); // seen even when the raise ends the process
    [NSException raise:@"ProbeException" format:@"raised by the probe"];
}

// What the case saw, printed by a later turn of the loop; then the process ends.
static void verdict(const char *how)
{
    probe_note("case", "kind=%s loop=%s raised=%d reported=%d called-again=%d", kind, how, raised,
               reported, again);
    _exit(0);
}

static void uncaught(NSException *exception)
{
    probe_note("case", "kind=%s loop=uncaught-handler name=%s raised=%d reported=%d", kind,
               exception.name.UTF8String, raised, reported);
}

@interface ProbeApplication : NSApplication
@end

@implementation ProbeApplication
- (void)reportException:(NSException *)exception
{
    reported++;
    probe_note("report", "kind=%s name=%s main-thread=%d", kind, exception.name.UTF8String,
               [NSThread isMainThread]);
}

- (void)sendEvent:(NSEvent *)event
{
    if (event.type == NSEventTypeApplicationDefined && event.subtype == 1)
        raise_once();
    [super sendEvent:event];
}
@end

@interface ProbeView : NSView
@end

@implementation ProbeView
- (void)layout
{
    [super layout];
    if (strcmp(kind, "layout-control") == 0) {
        raised++; // the same window and the same pass, and nothing raised
        return;
    }
    raise_once();
}
@end

@interface ProbeTarget : NSObject
@end

@implementation ProbeTarget
- (void)raise:(id)sender
{
    (void)sender;
    raise_once();
}

- (void)repeat:(NSTimer *)timer
{
    (void)timer;
    raise_once();
}

- (void)end:(id)sender
{
    (void)sender;
    verdict("went-on");
}
@end

static void observe(CFRunLoopObserverRef observer, CFRunLoopActivity activity, void *info)
{
    (void)observer;
    (void)activity;
    (void)info;
    raise_once();
}

static void post(short subtype)
{
    NSEvent *event = [NSEvent otherEventWithType:NSEventTypeApplicationDefined
                                        location:NSZeroPoint
                                   modifierFlags:0
                                       timestamp:0
                                    windowNumber:0
                                         context:nil
                                         subtype:subtype
                                           data1:0
                                           data2:0];
    [NSApp postEvent:event atStart:NO];
}

static int child(const char *name)
{
    static ProbeTarget *target;
    static NSWindow *window;

    kind = name;
    quiet_signals();
    alarm(8);
    NSSetUncaughtExceptionHandler(uncaught);
    [ProbeApplication sharedApplication];
    [NSApp setActivationPolicy:NSApplicationActivationPolicyAccessory];
    probe_note(
        "start", "kind=%s application-class=%s crash-on-exceptions=%d", kind,
        class_getName(object_getClass(NSApp)),
        [[NSUserDefaults standardUserDefaults] boolForKey:@"NSApplicationCrashOnExceptions"]);
    target = [ProbeTarget new];

    if (strcmp(name, "event") == 0) {
        post(1);
    }
    else if (strcmp(name, "timer") == 0) {
        [NSTimer scheduledTimerWithTimeInterval:0.05
                                         target:target
                                       selector:@selector(raise:)
                                       userInfo:nil
                                        repeats:NO];
    }
    else if (strcmp(name, "repeating-timer") == 0) {
        [NSTimer scheduledTimerWithTimeInterval:0.05
                                         target:target
                                       selector:@selector(repeat:)
                                       userInfo:nil
                                        repeats:YES];
    }
    else if (strcmp(name, "perform") == 0) {
        [target performSelector:@selector(raise:) withObject:nil afterDelay:0.05];
    }
    else if (strcmp(name, "main-queue") == 0) {
        dispatch_async(dispatch_get_main_queue(), ^{
          raise_once();
        });
    }
    else if (strcmp(name, "action") == 0) {
        // An action sent while an event is handled, as a control does.
        dispatch_async(dispatch_get_main_queue(), ^{
          @try {
              [NSApp sendAction:@selector(raise:) to:target from:nil];
              probe_note("action", "kind=%s sendAction=returned raised=%d reported=%d", kind,
                         raised, reported);
          }
          @catch (NSException *exception) {
              probe_note("action", "kind=%s sendAction=threw reported=%d", kind, reported);
          }
        });
    }
    else if (strncmp(name, "layout", 6) == 0) {
        window = [[NSWindow alloc] initWithContentRect:NSMakeRect(0, 0, 120, 80)
                                             styleMask:NSWindowStyleMaskBorderless
                                               backing:NSBackingStoreBuffered
                                                 defer:NO];
        window.alphaValue = 0;
        window.ignoresMouseEvents = YES;
        window.contentView = [[ProbeView alloc] initWithFrame:NSMakeRect(0, 0, 120, 80)];
        [window orderBack:nil];
        window.contentView.needsLayout = YES;
    }
    else if (strcmp(name, "observer") == 0) {
        CFRunLoopObserverRef observer = CFRunLoopObserverCreate(
            NULL, kCFRunLoopBeforeWaiting | kCFRunLoopBeforeTimers, true, 0, observe, NULL);
        CFRunLoopAddObserver(CFRunLoopGetMain(), observer, kCFRunLoopCommonModes);
    }
    else {
        probe_note("case", "kind=%s unknown", name);
        return 1;
    }
    // Ticks keep the loop turning, so that a repeating timer, the layout pass and the
    // observer have turns to be called again in; the verdict comes after them.
    for (int i = 1; i <= 8; i++)
        dispatch_after(dispatch_time(DISPATCH_TIME_NOW, i * 100 * (int64_t)NSEC_PER_MSEC),
                       dispatch_get_main_queue(), ^{
                         if (strncmp(kind, "layout", 6) == 0 && i < 4)
                             window.contentView.needsLayout = YES;
                       });
    [target performSelector:@selector(end:) withObject:nil afterDelay:1.0];
    @try {
        [NSApp run];
        probe_note("case", "kind=%s loop=run-returned raised=%d reported=%d called-again=%d", kind,
                   raised, reported, again);
    }
    @catch (NSException *exception) {
        probe_note("case", "kind=%s loop=run-threw raised=%d reported=%d called-again=%d", kind,
                   raised, reported, again);
    }
    _exit(0);
}

int main(int argc, char **argv)
{
    if ((argc == 4 || argc == 6) && strcmp(argv[2], "--case") == 0) {
        @autoreleasepool {
            return child(argv[3]);
        }
    }
    probe_enter(argc, argv);
    alarm(240);
    char self[4096];
    uint32_t room = sizeof(self);
    if (_NSGetExecutablePath(self, &room) != 0) {
        probe_note("case", "self=not-found");
        return 0;
    }
    static const char *const kinds[] = {"event",          "timer",      "repeating-timer",
                                        "perform",        "action",     "layout",
                                        "layout-control", "main-queue", "observer"};
    for (int crash = 0; crash < 2; crash++) {
        for (size_t i = 0; i < sizeof(kinds) / sizeof(kinds[0]); i++) {
            char *const arguments[] = {self,
                                       argv[1],
                                       "--case",
                                       (char *)(uintptr_t)kinds[i],
                                       crash ? "-NSApplicationCrashOnExceptions" : NULL,
                                       crash ? "YES" : NULL,
                                       NULL};
            pid_t pid;
            fflush(stdout);
            if (posix_spawn(&pid, self, NULL, NULL, arguments, environ) != 0) {
                probe_note("child", "kind=%s crash-argument=%d spawn=failed", kinds[i], crash);
                continue;
            }
            int status = 0;
            while (waitpid(pid, &status, 0) < 0 && errno == EINTR) {
            }
            probe_note("child", "kind=%s crash-argument=%d exit=%d signal=%d", kinds[i], crash,
                       WIFEXITED(status) ? WEXITSTATUS(status) : -1, signal_of(status));
        }
    }
    return 0;
}
