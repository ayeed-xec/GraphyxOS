// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// appkit/colors: the components of every public system colour in sRGB, for each
// appearance, and the colours of the public alternating and accent lists. The colour is
// resolved by public API; nothing is drawn.

#include "../ak.h"

#include <objc/message.h>

static void components(const char *check, const char *appearance, const char *name, NSColor *color)
{
    NSColor *c = [color colorUsingColorSpace:[NSColorSpace sRGBColorSpace]];
    if (c == nil) {
        probe_note(check, "appearance=%s name=%s srgb=none type=%ld", appearance, name,
                   (long)color.type);
        return;
    }
    probe_note(check, "appearance=%s name=%s r=%.5f g=%.5f b=%.5f a=%.5f", appearance, name,
               c.redComponent, c.greenComponent, c.blueComponent, c.alphaComponent);
}

static void system_colors(NSAppearanceName appearance)
{
    // Class properties of NSColor that the documentation lists under its system colours.
    NSArray<NSString *> *names = @[
        @"labelColor",
        @"secondaryLabelColor",
        @"tertiaryLabelColor",
        @"quaternaryLabelColor",
        @"quinaryLabelColor",
        @"linkColor",
        @"placeholderTextColor",
        @"windowFrameTextColor",
        @"selectedMenuItemTextColor",
        @"alternateSelectedControlTextColor",
        @"headerTextColor",
        @"separatorColor",
        @"gridColor",
        @"windowBackgroundColor",
        @"underPageBackgroundColor",
        @"controlBackgroundColor",
        @"selectedContentBackgroundColor",
        @"unemphasizedSelectedContentBackgroundColor",
        @"findHighlightColor",
        @"textColor",
        @"textBackgroundColor",
        @"textInsertionPointColor",
        @"selectedTextColor",
        @"selectedTextBackgroundColor",
        @"unemphasizedSelectedTextBackgroundColor",
        @"unemphasizedSelectedTextColor",
        @"controlColor",
        @"controlTextColor",
        @"selectedControlColor",
        @"selectedControlTextColor",
        @"disabledControlTextColor",
        @"keyboardFocusIndicatorColor",
        @"scrubberTexturedBackgroundColor",
        @"controlAccentColor",
        @"highlightColor",
        @"shadowColor",
        @"systemRedColor",
        @"systemGreenColor",
        @"systemBlueColor",
        @"systemOrangeColor",
        @"systemYellowColor",
        @"systemBrownColor",
        @"systemPinkColor",
        @"systemPurpleColor",
        @"systemTealColor",
        @"systemIndigoColor",
        @"systemMintColor",
        @"systemCyanColor",
        @"systemGrayColor",
        @"systemFillColor",
        @"secondarySystemFillColor",
        @"tertiarySystemFillColor",
        @"quaternarySystemFillColor",
        @"quinarySystemFillColor",
        @"blackColor",
        @"whiteColor",
        @"clearColor"
    ];
    ak_with_appearance(appearance, ^{
      for (NSString *name in names) {
          SEL selector = NSSelectorFromString(name);
          if (![NSColor respondsToSelector:selector]) {
              probe_note("system", "appearance=%s name=%s present=no", ak_word(appearance),
                         name.UTF8String);
              continue;
          }
          NSColor *color = ((NSColor * (*)(id, SEL)) objc_msgSend)([NSColor class], selector);
          components("system", ak_word(appearance), name.UTF8String, color);
      }
      NSArray<NSColor *> *rows = NSColor.alternatingContentBackgroundColors;
      for (NSUInteger i = 0; i < rows.count; i++) {
          char label[32];
          snprintf(label, sizeof(label), "alternating-%lu", (unsigned long)i);
          components("system", ak_word(appearance), label, rows[i]);
      }
    });
}

// What the derived forms of a colour are, which controls use for their pressed and
// disabled states.
static void derived(NSAppearanceName appearance)
{
    ak_with_appearance(appearance, ^{
      NSColor *accent = NSColor.controlAccentColor;
      components("derived", ak_word(appearance), "accent-highlight-0.5",
                 [accent highlightWithLevel:0.5]);
      components("derived", ak_word(appearance), "accent-shadow-0.5", [accent shadowWithLevel:0.5]);
      components("derived", ak_word(appearance), "accent-pressed",
                 [accent colorWithSystemEffect:NSColorSystemEffectPressed]);
      components("derived", ak_word(appearance), "accent-disabled",
                 [accent colorWithSystemEffect:NSColorSystemEffectDisabled]);
      components("derived", ak_word(appearance), "accent-rollover",
                 [accent colorWithSystemEffect:NSColorSystemEffectRollover]);
      components("derived", ak_word(appearance), "accent-deep-pressed",
                 [accent colorWithSystemEffect:NSColorSystemEffectDeepPressed]);
    });
}

int main(int argc, char **argv)
{
    @autoreleasepool {
        ak_start(argc, argv);
        // An absent accent key reads as 0, which is also a colour's number: say which.
        probe_note("setting", "accent-set=%d accent=%ld highlight-set=%d",
                   [[NSUserDefaults standardUserDefaults] objectForKey:@"AppleAccentColor"] != nil,
                   (long)[[NSUserDefaults standardUserDefaults] integerForKey:@"AppleAccentColor"],
                   [[NSUserDefaults standardUserDefaults] objectForKey:@"AppleHighlightColor"] !=
                       nil);
        for (NSAppearanceName appearance in ak_appearances()) {
            system_colors(appearance);
            derived(appearance);
        }
    }
    return 0;
}
