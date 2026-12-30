// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// windowserver/windows: creating, ordering, levels, moving, resizing, transparency,
// shadows, minimising, full screen, coordinates and scale, for windows this probe
// opens, and what CGWindowListCopyWindowInfo says of them at each step.

#include "../ws.h"

static const NSWindowStyleMask FULL_STYLE = NSWindowStyleMaskTitled | NSWindowStyleMaskClosable |
                                            NSWindowStyleMaskMiniaturizable |
                                            NSWindowStyleMaskResizable;

static CGWindowID number(NSWindow *w)
{
    return (CGWindowID)w.windowNumber;
}

static void rects(const char *check, const char *step, NSWindow *w)
{
    CGRect server = ws_bounds(ws_info(number(w)));
    NSRect f = w.frame;
    probe_note(check, "step=%s client-frame=%g,%g,%gx%g server-bounds=%g,%g,%gx%g", step,
               f.origin.x, f.origin.y, f.size.width, f.size.height, server.origin.x,
               server.origin.y, server.size.width, server.size.height);
}

static void create(void)
{
    NSRect rect = NSMakeRect(200, 200, 300, 200);
    NSWindow *deferred = [[NSWindow alloc] initWithContentRect:rect
                                                     styleMask:NSWindowStyleMaskBorderless
                                                       backing:NSBackingStoreBuffered
                                                         defer:YES];
    deferred.releasedWhenClosed = NO;
    probe_note("create", "case=defer-yes before-order number-positive=%d",
               deferred.windowNumber > 0);
    [deferred orderFront:nil];
    probe_note("create", "case=defer-yes after-order number-positive=%d",
               deferred.windowNumber > 0);
    ws_spin(0.2);
    ws_report("create", "defer-yes-after-order", number(deferred));
    [deferred close];

    NSWindow *w = ws_window(rect, NSWindowStyleMaskBorderless);
    CGWindowID id1 = number(w);
    probe_note("create", "case=defer-no before-order number-positive=%d", w.windowNumber > 0);
    ws_report("create", "before-order", id1);
    [w orderFront:nil];
    ws_report("create", "same-turn-as-order", id1);
    ws_spin(0.3);
    ws_report("create", "after-order", id1);
    NSDictionary *info = ws_info(id1);
    for (NSString *key in [info.allKeys sortedArrayUsingSelector:@selector(compare:)]) {
        id value = info[key];
        NSString *type =
            CFBridgingRelease(CFCopyTypeIDDescription(CFGetTypeID((__bridge CFTypeRef)value)));
        // The owner is this probe; its process number changes from run to run.
        BOOL pid = [key isEqualToString:(__bridge NSString *)kCGWindowOwnerPID];
        BOOL own = [value isKindOfClass:[NSNumber class]] && [value intValue] == getpid();
        probe_note("info-key", "key=%s type=%s%s", key.UTF8String, type.UTF8String,
                   pid ? (own ? " value=own-pid" : " value=other-pid") : "");
    }
    probe_note("info-name", "title-is-ours=%d",
               [info[(__bridge NSString *)kCGWindowName] isEqual:@"probe"]);
    [w orderOut:nil];
    ws_spin(0.2);
    ws_report("create", "after-order-out", id1);
    [w close];
    ws_spin(0.2);
    ws_report("create", "after-close-object-kept", id1);
    __weak NSWindow *weak = w;
    w = nil;
    ws_spin(0.3);
    probe_note("create", "case=released object-gone=%d", weak == nil);
    ws_report("create", "after-release", id1);

    NSWindow *a = ws_window(rect, NSWindowStyleMaskBorderless);
    NSWindow *b = ws_window(rect, NSWindowStyleMaskBorderless);
    probe_note("create", "case=numbers later-is-greater=%d reused=%d", number(b) > number(a),
               number(a) == id1 || number(b) == id1);
}

static NSString *order_of(NSDictionary<NSNumber *, NSString *> *names)
{
    NSMutableArray *found = [NSMutableArray array];
    // Without options this method lists the calling program's windows alone.
    for (NSNumber *n in [NSWindow windowNumbersWithOptions:0]) {
        if (names[n] != nil)
            [found addObject:names[n]];
    }
    return [found componentsJoinedByString:@">"];
}

static void ordering(void)
{
    NSMutableDictionary *names = [NSMutableDictionary dictionary];
    NSMutableArray<NSWindow *> *w = [NSMutableArray array];
    for (int i = 0; i < 3; i++) {
        [w addObject:ws_window(NSMakeRect(200 + 40 * i, 200 + 40 * i, 200, 150),
                               NSWindowStyleMaskBorderless)];
        names[@(w[i].windowNumber)] = @[ @"A", @"B", @"C" ][i];
        [w[i] orderFront:nil];
    }
#define ORDER(step, action)                                                                        \
    do {                                                                                           \
        action;                                                                                    \
        NSString *now_ = order_of(names);                                                          \
        ws_spin(0.15);                                                                             \
        probe_note("ordering", "step=%s same-turn=%s later=%s", step, now_.UTF8String,             \
                   order_of(names).UTF8String);                                                    \
    } while (0)
    ORDER("front-A-B-C", (void)0);
    ORDER("A-front", [w[0] orderFront:nil]);
    ORDER("A-back", [w[0] orderBack:nil]);
    ORDER("C-below-B", [w[2] orderWindow:NSWindowBelow relativeTo:w[1].windowNumber]);
    ORDER("A-above-C", [w[0] orderWindow:NSWindowAbove relativeTo:w[2].windowNumber]);
    ORDER("C-level-floating", w[2].level = NSFloatingWindowLevel);
    ORDER("B-front-under-floating-C", [w[1] orderFront:nil]);
    ORDER("C-level-normal", w[2].level = NSNormalWindowLevel);
    ORDER("C-front", [w[2] orderFront:nil]);
    ORDER("C-floating-from-front", w[2].level = NSFloatingWindowLevel);
    ORDER("B-front-again", [w[1] orderFront:nil]);
    ORDER("C-normal-from-front", w[2].level = NSNormalWindowLevel);
    ORDER("A-out", [w[0] orderOut:nil]);
    [w[0] orderFront:nil];
    [w[1] addChildWindow:w[0] ordered:NSWindowAbove];
    ORDER("A-child-above-B", (void)0);
    ORDER("B-back-with-child-A", [w[1] orderBack:nil]);
    ORDER("B-front-with-child-A", [w[1] orderFront:nil]);
    CGPoint before = ws_bounds(ws_info(number(w[0]))).origin;
    [w[1] setFrameOrigin:NSMakePoint(w[1].frame.origin.x + 50, w[1].frame.origin.y)];
    ws_spin(0.15);
    CGPoint after = ws_bounds(ws_info(number(w[0]))).origin;
    probe_note("ordering", "step=parent-moved-50 child-moved=%g", after.x - before.x);
    [w[1] orderOut:nil];
    ws_spin(0.15);
    probe_note("ordering", "step=parent-out child-onscreen=%d", ws_onscreen(ws_info(number(w[0]))));
    for (NSWindow *x in w)
        [x close];
}

static void levels(void)
{
    static const struct {
        CGWindowLevelKey key;
        const char *name;
    } keys[] = {
        {kCGBaseWindowLevelKey, "base"},
        {kCGMinimumWindowLevelKey, "minimum"},
        {kCGDesktopWindowLevelKey, "desktop"},
        {kCGDesktopIconWindowLevelKey, "desktop-icon"},
        {kCGBackstopMenuLevelKey, "backstop-menu"},
        {kCGNormalWindowLevelKey, "normal"},
        {kCGFloatingWindowLevelKey, "floating"},
        {kCGTornOffMenuWindowLevelKey, "torn-off-menu"},
        {kCGModalPanelWindowLevelKey, "modal-panel"},
        {kCGUtilityWindowLevelKey, "utility"},
        {kCGDockWindowLevelKey, "dock"},
        {kCGMainMenuWindowLevelKey, "main-menu"},
        {kCGStatusWindowLevelKey, "status"},
        {kCGPopUpMenuWindowLevelKey, "pop-up-menu"},
        {kCGOverlayWindowLevelKey, "overlay"},
        {kCGHelpWindowLevelKey, "help"},
        {kCGDraggingWindowLevelKey, "dragging"},
        {kCGScreenSaverWindowLevelKey, "screen-saver"},
        {kCGAssistiveTechHighWindowLevelKey, "assistive-tech-high"},
        {kCGCursorWindowLevelKey, "cursor"},
        {kCGMaximumWindowLevelKey, "maximum"},
    };
    for (size_t i = 0; i < sizeof(keys) / sizeof(keys[0]); i++)
        probe_note("level-key", "name=%s level=%d", keys[i].name, CGWindowLevelForKey(keys[i].key));
    NSWindow *w = ws_window(NSMakeRect(200, 200, 200, 150), NSWindowStyleMaskBorderless);
    [w orderFront:nil];
    ws_spin(0.1);
    NSInteger tries[] = {0, 1, 3, 25, 101, 1000, 2147483630, 2147483647, -1, -2147483648LL};
    for (size_t i = 0; i < sizeof(tries) / sizeof(tries[0]); i++) {
        w.level = tries[i];
        ws_spin(0.1);
        NSDictionary *info = ws_info(number(w));
        probe_note("level-set", "asked=%ld client=%ld server=%d onscreen=%d", (long)tries[i],
                   (long)w.level, [info[(__bridge NSString *)kCGWindowLayer] intValue],
                   ws_onscreen(info));
    }
    [w close];
}

static void geometry(void)
{
    NSScreen *screen = [NSScreen screens][0];
    NSRect f = screen.frame;
    NSRect v = screen.visibleFrame;
    probe_note("coordinates", "screen-points=%g,%g,%gx%g visible=%g,%g,%gx%g scale=%g", f.origin.x,
               f.origin.y, f.size.width, f.size.height, v.origin.x, v.origin.y, v.size.width,
               v.size.height, screen.backingScaleFactor);
    probe_note("coordinates", "safe-area top=%g left=%g bottom=%g right=%g",
               screen.safeAreaInsets.top, screen.safeAreaInsets.left, screen.safeAreaInsets.bottom,
               screen.safeAreaInsets.right);
    NSWindow *w = ws_window(NSMakeRect(100, 200, 300, 150), NSWindowStyleMaskBorderless);
    [w orderFront:nil];
    ws_spin(0.15);
    rects("coordinates", "origin-100-200", w);
    CGRect s = ws_bounds(ws_info(number(w)));
    probe_note("coordinates", "flip-holds=%d",
               s.origin.y == f.size.height - w.frame.origin.y - w.frame.size.height);
    NSRect b = [w convertRectToBacking:NSMakeRect(0, 0, 300, 150)];
    probe_note("coordinates", "backing-of-300x150=%gx%g window-scale=%g", b.size.width,
               b.size.height, w.backingScaleFactor);

    [w setFrameOrigin:NSMakePoint(120, 260)];
    rects("move", "same-turn", w);
    ws_spin(0.1);
    rects("move", "later", w);
    static const struct {
        const char *name;
        double x, y, w, h;
    } frames[] = {
        {"half-point-origin", 100.5, 200.5, 300, 150},
        {"quarter-point-origin", 100.25, 200.25, 300, 150},
        {"half-point-size", 100, 200, 300.5, 150.5},
        {"quarter-point-size", 100, 200, 300.25, 150.25},
        {"off-left-bottom", -250, -100, 300, 150},
        {"fully-off", 5000, 5000, 300, 150},
        {"far-off", 100000, 100000, 300, 150},
        {"size-1", 100, 200, 1, 1},
        {"size-0", 100, 200, 0, 0},
        {"size-8000", 0, 0, 8000, 8000},
        {"size-20000", 0, 0, 20000, 20000},
        {"back-to-normal", 100, 200, 300, 150},
    };
    for (size_t i = 0; i < sizeof(frames) / sizeof(frames[0]); i++) {
        @try {
            [w setFrame:NSMakeRect(frames[i].x, frames[i].y, frames[i].w, frames[i].h) display:YES];
            ws_spin(0.12);
            rects("geometry", frames[i].name, w);
            ws_report("geometry-info", frames[i].name, number(w));
        }
        @catch (NSException *e) {
            probe_note("geometry", "step=%s raised=%s", frames[i].name, e.name.UTF8String);
        }
    }
    [w close];

    NSWindow *t = ws_window(NSMakeRect(100, 200, 300, 150), FULL_STYLE);
    [t orderFront:nil];
    ws_spin(0.15);
    rects("titled", "content-300x150", t);
    [t setFrame:NSMakeRect(100, f.size.height - 50, 300, 178) display:YES];
    ws_spin(0.15);
    rects("titled", "asked-top-above-menu-bar", t);
    t.contentMinSize = NSMakeSize(200, 100);
    t.contentMaxSize = NSMakeSize(400, 300);
    [t setContentSize:NSMakeSize(50, 50)];
    ws_spin(0.1);
    rects("titled", "set-content-50-under-min-200x100", t);
    [t setFrame:NSMakeRect(100, 200, 900, 900) display:YES];
    ws_spin(0.1);
    rects("titled", "set-frame-900-over-max-400x300", t);
    [t close];
}

static void appearance(void)
{
    NSWindow *w = ws_window(NSMakeRect(200, 200, 300, 200), NSWindowStyleMaskBorderless);
    probe_note("transparency", "default opaque=%d alpha=%g shadow=%d ignores-mouse=%d sharing=%ld",
               w.opaque, w.alphaValue, w.hasShadow, w.ignoresMouseEvents, (long)w.sharingType);
    [w orderFront:nil];
    ws_spin(0.15);
    double alphas[] = {0.5, 0.001, 0, 1.5, -1, 1};
    for (size_t i = 0; i < sizeof(alphas) / sizeof(alphas[0]); i++) {
        w.alphaValue = alphas[i];
        ws_spin(0.08);
        NSDictionary *info = ws_info(number(w));
        probe_note("transparency", "asked-alpha=%g client=%g server=%g onscreen=%d", alphas[i],
                   w.alphaValue, [info[(__bridge NSString *)kCGWindowAlpha] doubleValue],
                   ws_onscreen(info));
    }
    w.opaque = NO;
    w.backgroundColor = [NSColor clearColor];
    ws_spin(0.1);
    ws_report("transparency", "clear-not-opaque", number(w));
    for (int shadow = 0; shadow < 2; shadow++) {
        w.hasShadow = shadow;
        ws_spin(0.1);
        ws_report("shadow", shadow ? "on" : "off", number(w));
    }
    w.sharingType = NSWindowSharingNone;
    ws_spin(0.1);
    ws_report("sharing", "none", number(w));
    w.sharingType = NSWindowSharingReadOnly;
    ws_spin(0.1);
    ws_report("sharing", "read-only", number(w));
    [w close];

    // One of our windows entirely under another: the server tells the lower one.
    NSWindow *low = ws_window(NSMakeRect(300, 300, 200, 150), NSWindowStyleMaskBorderless);
    NSWindow *high = ws_window(NSMakeRect(250, 250, 400, 300), NSWindowStyleMaskBorderless);
    low.level = high.level = NSFloatingWindowLevel;
    [low orderFront:nil];
    ws_spin(0.4);
    probe_note("occlusion", "step=alone visible=%d",
               (low.occlusionState & NSWindowOcclusionStateVisible) != 0);
    double start = ws_now();
    [high orderFront:nil];
    BOOL told = ws_until(3, ^BOOL {
      return (low.occlusionState & NSWindowOcclusionStateVisible) == 0;
    });
    probe_note("occlusion", "step=covered-by-opaque told-hidden=%d after-ms=%.0f list-onscreen=%d",
               told, (ws_now() - start) * 1000, ws_onscreen(ws_info(number(low))));
    high.alphaValue = 0.9;
    told = ws_until(3, ^BOOL {
      return (low.occlusionState & NSWindowOcclusionStateVisible) != 0;
    });
    probe_note("occlusion", "step=cover-made-translucent told-visible=%d", told);
    [low close];
    [high close];
}

static NSMutableArray *watch(NSWindow *w, const char *check, double *zero)
{
    NSMutableArray *tokens = [NSMutableArray array];
    for (NSString *name in @[
             NSWindowWillMiniaturizeNotification, NSWindowDidMiniaturizeNotification,
             NSWindowDidDeminiaturizeNotification, NSWindowWillEnterFullScreenNotification,
             NSWindowDidEnterFullScreenNotification, NSWindowWillExitFullScreenNotification,
             NSWindowDidExitFullScreenNotification, NSWindowDidChangeOcclusionStateNotification,
             NSWindowDidBecomeKeyNotification, NSWindowDidResignKeyNotification,
             NSWindowDidBecomeMainNotification, NSWindowDidResignMainNotification,
             NSWindowDidMoveNotification, NSWindowDidResizeNotification,
             NSWindowDidChangeScreenNotification
         ])
        [tokens addObject:[[NSNotificationCenter defaultCenter]
                              addObserverForName:name
                                          object:w
                                           queue:nil
                                      usingBlock:^(NSNotification *n) {
                                        NSWindow *x = n.object;
                                        probe_note(check, "notification=%s ms=%.0f frame=%gx%g",
                                                   n.name.UTF8String, (ws_now() - *zero) * 1000,
                                                   x.frame.size.width, x.frame.size.height);
                                      }]];
    return tokens;
}

static void unwatch(NSArray *tokens)
{
    for (id token in tokens)
        [[NSNotificationCenter defaultCenter] removeObserver:token];
}

static void minimise(void)
{
    static double zero;
    NSWindow *w = ws_window(NSMakeRect(300, 300, 300, 200), FULL_STYLE);
    [w orderFront:nil];
    ws_spin(0.4);
    ws_report("minimise", "before", number(w));
    NSArray *tokens = watch(w, "minimise", &zero);
    zero = ws_now();
    [w miniaturize:nil];
    probe_note("minimise", "call-returned-ms=%.0f", (ws_now() - zero) * 1000);
    ws_until(5, ^BOOL {
      return w.miniaturized;
    });
    ws_spin(1);
    probe_note("minimise", "miniaturized=%d visible=%d", w.miniaturized, w.visible);
    ws_report("minimise", "minimised", number(w));
    zero = ws_now();
    [w deminiaturize:nil];
    probe_note("minimise", "restore-returned-ms=%.0f", (ws_now() - zero) * 1000);
    ws_spin(1.5);
    probe_note("minimise", "miniaturized=%d visible=%d", w.miniaturized, w.visible);
    ws_report("minimise", "restored", number(w));

    [NSApp hide:nil];
    ws_spin(0.6);
    ws_report("hide-app", "hidden", number(w));
    probe_note("hide-app", "hidden=%d window-visible=%d", NSApp.hidden, w.visible);
    [NSApp unhideWithoutActivation];
    ws_spin(0.6);
    ws_report("hide-app", "shown", number(w));
    unwatch(tokens);
    [w close];
}

static void full_screen(void)
{
    static double zero;
    NSWindow *w = ws_window(NSMakeRect(300, 300, 500, 300), FULL_STYLE);
    w.collectionBehavior = NSWindowCollectionBehaviorFullScreenPrimary;
    [w makeKeyAndOrderFront:nil];
    ws_spin(0.4);
    CGWindowID id1 = number(w);
    ws_report("full-screen", "before", id1);
    NSArray *tokens = watch(w, "full-screen", &zero);
    zero = ws_now();
    [w toggleFullScreen:nil];
    probe_note("full-screen", "call-returned-ms=%.0f", (ws_now() - zero) * 1000);
    BOOL entered = ws_until(6, ^BOOL {
      return (w.styleMask & NSWindowStyleMaskFullScreen) != 0;
    });
    ws_spin(2);
    probe_note("full-screen", "entered=%d same-number=%d style-has-title=%d level=%ld", entered,
               number(w) == id1, (w.styleMask & NSWindowStyleMaskTitled) != 0, (long)w.level);
    rects("full-screen", "inside", w);
    ws_report("full-screen", "inside", id1);
    probe_note("full-screen", "own-windows-now=%lu",
               (unsigned long)[NSWindow windowNumbersWithOptions:0].count);
    zero = ws_now();
    if (entered)
        [w toggleFullScreen:nil];
    BOOL left = ws_until(6, ^BOOL {
      return (w.styleMask & NSWindowStyleMaskFullScreen) == 0;
    });
    ws_spin(1.5);
    probe_note("full-screen", "left=%d", left);
    rects("full-screen", "after", w);
    unwatch(tokens);
    [w close];
}

int main(int argc, char **argv)
{
    probe_enter(argc, argv);
    alarm(120);
    @autoreleasepool {
        ws_app(NSApplicationActivationPolicyRegular);
        create();
        ordering();
        levels();
        geometry();
        appearance();
        minimise();
        full_screen();
    }
    return 0;
}
