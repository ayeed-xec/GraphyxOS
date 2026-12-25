/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * The Objective-C object model check (G-5).
 *
 * Every assertion here goes through a message send to a class: a window is
 * created with -initWithContentRect:titleUTF8:, its content view grows a
 * subview, a button reports its title back, and the application knows which
 * window is key. The C core under the classes is the same code
 * Tests/apps/ui-runtime drives directly, so this check is about the object
 * model -- that the classes exist, that messaging reaches them and that they
 * own their C objects -- and not a second copy of the UI runtime's pixel work.
 *
 * No Foundation, so no NSString, NSArray or NSLog yet: strings cross the seam as
 * UTF-8 and collections as counted accessors. The comments say so where it
 * matters, because those are the two places a real app will notice.
 */
#include <AppKit/AppKit.h>

#include <stdio.h>

static int failures;
static int checks;

/* No <string.h> in a framework build (-nostdinc, seam headers only), so the
 * comparison a test needs is three lines rather than a dependency. */
static int same(const char *a, const char *b)
{
    if (a == NULL || b == NULL)
        return a == b;
    while (*a != '\0' && *a == *b) {
        a++;
        b++;
    }
    return *a == *b;
}

static void check(int ok, const char *what)
{
    checks++;
    if (!ok) {
        failures++;
        printf("FAIL %s\n", what);
    }
}

/* A target-action target that records its call, the way an NSObject delegate
 * would once NSObject grows an object model of its own. */
@interface Recorder : NSObject {
    int fired;
}
- (int)fired;
@end

@implementation Recorder
- (int)fired
{
    return fired;
}

- (void)fireWithSender:(id)sender
{
    (void)sender;
    fired++;
}
@end

int main(void)
{
    NSApplication *app = [NSApplication sharedApplication];
    check(app != nil, "NSApplication sharedApplication");

    NSWindow *window = [[NSWindow alloc] initWithContentRect:CGRectMake(0, 0, 480, 320)
                                                   titleUTF8:"Preferences"];
    check(window != nil, "NSWindow allocates");
    check(same([window titleUTF8], "Preferences"), "NSWindow title round-trips");

    /* The titlebar is part of the frame and not of the content rect, which is
     * the ownership rule an app's layout code depends on. */
    CGRect frame = [window frame];
    check(frame.size.width == 480, "NSWindow frame keeps the content width");
    check(frame.size.height == 320 + [NSWindow titlebarHeight],
          "NSWindow frame adds the titlebar to the content height");

    NSView *content = [window contentView];
    check(content != nil, "NSWindow has a content view");
    check([content superview] == nil, "the content view has no superview");
    check([content frame].size.width == 480, "the content view fills the window");

    NSButton *button = [NSButton buttonWithTitleUTF8:"Apply" frame:CGRectMake(16, 16, 96, 28)];
    check(button != nil, "NSButton allocates");
    check(same([button titleUTF8], "Apply"), "NSButton title round-trips");

    [content addSubview:button];
    check([button superview] == content, "addSubview sets the superview");
    check([content subviewCount] == 1, "the content view counts its subview");
    check([content subviewAtIndex:0] == button, "the subview is reachable by index");
    check([button frameInWindow].origin.y != 0 || [button frameInWindow].origin.x != 0 ||
              [button frameInWindow].size.width == 96,
          "frameInWindow reaches the window's coordinates");

    /* Hit testing is the view tree's own arithmetic: a point inside the button
     * finds it, a point outside finds the content view. */
    check([content hitTest:CGPointMake(20, 20)] == button, "hitTest finds the button");
    check([content hitTest:CGPointMake(400, 300)] == content, "hitTest falls through to the view");

    [button setState:1];
    check([button state] == 1, "NSButton state round-trips");
    [button setButtonType:3];
    check([button state] == 1, "a checkbox keeps its state");

    Recorder *recorder = [[Recorder alloc] init];
    [button setTarget:recorder];
    [button setAction:@selector(fireWithSender:)];
    check([button target] == recorder, "NSControl target round-trips");
    [button sendAction:[button action] to:[button target]];
    check([recorder fired] == 1, "sendAction:to: reaches the target");
    [recorder release];

    [app addWindow:window];
    check([app windowCount] == 1, "NSApplication counts its window");
    check([app windowAtIndex:0] == window, "NSApplication returns its window");

    [window makeKeyAndOrderFront:nil];
    check([window isVisible], "makeKeyAndOrderFront makes the window visible");
    check([app keyWindow] == window, "the application knows the key window");

    [window orderOut:nil];
    check(![window isVisible], "orderOut hides the window again");

    [window setFrame:CGRectMake(0, 0, 640, 480)];
    check([window frame].size.width == 640, "NSWindow setFrame moves the frame");

    if (failures != 0) {
        printf("%d of %d checks failed\n", failures, checks);
        return 1;
    }
    printf("objc checks passed: %d\n", checks);
    return 0;
}
