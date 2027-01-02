// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// appkit/frames: the geometry of window frames and screens: what a style mask adds around
// the content, where the standard title bar buttons are, the least frame size, the layout
// rectangle, the levels' numbers, and the screen's frame against its visible frame. The
// windows are never ordered in: no picture of a window exists or is taken.

#include "../ak.h"

static void rect(const char *check, const char *what, const char *style, NSRect r)
{
    probe_note(check, "style=%s %s=%g,%g,%gx%g", style, what, r.origin.x, r.origin.y, r.size.width,
               r.size.height);
}

static const struct {
    const char *name;
    NSWindowStyleMask mask;
} STYLES[] = {
    {"borderless", NSWindowStyleMaskBorderless},
    {"titled", NSWindowStyleMaskTitled},
    {"titled-closable", NSWindowStyleMaskTitled | NSWindowStyleMaskClosable},
    {"document", NSWindowStyleMaskTitled | NSWindowStyleMaskClosable |
                     NSWindowStyleMaskMiniaturizable | NSWindowStyleMaskResizable},
    {"document-full-size-content",
     NSWindowStyleMaskTitled | NSWindowStyleMaskClosable | NSWindowStyleMaskMiniaturizable |
         NSWindowStyleMaskResizable | NSWindowStyleMaskFullSizeContentView},
    {"utility",
     NSWindowStyleMaskTitled | NSWindowStyleMaskClosable | NSWindowStyleMaskUtilityWindow},
    {"hud", NSWindowStyleMaskTitled | NSWindowStyleMaskClosable | NSWindowStyleMaskUtilityWindow |
                NSWindowStyleMaskHUDWindow},
    {"unified-compact",
     NSWindowStyleMaskTitled | NSWindowStyleMaskClosable | NSWindowStyleMaskUnifiedTitleAndToolbar},
};
#define STYLE_COUNT (sizeof(STYLES) / sizeof(STYLES[0]))

static void frame_of_content(void)
{
    NSRect content = NSMakeRect(100, 100, 400, 300);
    for (size_t i = 0; i < STYLE_COUNT; i++) {
        NSRect frame = [NSWindow frameRectForContentRect:content styleMask:STYLES[i].mask];
        probe_note("frame", "style=%s left=%g bottom=%g right=%g top=%g min-width-for-title=%g",
                   STYLES[i].name, content.origin.x - frame.origin.x,
                   content.origin.y - frame.origin.y, NSMaxX(frame) - NSMaxX(content),
                   NSMaxY(frame) - NSMaxY(content),
                   [NSWindow minFrameWidthWithTitle:@"Window" styleMask:STYLES[i].mask]);
    }
}

static void buttons(void)
{
    static const struct {
        const char *name;
        NSWindowButton button;
    } kinds[] = {
        {"close", NSWindowCloseButton},
        {"miniaturize", NSWindowMiniaturizeButton},
        {"zoom", NSWindowZoomButton},
        {"document-icon", NSWindowDocumentIconButton},
        {"document-versions", NSWindowDocumentVersionsButton},
    };
    for (size_t i = 0; i < STYLE_COUNT; i++) {
        NSPanel *window = [[NSPanel alloc] initWithContentRect:NSMakeRect(100, 100, 400, 300)
                                                     styleMask:STYLES[i].mask
                                                       backing:NSBackingStoreBuffered
                                                         defer:YES];
        window.releasedWhenClosed = NO;
        window.title = @"Window";
        rect("window", "frame", STYLES[i].name, window.frame);
        rect("window", "content-layout", STYLES[i].name, window.contentLayoutRect);
        rect("window", "content-view", STYLES[i].name, window.contentView.frame);
        probe_note("window",
                   "style=%s min-size=%gx%g content-min-size=%gx%g opaque=%d has-shadow=%d "
                   "can-become-key=%d can-become-main=%d level=%ld",
                   STYLES[i].name, window.minSize.width, window.minSize.height,
                   window.contentMinSize.width, window.contentMinSize.height, window.opaque,
                   window.hasShadow, window.canBecomeKeyWindow, window.canBecomeMainWindow,
                   (long)window.level);
        for (size_t k = 0; k < sizeof(kinds) / sizeof(kinds[0]); k++) {
            NSButton *b = [window standardWindowButton:kinds[k].button];
            if (b == nil) {
                probe_note("button", "style=%s kind=%s present=no", STYLES[i].name, kinds[k].name);
                continue;
            }
            // In the window's own coordinates, from its bottom left.
            NSRect in_window = [b convertRect:b.bounds toView:nil];
            probe_note("button", "style=%s kind=%s present=yes frame=%g,%g,%gx%g hidden=%d",
                       STYLES[i].name, kinds[k].name, in_window.origin.x, in_window.origin.y,
                       in_window.size.width, in_window.size.height, b.hidden);
        }
        // Where a second window of this kind would be put.
        NSPoint next = [window cascadeTopLeftFromPoint:NSMakePoint(200, 600)];
        NSPoint after = [window cascadeTopLeftFromPoint:next];
        probe_note("cascade", "style=%s step=%g,%g", STYLES[i].name, after.x - next.x,
                   after.y - next.y);
    }
}

static void levels(void)
{
    probe_note("level",
               "normal=%ld floating=%ld submenu=%ld torn-off-menu=%ld main-menu=%ld status=%ld "
               "modal-panel=%ld pop-up-menu=%ld screen-saver=%ld",
               (long)NSNormalWindowLevel, (long)NSFloatingWindowLevel, (long)NSSubmenuWindowLevel,
               (long)NSTornOffMenuWindowLevel, (long)NSMainMenuWindowLevel,
               (long)NSStatusWindowLevel, (long)NSModalPanelWindowLevel,
               (long)NSPopUpMenuWindowLevel, (long)NSScreenSaverWindowLevel);
}

static void screens(void)
{
    NSArray<NSScreen *> *all = NSScreen.screens;
    for (NSUInteger i = 0; i < all.count; i++) {
        NSScreen *s = all[i];
        NSRect f = s.frame;
        NSRect v = s.visibleFrame;
        NSEdgeInsets safe = s.safeAreaInsets;
        probe_note("screen",
                   "index=%lu frame=%g,%g,%gx%g visible=%g,%g,%gx%g scale=%g safe=%g,%g,%g,%g "
                   "max-fps=%ld",
                   (unsigned long)i, f.origin.x, f.origin.y, f.size.width, f.size.height,
                   v.origin.x, v.origin.y, v.size.width, v.size.height, s.backingScaleFactor,
                   safe.top, safe.left, safe.bottom, safe.right, (long)s.maximumFramesPerSecond);
    }
    probe_note("menu-bar", "status-bar-thickness=%g", NSStatusBar.systemStatusBar.thickness);
}

int main(int argc, char **argv)
{
    @autoreleasepool {
        ak_start(argc, argv);
        frame_of_content();
        buttons();
        levels();
        screens();
    }
    return 0;
}
