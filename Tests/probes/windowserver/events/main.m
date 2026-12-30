// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// windowserver/events: the order and fields of mouse, key, focus and window events in
// this probe's own window. Part one runs alone with events the probe makes for itself.
// Part two needs a person: run it with WS_INTERACTIVE=1 in the environment, and the
// window says what to do; WS_INTERACTIVE=rest asks only for steps 5 to 10. Only the keys a, b, c
// and shift are recorded; any other key is printed as "other", without its code. Nothing is read
// from other programs: no event tap or global monitor is used.

#include "../ws.h"

static double zero;
static int moves;
static int drags;
static int scrolls;
static int pressures;
static int view_moves;
static BOOL quiet;

static const char *type_name(NSEventType type)
{
    switch (type) {
    case NSEventTypeLeftMouseDown:
        return "left-down";
    case NSEventTypeLeftMouseUp:
        return "left-up";
    case NSEventTypeRightMouseDown:
        return "right-down";
    case NSEventTypeRightMouseUp:
        return "right-up";
    case NSEventTypeMouseMoved:
        return "moved";
    case NSEventTypeLeftMouseDragged:
        return "left-dragged";
    case NSEventTypeRightMouseDragged:
        return "right-dragged";
    case NSEventTypeMouseEntered:
        return "entered";
    case NSEventTypeMouseExited:
        return "exited";
    case NSEventTypeCursorUpdate:
        return "cursor-update";
    case NSEventTypeKeyDown:
        return "key-down";
    case NSEventTypeKeyUp:
        return "key-up";
    case NSEventTypeFlagsChanged:
        return "flags-changed";
    case NSEventTypeScrollWheel:
        return "scroll";
    case NSEventTypeAppKitDefined:
        return "appkit-defined";
    case NSEventTypeSystemDefined:
        return "system-defined";
    case NSEventTypeApplicationDefined:
        return "application-defined";
    case NSEventTypePressure:
        return "pressure";
    case NSEventTypeGesture:
        return "gesture";
    default:
        return "unnamed";
    }
}

static BOOL is_mouse(NSEventType t)
{
    return t == NSEventTypeLeftMouseDown || t == NSEventTypeLeftMouseUp ||
           t == NSEventTypeRightMouseDown || t == NSEventTypeRightMouseUp ||
           t == NSEventTypeMouseMoved || t == NSEventTypeLeftMouseDragged ||
           t == NSEventTypeRightMouseDragged;
}

static BOOL is_key(NSEventType t)
{
    return t == NSEventTypeKeyDown || t == NSEventTypeKeyUp;
}

static const char *own_key(NSEvent *e)
{
    NSString *c = e.charactersIgnoringModifiers.lowercaseString;
    return [c isEqual:@"a"] ? "a" : [c isEqual:@"b"] ? "b" : [c isEqual:@"c"] ? "c" : NULL;
}

// The first few of a long run are printed whole; the rest only counted.
static BOOL enough(NSEventType t)
{
    if (t == NSEventTypeMouseMoved)
        return ++moves > 3;
    if (t == NSEventTypeLeftMouseDragged || t == NSEventTypeRightMouseDragged)
        return ++drags > 4;
    if (t == NSEventTypeScrollWheel)
        return ++scrolls > 6;
    if (t == NSEventTypePressure)
        return ++pressures > 4;
    return NO;
}

static void print_event(NSEvent *e)
{
    NSEventType t = e.type;
    NSMutableString *s = [NSMutableString string];
    [s appendFormat:@"stage=app type=%s ms=%.1f age-ms=%.2f window=%s flags=%#lx", type_name(t),
                    (ws_now() - zero) * 1000, (ws_now() - e.timestamp) * 1000,
                    e.windowNumber == 0                             ? "none"
                    : [NSApp windowWithWindowNumber:e.windowNumber] ? "own"
                                                                    : "unknown",
                    (unsigned long)(e.modifierFlags &
                                    NSEventModifierFlagDeviceIndependentFlagsMask)];
    if (is_mouse(t)) {
        [s appendFormat:@" at=%.2f,%.2f clicks=%ld button=%ld pressure=%.2f delta=%.1f,%.1f "
                        @"number=%s subtype=%d",
                        e.locationInWindow.x, e.locationInWindow.y, (long)e.clickCount,
                        (long)e.buttonNumber, e.pressure, e.deltaX, e.deltaY,
                        e.eventNumber != 0 ? "set" : "0", (int)e.subtype];
    }
    if (is_key(t)) {
        const char *k = own_key(e);
        if (k != NULL)
            [s appendFormat:@" key=%s code=%u characters=%@ repeat=%d", k, e.keyCode, e.characters,
                            e.isARepeat];
        else
            [s appendFormat:@" key=other"];
    }
    if (t == NSEventTypeFlagsChanged && (e.keyCode == 56 || e.keyCode == 60))
        [s appendFormat:@" key=shift code=%u", e.keyCode];
    if (t == NSEventTypeScrollWheel) {
        [s appendFormat:@" delta=%.2f,%.2f precise=%d phase=%lu momentum=%lu inverted=%d",
                        e.scrollingDeltaX, e.scrollingDeltaY, e.hasPreciseScrollingDeltas,
                        (unsigned long)e.phase, (unsigned long)e.momentumPhase,
                        e.isDirectionInvertedFromDevice];
    }
    if (t == NSEventTypeAppKitDefined || t == NSEventTypeSystemDefined)
        [s appendFormat:@" subtype=%d", (int)e.subtype];
    if (is_mouse(t) || t == NSEventTypeScrollWheel) {
        CGEventRef c = e.CGEvent;
        if (c != NULL) {
            CGPoint top = CGEventGetLocation(c);
            CGPoint bottom = CGEventGetUnflippedLocation(c);
            [s appendFormat:@" cg-click-state=%lld cg-continuous=%lld cg-source-is-us=%d "
                            @"cg-window-is-ours=%d cg-y-sum=%.1f",
                            CGEventGetIntegerValueField(c, kCGMouseEventClickState),
                            CGEventGetIntegerValueField(c, kCGScrollWheelEventIsContinuous),
                            CGEventGetIntegerValueField(c, kCGEventSourceUnixProcessID) == getpid(),
                            CGEventGetIntegerValueField(c, kCGMouseEventWindowUnderMousePointer) ==
                                e.windowNumber,
                            top.y + bottom.y];
        }
    }
    probe_note("event", "%s", s.UTF8String);
}

@interface ProbeApp : NSApplication
@end
@implementation ProbeApp
- (void)sendEvent:(NSEvent *)event
{
    BOOL skip = enough(event.type);
    BOOL before = quiet;
    if (!skip)
        print_event(event);
    quiet = skip;
    [super sendEvent:event];
    quiet = before;
}
@end

static void step_note(const char *stage, const char *method)
{
    if (!quiet)
        probe_note("event", "stage=%s method=%s ms=%.1f", stage, method, (ws_now() - zero) * 1000);
}

@interface ProbeWindow : NSWindow
@end
@implementation ProbeWindow
- (BOOL)canBecomeKeyWindow
{
    return YES;
}
- (BOOL)canBecomeMainWindow
{
    return YES;
}
- (void)sendEvent:(NSEvent *)event
{
    step_note("window", type_name(event.type));
    [super sendEvent:event];
}
@end

@interface ProbeView : NSView {
  @public
    int downs, doubles, rights, drag_ups, wheel, keys, repeats, shifted;
    BOOL dragged;
    int colour;
}
@property(copy) NSString *text;
@end

@implementation ProbeView
- (BOOL)acceptsFirstResponder
{
    return YES;
}
- (BOOL)becomeFirstResponder
{
    step_note("view", "becomeFirstResponder");
    return YES;
}
- (BOOL)resignFirstResponder
{
    step_note("view", "resignFirstResponder");
    return YES;
}
- (void)updateTrackingAreas
{
    [super updateTrackingAreas];
    for (NSTrackingArea *a in self.trackingAreas.copy)
        [self removeTrackingArea:a];
    [self addTrackingArea:[[NSTrackingArea alloc]
                              initWithRect:NSZeroRect
                                   options:NSTrackingMouseEnteredAndExited | NSTrackingMouseMoved |
                                           NSTrackingActiveAlways | NSTrackingInVisibleRect
                                     owner:self
                                  userInfo:nil]];
}
- (void)drawRect:(NSRect)dirty
{
    (void)dirty;
    NSArray *colours = @[
        [NSColor systemYellowColor], [NSColor systemGreenColor], [NSColor systemOrangeColor],
        [NSColor systemCyanColor]
    ];
    [(NSColor *)colours[(NSUInteger)colour % colours.count] setFill];
    NSRectFill(self.bounds);
    [self.text drawInRect:NSInsetRect(self.bounds, 24, 24)
           withAttributes:@{
               NSFontAttributeName : [NSFont boldSystemFontOfSize:26],
               NSForegroundColorAttributeName : [NSColor blackColor]
           }];
}
- (BOOL)acceptsFirstMouse:(NSEvent *)event
{
    (void)event;
    step_note("view", "acceptsFirstMouse:");
    return NO;
}
- (void)mouseDown:(NSEvent *)e
{
    step_note("view", "mouseDown:");
    downs++;
    dragged = NO;
    if (e.clickCount == 2)
        doubles++;
}
- (void)mouseDragged:(NSEvent *)e
{
    (void)e;
    step_note("view", "mouseDragged:");
    dragged = YES;
}
- (void)mouseUp:(NSEvent *)e
{
    (void)e;
    step_note("view", "mouseUp:");
    if (dragged)
        drag_ups++;
}
- (void)rightMouseDown:(NSEvent *)e
{
    (void)e;
    step_note("view", "rightMouseDown:");
}
- (void)rightMouseUp:(NSEvent *)e
{
    (void)e;
    step_note("view", "rightMouseUp:");
    rights++;
}
- (void)mouseEntered:(NSEvent *)e
{
    (void)e;
    step_note("view", "mouseEntered:");
}
- (void)mouseExited:(NSEvent *)e
{
    (void)e;
    step_note("view", "mouseExited:");
}
- (void)mouseMoved:(NSEvent *)e
{
    (void)e;
    if (++view_moves <= 3)
        step_note("view", "mouseMoved:");
}
- (void)scrollWheel:(NSEvent *)e
{
    (void)e;
    step_note("view", "scrollWheel:");
    wheel++;
}
- (BOOL)performKeyEquivalent:(NSEvent *)e
{
    (void)e;
    step_note("view", "performKeyEquivalent:");
    return NO;
}
- (void)keyDown:(NSEvent *)e
{
    step_note("view", "keyDown:");
    keys++;
    repeats += e.isARepeat;
    shifted += (e.modifierFlags & NSEventModifierFlagShift) != 0;
}
- (void)keyUp:(NSEvent *)e
{
    (void)e;
    step_note("view", "keyUp:");
}
- (void)flagsChanged:(NSEvent *)e
{
    (void)e;
    step_note("view", "flagsChanged:");
}
@end

static void watch_all(void)
{
    NSArray *names = @[
        NSWindowDidBecomeKeyNotification, NSWindowDidResignKeyNotification,
        NSWindowDidBecomeMainNotification, NSWindowDidResignMainNotification,
        NSWindowWillMoveNotification, NSWindowDidMoveNotification, NSWindowDidResizeNotification,
        NSWindowWillStartLiveResizeNotification, NSWindowDidEndLiveResizeNotification,
        NSWindowWillCloseNotification, NSWindowDidExposeNotification,
        NSApplicationWillBecomeActiveNotification, NSApplicationDidBecomeActiveNotification,
        NSApplicationWillResignActiveNotification, NSApplicationDidResignActiveNotification
    ];
    for (NSString *name in names) {
        __block int count = 0;
        [[NSNotificationCenter defaultCenter]
            addObserverForName:name
                        object:nil
                         queue:nil
                    usingBlock:^(NSNotification *n) {
                      NSString *title =
                          [n.object isKindOfClass:[ProbeWindow class]] ? [n.object title] : @"-";
                      BOOL app = [name hasPrefix:@"NSApplication"];
                      if (!app && [title isEqual:@"-"])
                          return;
                      // A drag repeats these many times; the first few show the order.
                      if (([name isEqual:NSWindowDidMoveNotification] ||
                           [name isEqual:NSWindowDidResizeNotification]) &&
                          ++count > 6)
                          return;
                      probe_note("notification", "name=%s window=%s ms=%.1f", name.UTF8String,
                                 title.UTF8String, (ws_now() - zero) * 1000);
                    }];
    }
}

static ProbeWindow *window(NSString *title, NSRect rect)
{
    ProbeWindow *w = [[ProbeWindow alloc]
        initWithContentRect:rect
                  styleMask:NSWindowStyleMaskTitled | NSWindowStyleMaskClosable |
                            NSWindowStyleMaskResizable | NSWindowStyleMaskMiniaturizable
                    backing:NSBackingStoreBuffered
                      defer:NO];
    w.releasedWhenClosed = NO;
    w.restorable = NO;
    w.animationBehavior = NSWindowAnimationBehaviorNone;
    w.title = title;
    ProbeView *v = [[ProbeView alloc] initWithFrame:NSMakeRect(0, 0, 10, 10)];
    v.text = @"";
    w.contentView = v;
    return w;
}

static void stage(const char *name)
{
    ws_spin(0.4);
    zero = ws_now();
    moves = drags = scrolls = pressures = view_moves = 0;
    probe_note("step", "name=%s", name);
}

static void alone(void)
{
    ProbeWindow *a = window(@"A", NSMakeRect(200, 400, 300, 200));
    ProbeWindow *b = window(@"B", NSMakeRect(560, 400, 300, 200));
    stage("A-make-key-and-front");
    [a makeKeyAndOrderFront:nil];
    probe_note("focus", "same-turn a-key=%d a-main=%d app-active=%d", a.keyWindow, a.mainWindow,
               NSApp.active);
    ws_spin(0.4);
    stage("first-responder");
    probe_note("focus", "made=%d", [a makeFirstResponder:a.contentView]);
    stage("activate-request");
    [NSApp activate];
    ws_spin(1);
    probe_note("focus", "after-request app-active=%d a-key=%d", NSApp.active, a.keyWindow);
    stage("B-make-key-and-front");
    [b makeKeyAndOrderFront:nil];
    probe_note("focus", "same-turn a-key=%d b-key=%d", a.keyWindow, b.keyWindow);
    stage("B-order-out");
    [b orderOut:nil];
    ws_spin(0.3);
    probe_note("focus", "later a-key=%d b-key=%d", a.keyWindow, b.keyWindow);

    stage("self-made-click");
    for (int up = 0; up < 2; up++)
        [NSApp postEvent:[NSEvent mouseEventWithType:up ? NSEventTypeLeftMouseUp
                                                        : NSEventTypeLeftMouseDown
                                            location:NSMakePoint(50, 50)
                                       modifierFlags:0
                                           timestamp:ws_now()
                                        windowNumber:a.windowNumber
                                             context:nil
                                         eventNumber:1
                                          clickCount:1
                                            pressure:up ? 0 : 1]
                 atStart:NO];
    stage("self-made-key");
    for (int up = 0; up < 2; up++)
        [NSApp postEvent:[NSEvent keyEventWithType:up ? NSEventTypeKeyUp : NSEventTypeKeyDown
                                                location:NSZeroPoint
                                           modifierFlags:0
                                               timestamp:ws_now()
                                            windowNumber:a.windowNumber
                                                 context:nil
                                              characters:@"a"
                             charactersIgnoringModifiers:@"a"
                                               isARepeat:NO
                                                 keyCode:0]
                 atStart:NO];
    stage("move-and-resize-by-program");
    [a setFrameOrigin:NSMakePoint(220, 420)];
    [a setFrame:NSMakeRect(220, 420, 360, 240) display:YES];
    stage("close");
    [a close];
    [b close];
    ws_spin(0.3);
}

static void ask(ProbeWindow *w, const char *name, NSString *text, double limit, BOOL (^done)(void))
{
    ProbeView *v = (ProbeView *)w.contentView;
    v.text = [text stringByAppendingString:@"\n\n(If you cannot do this, wait: it moves on.)"];
    v->colour++;
    v.needsDisplay = YES;
    // Each step starts from nothing, so an earlier step's leftovers cannot finish it.
    v->downs = v->doubles = v->rights = v->drag_ups = 0;
    v->wheel = v->keys = v->repeats = v->shifted = 0;
    stage(name);
    BOOL ok = ws_until(limit, done);
    ws_spin(1);
    v.text = ok ? @"Got it. Hands off for a moment..." : @"Moving on...";
    v.needsDisplay = YES;
    ws_spin(1.5);
    probe_note("step", "name=%s done=%d moves=%d drags=%d scrolls=%d", name, ok, moves, drags,
               scrolls);
}

static void frozen(ProbeWindow *w)
{
    ProbeView *v = (ProbeView *)w.contentView;
    v.text =
        @"10 of 10. In 8 seconds this window FREEZES for 12 seconds, on purpose.\n\nWhile frozen: "
        @"click in it twice, type abc, then drag it by its title bar. Look at the pointer.";
    v->colour++;
    v.needsDisplay = YES;
    stage("frozen");
    ws_spin(8);
    CGWindowID number = (CGWindowID)w.windowNumber;
    CGRect start = ws_bounds(ws_info(number));
    __block int changes = 0;
    __block double first = 0;
    __block CGRect last = start;
    __block BOOL stop = NO;
    double from = ws_now();
    NSThread *watcher = [[NSThread alloc] initWithBlock:^{
      while (!stop) {
          CGRect now = ws_bounds(ws_info(number));
          if (!CGRectEqualToRect(now, last)) {
              if (changes++ == 0)
                  first = ws_now() - from;
              last = now;
          }
          usleep(5000);
      }
    }];
    [watcher start];
    probe_note("frozen", "step=main-thread-asleep");
    sleep(12); // no event is taken from the queue
    probe_note("frozen",
               "step=main-thread-awake server-moved-it=%d position-changes=%d "
               "first-after-s=%.1f moved-by=%g,%g client-knows=%d",
               !CGRectEqualToRect(start, last), changes, first, last.origin.x - start.origin.x,
               last.origin.y - start.origin.y, w.frame.origin.x == last.origin.x);
    zero = ws_now();
    ws_spin(2);
    stop = YES;
    probe_note("frozen", "step=events-drained client-knows=%d", w.frame.origin.x == last.origin.x);
}

static void with_person(BOOL rest)
{
    ProbeWindow *w = window(@"GRAPHYX event probe", NSMakeRect(450, 350, 640, 360));
    ProbeView *v = (ProbeView *)w.contentView;
    [w makeKeyAndOrderFront:nil];
    [w makeFirstResponder:v];
    [NSApp activate];
    if (!rest) {
        ask(w, "click", @"1 of 10. Click once in this window.", 120, ^BOOL {
          return v->downs >= 1;
        });
        ask(w, "double-click", @"2 of 10. Double-click in this window.", 45, ^BOOL {
          return v->doubles >= 1;
        });
        ask(w, "right-click", @"3 of 10. Right-click in this window (two-finger click).", 45,
            ^BOOL {
              return v->rights >= 1;
            });
        ask(w, "drag", @"4 of 10. Press inside this text, drag a little, and let go.", 45, ^BOOL {
          return v->drag_ups >= 1;
        });
    }
    ask(w, "scroll", @"5 of 10. Scroll here with two fingers: one quick flick.", 120, ^BOOL {
      return v->wheel >= 5;
    });
    ask(w, "keys", @"6 of 10. Type the letter a. Then hold Shift and type b.", 90, ^BOOL {
      return v->keys >= 2 && v->shifted >= 1;
    });
    ask(w, "key-repeat", @"7 of 10. Hold the letter c down for about two seconds.", 90, ^BOOL {
      return v->repeats >= 3;
    });
    NSRect before = w.frame;
    ask(w, "title-drag",
        @"8 of 10. Move this window by its title bar, then resize it from its "
        @"bottom right corner.",
        90, ^BOOL {
          return !NSEqualPoints(w.frame.origin, before.origin) &&
                 !NSEqualSizes(w.frame.size, before.size) && [NSEvent pressedMouseButtons] == 0;
        });
    __block BOOL left = NO;
    ask(w, "focus",
        @"9 of 10. Click any other window or the desktop, then click back in this "
        @"window twice, slowly.",
        90, ^BOOL {
          if (!NSApp.active)
              left = YES;
          return left && NSApp.active && v->downs >= 1;
        });
    frozen(w);
    v.text = @"Done. Thank you. This window closes by itself.";
    v.needsDisplay = YES;
    ws_spin(2);
    [w close];
}

int main(int argc, char **argv)
{
    probe_enter(argc, argv);
    const char *person = getenv("WS_INTERACTIVE");
    BOOL rest = person != NULL && strcmp(person, "rest") == 0;
    BOOL interactive = rest || (person != NULL && strcmp(person, "1") == 0);
    alarm(interactive ? 900 : 60);
    @autoreleasepool {
        zero = ws_now();
        [ProbeApp sharedApplication];
        ws_app(NSApplicationActivationPolicyRegular);
        probe_note("permission", "listen=%d post=%d", CGPreflightListenEventAccess(),
                   CGPreflightPostEventAccess());
        probe_note("part", "interactive=%d", interactive);
        watch_all();
        if (interactive)
            with_person(rest);
        else
            alone();
    }
    return 0;
}
