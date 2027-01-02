// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// appkit/menus: the geometry of menus as public API reports it: the size a menu asks for
// with a given set of items, from which the height of an item, of a separator, the
// paddings and the columns follow by difference; the fonts; the bar's height. No menu is
// opened and nothing is drawn.

#include "../ak.h"

static NSMenuItem *item(NSString *title, NSString *key)
{
    return [[NSMenuItem alloc] initWithTitle:title action:NULL keyEquivalent:key];
}

static NSMenu *menu_of(NSArray<NSMenuItem *> *items)
{
    NSMenu *menu = [[NSMenu alloc] initWithTitle:@"Menu"];
    menu.autoenablesItems = NO;
    for (NSMenuItem *i in items)
        [menu addItem:i];
    return menu;
}

static void size_line(const char *check, const char *what, NSMenu *menu)
{
    NSSize size = menu.size;
    probe_note(check, "case=%s items=%ld size=%gx%g minimum-width=%g", what,
               (long)menu.numberOfItems, size.width, size.height, menu.minimumWidth);
}

// Heights: the same item once to eight times, then with separators between.
static void heights(void)
{
    size_line("height", "empty", menu_of(@[]));
    for (int n = 1; n <= 8; n++) {
        NSMutableArray<NSMenuItem *> *items = [NSMutableArray array];
        for (int i = 0; i < n; i++)
            [items addObject:item(@"Item", @"")];
        char what[32];
        snprintf(what, sizeof(what), "items-%d", n);
        size_line("height", what, menu_of(items));
    }
    size_line("height", "item-separator-item",
              menu_of(@[ item(@"Item", @""), [NSMenuItem separatorItem], item(@"Item", @"") ]));
    size_line("height", "item-2-separators-item", menu_of(@[
                  item(@"Item", @""), [NSMenuItem separatorItem], [NSMenuItem separatorItem],
                  item(@"Item", @"")
              ]));
    size_line("height", "separator-only", menu_of(@[ [NSMenuItem separatorItem] ]));
    size_line("height", "section-header-item",
              menu_of(@[ [NSMenuItem sectionHeaderWithTitle:@"Header"], item(@"Item", @"") ]));
}

// Widths: titles of several lengths beside the width of the text alone, and what a key
// equivalent, a submenu, a state mark, an indentation and an image add.
static void widths(void)
{
    NSFont *font = [NSFont menuFontOfSize:0];
    for (NSString *title in @[ @"", @"O", @"Item", @"A longer title of words" ]) {
        CGFloat text = [title sizeWithAttributes:@{NSFontAttributeName : font}].width;
        NSMenu *menu = menu_of(@[ item(title, @"") ]);
        probe_note("width", "case=title characters=%lu text=%g menu=%g",
                   (unsigned long)title.length, text, menu.size.width);
    }

    size_line("width", "plain", menu_of(@[ item(@"Item", @"") ]));
    size_line("width", "key-n", menu_of(@[ item(@"Item", @"n") ]));
    NSMenuItem *shifted = item(@"Item", @"N");
    size_line("width", "key-shift-n", menu_of(@[ shifted ]));
    NSMenuItem *all = item(@"Item", @"n");
    all.keyEquivalentModifierMask = NSEventModifierFlagCommand | NSEventModifierFlagOption |
                                    NSEventModifierFlagControl | NSEventModifierFlagShift;
    size_line("width", "key-all-modifiers-n", menu_of(@[ all ]));

    NSMenuItem *parent = item(@"Item", @"");
    parent.submenu = menu_of(@[ item(@"Item", @"") ]);
    size_line("width", "submenu", menu_of(@[ parent ]));

    NSMenuItem *on = item(@"Item", @"");
    on.state = NSControlStateValueOn;
    size_line("width", "state-on", menu_of(@[ on ]));
    NSMenu *no_state = menu_of(@[ item(@"Item", @"") ]);
    no_state.showsStateColumn = NO;
    size_line("width", "no-state-column", no_state);

    for (NSInteger level = 1; level <= 3; level++) {
        NSMenuItem *indented = item(@"Item", @"");
        indented.indentationLevel = level;
        char what[32];
        snprintf(what, sizeof(what), "indentation-%ld", (long)level);
        size_line("width", what, menu_of(@[ indented ]));
    }

    // An image of ours: an empty picture of 16 by 16 points.
    NSMenuItem *pictured = item(@"Item", @"");
    pictured.image = [[NSImage alloc] initWithSize:NSMakeSize(16, 16)];
    size_line("width", "image-16", menu_of(@[ pictured ]));
    NSMenuItem *tall = item(@"Item", @"");
    tall.image = [[NSImage alloc] initWithSize:NSMakeSize(32, 32)];
    size_line("width", "image-32", menu_of(@[ tall ]));

    NSMenu *wide = menu_of(@[ item(@"Item", @"") ]);
    wide.minimumWidth = 300;
    size_line("width", "minimum-300", wide);
}

static void fonts_and_bar(void)
{
    NSFont *menu = [NSFont menuFontOfSize:0];
    NSFont *bar = [NSFont menuBarFontOfSize:0];
    probe_note("font", "kind=menu point-size=%g ascender=%g descender=%g leading=%g",
               menu.pointSize, menu.ascender, menu.descender, menu.leading);
    probe_note("font", "kind=menu-bar point-size=%g ascender=%g descender=%g leading=%g",
               bar.pointSize, bar.ascender, bar.descender, bar.leading);
    // menuBarHeight is documented to be 0 for a menu that is not the main menu, so it is
    // asked three ways: of a loose menu, of that menu once it is this program's main menu,
    // and as what the main screen keeps free at its top.
    NSMenu *main_menu = menu_of(@[ item(@"Item", @"") ]);
    CGFloat loose = main_menu.menuBarHeight;
    bool had_main = NSApp.mainMenu != nil;
    NSApp.mainMenu = main_menu;
    NSScreen *screen = NSScreen.screens.firstObject;
    probe_note("bar",
               "loose-menu=%g as-main-menu=%g main-menu-before=%d status-bar-thickness=%g "
               "screen-top-kept=%g safe-area-top=%g",
               loose, NSApp.mainMenu.menuBarHeight, had_main, NSStatusBar.systemStatusBar.thickness,
               screen != nil ? NSMaxY(screen.frame) - NSMaxY(screen.visibleFrame) : -1,
               screen != nil ? screen.safeAreaInsets.top : -1);
    for (NSControlSize size = NSControlSizeRegular; size <= NSControlSizeLarge; size++) {
        NSPopUpButton *popup = [[NSPopUpButton alloc] initWithFrame:NSZeroRect pullsDown:NO];
        popup.controlSize = size;
        popup.font = [NSFont menuFontOfSize:[NSFont systemFontSizeForControlSize:size]];
        [popup addItemWithTitle:@"Item"];
        [popup addItemWithTitle:@"Item 2"];
        probe_note("pop-up", "size=%s menu=%gx%g", ak_size_name(size), popup.menu.size.width,
                   popup.menu.size.height);
    }
}

int main(int argc, char **argv)
{
    @autoreleasepool {
        ak_start(argc, argv);
        heights();
        widths();
        fonts_and_bar();
    }
    return 0;
}
