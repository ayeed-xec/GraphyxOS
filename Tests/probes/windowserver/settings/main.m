// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// windowserver/settings: what the user's settings for keys and pointer are called and hold (R500),
// and how far the pointer goes for a movement of the mouse (R501). It changes no setting. Only the
// settings named here are read, no device is opened, and nothing asks for a permission. A mouse is
// known by its resolution and its report interval alone.
//   - Without a person it prints the settings once.
//   - WS_INTERACTIVE=1 asks a person to move the mouse for 30 seconds, and prints the pointer
//     events over its own window.
//   - WS_INTERACTIVE=change asks the person to change settings in System Settings too, and prints
//     what it sees. Only for an account that was made for this and is deleted after it: what was
//     changed stays so when the run is stopped. At the end it waits until all is as it was.

#include "../ws.h"
#include <IOKit/IOKitLib.h>

__asm__(".linker_option \"-framework\", \"IOKit\"");

// kCGEventUnacceleratedPointerMovementX and Y of CGEventTypes.h, which older SDKs lack.
enum { UNACCELERATED_X = 170, UNACCELERATED_Y = 171 };

static double zero;

// ---- the settings ----

static NSArray<NSString *> *names(void)
{
    return @[
        @"KeyRepeat", @"InitialKeyRepeat", @"ApplePressAndHoldEnabled", @"com.apple.mouse.scaling",
        @"com.apple.mouse.linear", @"com.apple.scrollwheel.scaling", @"com.apple.trackpad.scaling",
        @"com.apple.swipescrolldirection", @"com.apple.keyboard.fnState",
        @"com.apple.mouse.doubleClickThreshold"
    ];
}

static NSString *number_text(id value)
{
    if (value == nil)
        return @"none";
    return [value isKindOfClass:[NSNumber class]] ? [value description] : @"not-a-number";
}

static void read_names(NSMutableDictionary<NSString *, NSString *> *out)
{
    for (NSString *name in names()) {
        CFPropertyListRef value =
            CFPreferencesCopyValue((__bridge CFStringRef)name, kCFPreferencesAnyApplication,
                                   kCFPreferencesCurrentUser, kCFPreferencesAnyHost);
        out[[@"global." stringByAppendingString:name]] = number_text(CFBridgingRelease(value));
    }
}

static void read_registry(NSMutableDictionary<NSString *, NSString *> *out)
{
    io_service_t system =
        IOServiceGetMatchingService(kIOMainPortDefault, IOServiceMatching("IOHIDSystem"));
    if (system == IO_OBJECT_NULL)
        return;
    CFTypeRef value = IORegistryEntryCreateCFProperty(system, CFSTR("HIDParameters"), NULL, 0);
    IOObjectRelease(system);
    NSDictionary *parameters = CFBridgingRelease(value);
    if (![parameters isKindOfClass:[NSDictionary class]])
        return;
    for (NSString *key in parameters) {
        if ([parameters[key] isKindOfClass:[NSNumber class]]) // and none of the tables
            out[[@"system." stringByAppendingString:key]] = number_text(parameters[key]);
    }
}

static NSDictionary<NSString *, NSString *> *settings(void)
{
    NSMutableDictionary<NSString *, NSString *> *all = [NSMutableDictionary dictionary];
    read_names(all);
    read_registry(all);
    all[@"appkit.keyRepeatDelay"] = @(NSEvent.keyRepeatDelay).description;
    all[@"appkit.keyRepeatInterval"] = @(NSEvent.keyRepeatInterval).description;
    all[@"appkit.doubleClickInterval"] = @(NSEvent.doubleClickInterval).description;
    return all;
}

static NSDictionary<NSString *, NSString *> *seen;

// Prints what is new since the last call, which the first time is everything.
static void settings_step(void)
{
    NSDictionary<NSString *, NSString *> *now = settings();
    for (NSString *key in [now.allKeys sortedArrayUsingSelector:@selector(compare:)]) {
        if (![now[key] isEqual:seen[key]])
            probe_note("setting", "t=%.3f name=%s value=%s", ws_now() - zero, key.UTF8String,
                       now[key].UTF8String);
    }
    seen = now;
}

static void mice_step(void)
{
    io_iterator_t each = IO_OBJECT_NULL;
    if (IOServiceGetMatchingServices(kIOMainPortDefault, IOServiceMatching("IOHIDEventService"),
                                     &each) != KERN_SUCCESS)
        return;
    for (io_service_t one; (one = IOIteratorNext(each)) != IO_OBJECT_NULL; IOObjectRelease(one)) {
        NSNumber *resolution = CFBridgingRelease(
            IORegistryEntryCreateCFProperty(one, CFSTR("HIDPointerResolution"), NULL, 0));
        NSNumber *interval = CFBridgingRelease(
            IORegistryEntryCreateCFProperty(one, CFSTR("ReportInterval"), NULL, 0));
        if (resolution != nil)
            probe_note("pointer", "resolution=%s interval=%s", number_text(resolution).UTF8String,
                       number_text(interval).UTF8String);
    }
    IOObjectRelease(each);
}

// ---- the pointer ----

@interface SettingsView : NSView
@property(copy) NSString *text;
@end

@implementation SettingsView
- (void)drawRect:(NSRect)dirty
{
    (void)dirty;
    [NSColor.windowBackgroundColor setFill];
    NSRectFill(self.bounds);
    [self.text drawInRect:NSInsetRect(self.bounds, 24, 24)
           withAttributes:@{
               NSFontAttributeName : [NSFont systemFontOfSize:20],
               NSForegroundColorAttributeName : NSColor.textColor
           }];
}
- (void)mouseMoved:(NSEvent *)event
{
    CGEventRef raw = event.CGEvent;
    if (raw == NULL)
        return;
    const CGPoint place = CGEventGetLocation(raw);
    probe_note("moved", "t=%.4f delta=%g,%g raw=%g,%g at=%.3f,%.3f", event.timestamp - zero,
               event.deltaX, event.deltaY,
               CGEventGetDoubleValueField(raw, (CGEventField)UNACCELERATED_X),
               CGEventGetDoubleValueField(raw, (CGEventField)UNACCELERATED_Y), place.x, place.y);
}
@end

static SettingsView *view;

static void ask(const char *step, NSString *text, double seconds)
{
    view.text = text;
    view.needsDisplay = YES;
    probe_note("step", "t=%.3f name=%s", ws_now() - zero, step);
    for (double end = ws_now() + seconds; ws_now() < end;) {
        ws_spin(0.5);
        settings_step();
    }
}

static NSString *const moving =
    @"Move the mouse inside this window for 30 seconds: first as slowly as you can, then faster "
    @"and faster, to the left, right, up and down.";

static void change_steps(void)
{
    NSDictionary<NSString *, NSString *> *before = seen;
    ask("keys",
        @"Open System Settings, Keyboard. Move \"Key repeat rate\" to each end, and then \"Delay "
        @"until repeat\" to each end. Put both back. You have 90 seconds.",
        90);
    ask("to-slowest", @"Open Mouse in System Settings. Set \"Tracking speed\" to the slowest.", 25);
    ask("move-slowest", moving, 30);
    ask("to-fastest", @"Set \"Tracking speed\" to the fastest.", 25);
    ask("move-fastest", moving, 30);
    ask("to-linear", @"Under Advanced, switch \"Pointer acceleration\" off.", 25);
    ask("move-linear", moving, 30);
    for (int i = 0; i < 24 && ![seen isEqual:before]; i++)
        ask("back", @"Put the speed and the acceleration back as they were.", 5);
    probe_note("back", "all=%d", [seen isEqual:before]);
}

int main(int argc, char **argv)
{
    probe_enter(argc, argv);
    const char *person = getenv("WS_INTERACTIVE");
    const BOOL change = person != NULL && strcmp(person, "change") == 0;
    const BOOL interactive = change || (person != NULL && strcmp(person, "1") == 0);
    alarm(interactive ? 600 : 60);
    @autoreleasepool {
        zero = ws_now();
        ws_app(interactive ? NSApplicationActivationPolicyRegular
                           : NSApplicationActivationPolicyAccessory);
        probe_note("part", "interactive=%d change=%d", interactive, change);
        settings_step();
        mice_step();
        if (interactive) {
            NSWindow *window = ws_window(NSMakeRect(200, 200, 900, 600), NSWindowStyleMaskTitled);
            window.title = @"GRAPHYX settings probe";
            window.acceptsMouseMovedEvents = YES;
            view = [[SettingsView alloc] initWithFrame:NSMakeRect(0, 0, 10, 10)];
            window.contentView = view;
            [window makeFirstResponder:view];
            [window makeKeyAndOrderFront:nil];
            [NSApp activate];
            ask("move-as-set", moving, 30);
            if (change)
                change_steps();
            [window close];
        }
    }
    return 0;
}
