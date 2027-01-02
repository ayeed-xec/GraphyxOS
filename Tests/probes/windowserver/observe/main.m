// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// windowserver/observe: five questions the window server design still owes answers,
// each one step. Needs a person for three of them: run with WS_INTERACTIVE=1 in the
// environment; without it, only the steps a person is not needed for run. Public APIs
// and this probe's own windows only; no event tap is added, no permission is asked,
// no picture of the screen is taken, and nothing is read from other programs. Only
// the keys a, b and c are named; any other key is printed as "other". The cursor is
// recorded as size, hotspot and a checksum, never saved as an image.
//
// The five: a press held still for two seconds (claim 41); the pointer's picture;
// menus and sheets; a key held while the active program changes (who gets the
// release); what a program can observe about secure keyboard entry.

#include "../ws.h"
#include <Carbon/Carbon.h>

__asm__(".linker_option \"-framework\", \"Carbon\"");

static double zero;
static int moves;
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
    case NSEventTypeKeyDown:
        return "key-down";
    case NSEventTypeKeyUp:
        return "key-up";
    case NSEventTypeFlagsChanged:
        return "flags-changed";
    case NSEventTypeAppKitDefined:
        return "appkit-defined";
    case NSEventTypeSystemDefined:
        return "system-defined";
    default:
        return "unnamed";
    }
}

static void print_event(NSEvent *e)
{
    NSMutableString *s = [NSMutableString string];
    BOOL mouse = e.type == NSEventTypeLeftMouseDown || e.type == NSEventTypeLeftMouseUp ||
                 e.type == NSEventTypeRightMouseDown || e.type == NSEventTypeRightMouseUp ||
                 e.type == NSEventTypeMouseMoved || e.type == NSEventTypeLeftMouseDragged ||
                 e.type == NSEventTypeRightMouseDragged;
    BOOL key = e.type == NSEventTypeKeyDown || e.type == NSEventTypeKeyUp ||
               e.type == NSEventTypeFlagsChanged;
    [s appendFormat:@"type=%s ms=%.1f age-ms=%.2f window=%s flags=%#lx", type_name(e.type),
                    (ws_now() - zero) * 1000, (ws_now() - e.timestamp) * 1000,
                    e.windowNumber == 0                             ? "none"
                    : [NSApp windowWithWindowNumber:e.windowNumber] ? "own"
                                                                    : "unknown",
                    (unsigned long)(e.modifierFlags &
                                    NSEventModifierFlagDeviceIndependentFlagsMask)];
    if (mouse)
        [s appendFormat:@" at=%.1f,%.1f clicks=%ld pressure=%.2f delta=%.2f,%.2f number=%s",
                        e.locationInWindow.x, e.locationInWindow.y, (long)e.clickCount, e.pressure,
                        e.deltaX, e.deltaY, e.eventNumber != 0 ? "set" : "0"];
    if (key) {
        NSString *c = e.charactersIgnoringModifiers.lowercaseString;
        [s appendFormat:@" key=%s code=%u repeat=%d",
                        ([c isEqual:@"a"] || [c isEqual:@"b"] || [c isEqual:@"c"]) ? c.UTF8String
                                                                                   : "other",
                        e.keyCode, e.isARepeat];
    }
    if (e.type == NSEventTypeAppKitDefined || e.type == NSEventTypeSystemDefined)
        [s appendFormat:@" subtype=%d", (int)e.subtype];
    probe_note("event", "%s", s.UTF8String);
}

static BOOL enough(NSEventType t)
{
    if (t == NSEventTypeMouseMoved)
        return ++moves > 4;
    return NO;
}

@interface ObserveApp : NSApplication
@end
@implementation ObserveApp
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

@interface ObserveView : NSView {
  @public
    int downs, ups;
    BOOL still_done;
    int menu_items;
    BOOL sheet_open, sheet_closed;
}
@property(copy) NSString *text;
@end

@implementation ObserveView
- (BOOL)acceptsFirstResponder
{
    return YES;
}
- (void)drawRect:(NSRect)dirty
{
    (void)dirty;
    [[NSColor windowBackgroundColor] setFill];
    NSRectFill(self.bounds);
    [self.text drawInRect:NSInsetRect(self.bounds, 24, 24)
           withAttributes:@{
               NSFontAttributeName : [NSFont boldSystemFontOfSize:22],
               NSForegroundColorAttributeName : [NSColor labelColor]
           }];
}
- (void)mouseDown:(NSEvent *)e
{
    (void)e;
    downs++;
}
- (void)mouseUp:(NSEvent *)e
{
    (void)e;
    ups++;
}
- (void)keyDown:(NSEvent *)e
{
    (void)e;
}
@end

static ObserveView *view;

static void step_note(const char *name)
{
    ws_spin(0.3);
    zero = ws_now();
    moves = 0;
    probe_note("step", "name=%s", name);
}

// A FNV-1 checksum of a CGImage drawn into a byte buffer: enough to tell two
// cursors apart, never saved as a picture.
static unsigned long long cursor_checksum(CGImageRef image)
{
    if (image == NULL)
        return 0;
    size_t width = CGImageGetWidth(image);
    size_t height = CGImageGetHeight(image);
    if (width == 0 || height == 0 || width > 256 || height > 256)
        return 0;
    unsigned char *bytes = malloc(width * height * 4);
    if (bytes == NULL)
        return 0;
    CGContextRef ctx =
        CGBitmapContextCreate(bytes, width, height, 8, width * 4, CGImageGetColorSpace(image),
                              kCGImageAlphaPremultipliedLast | kCGBitmapByteOrder32Host);
    unsigned long long sum = 0;
    if (ctx != NULL) {
        CGContextSetBlendMode(ctx, kCGBlendModeCopy);
        CGContextDrawImage(ctx, CGRectMake(0, 0, width, height), image);
        for (size_t i = 0; i < width * height * 4; i++)
            sum = (sum * 16777619) ^ bytes[i];
        CFRelease(ctx);
    }
    free(bytes);
    return sum;
}

// The frames of a cursor's picture: what its bitmap says of itself (an animated
// picture says more than one), and 1 for a picture that says nothing.
static unsigned long cursor_frames(NSImage *image)
{
    for (NSImageRep *rep in image.representations) {
        if (![rep isKindOfClass:[NSBitmapImageRep class]])
            continue;
        NSNumber *count = [(NSBitmapImageRep *)rep valueForProperty:NSImageFrameCount];
        if (count != nil)
            return count.unsignedLongValue;
    }
    return 1;
}

// This program's window at the level of a pop-up menu that is on screen, as the
// window server lists it, or nil: AppKit has no public name for a menu's window.
static NSDictionary *menu_window_info(void)
{
    NSArray *list = CFBridgingRelease(
        CGWindowListCopyWindowInfo(kCGWindowListOptionOnScreenOnly, kCGNullWindowID));
    for (NSDictionary *info in list) {
        if ([info[(__bridge NSString *)kCGWindowOwnerPID] intValue] != getpid())
            continue;
        if ([info[(__bridge NSString *)kCGWindowLayer] intValue] ==
            CGWindowLevelForKey(kCGPopUpMenuWindowLevelKey))
            return info;
    }
    return nil;
}

static void describe_cursor(const char *name, NSCursor *cursor)
{
    if (cursor == nil || cursor.image == nil) {
        probe_note("cursor", "name=%s none", name);
        return;
    }
    CGPoint hot = cursor.hotSpot;
    CGImageRef picture = [cursor.image CGImageForProposedRect:NULL context:nil hints:nil];
    probe_note("cursor", "name=%s size=%lux%lu hotspot=%.0f,%.0f checksum=%llu frames=%lu", name,
               (unsigned long)cursor.image.size.width, (unsigned long)cursor.image.size.height,
               hot.x, hot.y, cursor_checksum(picture), cursor_frames(cursor.image));
}

static void cursor_step(void)
{
    step_note("cursor");
    describe_cursor("arrow", NSCursor.arrowCursor);
    describe_cursor("ibeam", NSCursor.IBeamCursor);
    describe_cursor("current-over-view", NSCursor.currentSystemCursor);
    view.text = @"The two cursor lines above were asked without moving the pointer; "
                @"move the pointer over this window and it runs again if asked with "
                @"WS_INTERACTIVE=cursor.";
    view.needsDisplay = YES;
    ws_spin(0.5);
    describe_cursor("current-after-display", NSCursor.currentSystemCursor);
}

static void hold_still_step(void)
{
    step_note("hold-still");
    view->downs = view->ups = 0;
    view.text = @"1 of 3 for you: press the mouse IN THIS WINDOW, hold it perfectly "
                @"STILL for two full seconds, then let go without moving.";
    view.needsDisplay = YES;
    BOOL ok = ws_until(120, ^BOOL {
      return view->downs >= 1 && view->ups >= 1;
    });
    ws_spin(1);
    probe_note("hold-still", "done=%d downs=%d ups=%d", ok, view->downs, view->ups);
    view.text = @"Got it. Thank you.";
    view.needsDisplay = YES;
    ws_spin(1);
}

@interface MenuTarget : NSObject
+ (void)pick:(NSMenuItem *)item;
@end
@implementation MenuTarget
+ (void)pick:(NSMenuItem *)item
{
    probe_note("menu", "picked=%ld ms=%.1f", (long)item.tag, (ws_now() - zero) * 1000);
}
@end

static void menu_step(void)
{
    step_note("menu");
    NSMenu *menu = [[NSMenu alloc] initWithTitle:@"observe"];
    for (long i = 0; i < 3; i++) {
        NSMenuItem *item =
            [[NSMenuItem alloc] initWithTitle:[NSString stringWithFormat:@"item %ld", i]
                                       action:@selector(pick:)
                                keyEquivalent:@""];
        item.tag = i;
        item.target = [MenuTarget class];
        [menu addItem:item];
    }
    // A timer in the common modes fires while the menu tracks, so the probe can say
    // what it saw during the tracking loop, not only after it.
    __block int tracking_ticks = 0;
    NSTimer *timer = [NSTimer timerWithTimeInterval:0.25
                                            repeats:YES
                                              block:^(NSTimer *fired) {
                                                (void)fired;
                                                if (menu_window_info() != nil)
                                                    tracking_ticks++;
                                              }];
    [[NSRunLoop mainRunLoop] addTimer:timer forMode:NSRunLoopCommonModes];
    view.text = @"2 of 3 for you: click the item you like in the menu that opens "
                @"(any one is fine).";
    view.needsDisplay = YES;
    [menu popUpMenuPositioningItem:nil atLocation:NSMakePoint(80, 80) inView:view];
    [timer invalidate];
    ws_spin(0.5);
    NSDictionary *menu_window = menu_window_info();
    if (menu_window != nil)
        probe_note("menu", "menu-window level=%g ours=%d onscreen=%d",
                   [menu_window[(__bridge NSString *)kCGWindowLayer] doubleValue],
                   [NSApp windowWithWindowNumber:[menu_window[(__bridge NSString *)kCGWindowNumber]
                                                     integerValue]] != nil,
                   ws_onscreen(menu_window));
    probe_note("menu", "tracking-ticks=%d", tracking_ticks);
}

static void sheet_step(void)
{
    // A sheet: what level, whether it is key while up, what ending it sends.
    step_note("sheet");
    NSWindow *sheet = [[NSWindow alloc] initWithContentRect:NSMakeRect(0, 0, 240, 120)
                                                  styleMask:NSWindowStyleMaskTitled
                                                    backing:NSBackingStoreBuffered
                                                      defer:NO];
    sheet.title = @"sheet";
    NSTextField *field = [[NSTextField alloc] initWithFrame:NSMakeRect(20, 60, 200, 24)];
    NSButton *close = [[NSButton alloc] initWithFrame:NSMakeRect(20, 20, 120, 32)];
    close.title = @"Close sheet";
    close.bezelStyle = NSBezelStyleRounded;
    close.keyEquivalent = @"\r";
    [close setTarget:sheet];
    [close setAction:@selector(performClose:)];
    NSView *content = [[NSView alloc] initWithFrame:NSMakeRect(0, 0, 240, 120)];
    [content addSubview:field];
    [content addSubview:close];
    sheet.contentView = content;
    view->sheet_open = view->sheet_closed = NO;
    [view.window beginSheet:sheet
          completionHandler:^(NSModalResponse code) {
            probe_note("sheet", "ended code=%ld ms=%.1f", (long)code, (ws_now() - zero) * 1000);
            view->sheet_closed = YES;
          }];
    ws_spin(0.5);
    probe_note("sheet",
               "open level=%g key-is-sheet=%d window-is-ours=%d onscreen=%d field-first=%d",
               (double)sheet.level, (BOOL)(NSApp.keyWindow == sheet),
               [NSApp windowWithWindowNumber:sheet.windowNumber] != nil,
               ws_onscreen(ws_info(sheet.windowNumber)), field.currentEditor == nil);
    probe_note("sheet", "send close-button now");
    ws_until(60, ^BOOL {
      return view->sheet_closed;
    });
    ws_spin(0.5);
    probe_note("sheet", "after key=%d", (BOOL)(NSApp.keyWindow == view.window));
}

static void key_away_step(void)
{
    step_note("key-away");
    view.text = @"3 of 3 for you: hold the letter A down NOW, keep it down while you "
                @"click any OTHER program's window (or the desktop), then let A go "
                @"there.";
    view.needsDisplay = YES;
    BOOL ok = ws_until(180, ^BOOL {
      return !NSApp.active && (ws_now() - zero) > 2;
    });
    // The release happens while another program is active; what arrives afterwards,
    // and how old it is, is the answer.
    double from = ws_now();
    ws_spin(3);
    probe_note("key-away", "inactive-seen=%d wait-s=%.1f", ok, ws_now() - from);
    view.text = @"Done. Thank you.";
    view.needsDisplay = YES;
    ws_spin(1);
}

static void secure_step(void)
{
    step_note("secure");
    probe_note("secure", "listen-preflight=%d post-preflight=%d secure-before=%d",
               CGPreflightListenEventAccess(), CGPreflightPostEventAccess(),
               IsSecureEventInputEnabled());
    EnableSecureEventInput();
    probe_note("secure", "enabled=%d", IsSecureEventInputEnabled());
    view.text = @"Type a, then b, then c, in the small field that just opened. "
                @"Nothing else.";
    view.needsDisplay = YES;
    NSWindow *small = [[NSWindow alloc] initWithContentRect:NSMakeRect(500, 300, 240, 90)
                                                  styleMask:NSWindowStyleMaskTitled
                                                    backing:NSBackingStoreBuffered
                                                      defer:NO];
    small.title = @"type here";
    NSTextField *field = [[NSTextField alloc] initWithFrame:NSMakeRect(16, 40, 200, 24)];
    small.contentView = field;
    [small makeKeyAndOrderFront:nil];
    [small makeFirstResponder:field];
    ws_until(60, ^BOOL {
      return field.stringValue.length >= 3;
    });
    // What our own program received is printed as a length only, per the house rule;
    // what the field holds is never printed.
    probe_note("secure", "typed-length=%lu secure-still=%d",
               (unsigned long)field.stringValue.length, IsSecureEventInputEnabled());
    [small close];
    DisableSecureEventInput();
    probe_note("secure", "after=%d", IsSecureEventInputEnabled());
}

int main(int argc, char **argv)
{
    probe_enter(argc, argv);
    const char *person = getenv("WS_INTERACTIVE");
    BOOL interactive = person != NULL && strcmp(person, "1") == 0;
    alarm(interactive ? 900 : 60);
    @autoreleasepool {
        NSOperatingSystemVersion v = NSProcessInfo.processInfo.operatingSystemVersion;
        probe_note("system", "version=%ld.%ld.%ld kernel=%s word=%lu", (long)v.majorVersion,
                   (long)v.minorVersion, (long)v.patchVersion, geteuid() == 0 ? "root" : "user",
                   sizeof(void *) * 8);
        zero = ws_now();
        [ObserveApp sharedApplication];
        ws_app(NSApplicationActivationPolicyRegular);
        probe_note("part", "interactive=%d", interactive);
        NSWindow *window = [[NSWindow alloc]
            initWithContentRect:NSMakeRect(420, 340, 700, 420)
                      styleMask:NSWindowStyleMaskTitled | NSWindowStyleMaskClosable |
                                NSWindowStyleMaskResizable
                        backing:NSBackingStoreBuffered
                          defer:NO];
        window.title = @"GRAPHYX observe probe";
        view = [[ObserveView alloc] initWithFrame:NSMakeRect(0, 0, 10, 10)];
        view.text = interactive ? @"Follow the numbered steps as they appear."
                                : @"This run asks only what needs no person. Run again with "
                                  @"WS_INTERACTIVE=1 for the rest.";
        window.contentView = view;
        [window makeKeyAndOrderFront:nil];
        [NSApp activate];
        cursor_step();
        if (interactive) {
            hold_still_step();
            menu_step();
            sheet_step();
            key_away_step();
            secure_step();
        }
        else {
            sheet_step();
            secure_step();
        }
        view.text = @"Done. This window closes by itself.";
        view.needsDisplay = YES;
        ws_spin(1.5);
        [window close];
    }
    return 0;
}
