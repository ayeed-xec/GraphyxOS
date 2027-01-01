// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// Shared by the appkit probes. They measure geometry, colours and names through public
// API and print numbers only: no picture is written anywhere, no window is put on the
// screen, no other program's window is looked at, and nothing needs a permission.

#ifndef APPKIT_AK_H
#define APPKIT_AK_H

#import <AppKit/AppKit.h>

#include "../probe.h"

// run.sh links Foundation only, so the object file itself names what else it needs.
__asm__(".linker_option \"-framework\", \"AppKit\"");
__asm__(".linker_option \"-framework\", \"CoreGraphics\"");

// The appearances whose numbers are recorded, by their public names.
static inline NSArray<NSAppearanceName> *ak_appearances(void)
{
    return @[
        NSAppearanceNameAqua, NSAppearanceNameDarkAqua,
        NSAppearanceNameAccessibilityHighContrastAqua,
        NSAppearanceNameAccessibilityHighContrastDarkAqua
    ];
}

// Runs the block with the appearance current, for drawing and for dynamic colours.
static inline void ak_with_appearance(NSAppearanceName name, void (^block)(void))
{
    [[NSAppearance appearanceNamed:name] performAsCurrentDrawingAppearance:block];
}

static inline const char *ak_size_name(NSControlSize size)
{
    switch (size) {
    case NSControlSizeMini:
        return "mini";
    case NSControlSizeSmall:
        return "small";
    case NSControlSizeRegular:
        return "regular";
    case NSControlSizeLarge:
        return "large";
    default:
        return "other";
    }
}

// A name for a line: spaces would split the key=value form.
static inline const char *ak_word(NSString *s)
{
    return [[s stringByReplacingOccurrencesOfString:@" " withString:@"_"] UTF8String];
}

// An application object without a Dock icon, a menu bar or activation.
static inline void ak_start(int argc, char **argv)
{
    probe_enter(argc, argv);
    [NSApplication sharedApplication];
    [NSApp setActivationPolicy:NSApplicationActivationPolicyProhibited];
}

#endif
