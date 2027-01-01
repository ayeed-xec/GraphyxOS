// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// appkit/metrics: the geometry of standard controls as public API reports it, for each
// control size: intrinsic and fitting sizes, alignment rectangle insets, baselines, the
// rectangles a cell gives for its parts, and the font each control chooses. No control is
// put in a window on the screen and nothing is drawn.

#include "../ak.h"

static const NSControlSize SIZES[] = {NSControlSizeMini, NSControlSizeSmall, NSControlSizeRegular,
                                      NSControlSizeLarge};
#define SIZE_COUNT (sizeof(SIZES) / sizeof(SIZES[0]))

static void view_line(const char *check, const char *kind, NSControlSize size, NSView *view)
{
    NSSize intrinsic = view.intrinsicContentSize;
    NSSize fitting = view.fittingSize;
    NSEdgeInsets insets = view.alignmentRectInsets;
    probe_note(check,
               "kind=%s size=%s intrinsic=%gx%g fitting=%gx%g insets=%g,%g,%g,%g first-baseline=%g "
               "last-baseline=%g",
               kind, ak_size_name(size), intrinsic.width, intrinsic.height, fitting.width,
               fitting.height, insets.top, insets.left, insets.bottom, insets.right,
               view.firstBaselineOffsetFromTop, view.lastBaselineOffsetFromBottom);
}

static void font_line(const char *check, const char *kind, NSControlSize size, NSFont *font)
{
    if (font == nil) {
        probe_note(check, "kind=%s size=%s font=none", kind, ak_size_name(size));
        return;
    }
    // Sizes and line metrics only: no name of a face, no glyph, no outline.
    probe_note(check,
               "kind=%s size=%s point-size=%g ascender=%g descender=%g leading=%g cap-height=%g "
               "x-height=%g",
               kind, ak_size_name(size), font.pointSize, font.ascender, font.descender,
               font.leading, font.capHeight, font.xHeight);
}

static void cell_line(const char *check, const char *kind, NSControlSize size, NSControl *control)
{
    NSCell *cell = control.cell;
    if (cell == nil)
        return;
    NSRect bounds = NSMakeRect(
        0, 0, 200,
        control.intrinsicContentSize.height > 0 ? control.intrinsicContentSize.height : 22);
    NSSize cell_size = cell.cellSize;
    NSRect drawing = [cell drawingRectForBounds:bounds];
    NSRect title = [cell titleRectForBounds:bounds];
    NSRect image = [cell imageRectForBounds:bounds];
    probe_note(check,
               "kind=%s size=%s bounds=%gx%g cell-size=%gx%g drawing=%g,%g,%gx%g title=%g,%g,%gx%g "
               "image=%g,%g,%gx%g",
               kind, ak_size_name(size), bounds.size.width, bounds.size.height, cell_size.width,
               cell_size.height, drawing.origin.x, drawing.origin.y, drawing.size.width,
               drawing.size.height, title.origin.x, title.origin.y, title.size.width,
               title.size.height, image.origin.x, image.origin.y, image.size.width,
               image.size.height);
}

static void control(const char *kind, NSControlSize size, NSControl *c)
{
    c.controlSize = size;
    c.font = [NSFont systemFontOfSize:[NSFont systemFontSizeForControlSize:size]];
    [c sizeToFit];
    NSRect frame = c.frame;
    view_line("control", kind, size, c);
    probe_note("fit", "kind=%s size=%s size-to-fit=%gx%g", kind, ak_size_name(size),
               frame.size.width, frame.size.height);
    cell_line("cell", kind, size, c);
}

// The same title in every button, so widths can be compared: one short word of ours.
static NSString *const TITLE = @"Button";

static void buttons(NSControlSize size)
{
    static const struct {
        const char *name;
        NSBezelStyle style;
    } styles[] = {
        {"push", NSBezelStylePush},
        {"flexible-push", NSBezelStyleFlexiblePush},
        {"disclosure", NSBezelStyleDisclosure},
        {"circular", NSBezelStyleCircular},
        {"help", NSBezelStyleHelpButton},
        {"small-square", NSBezelStyleSmallSquare},
        {"toolbar", NSBezelStyleToolbar},
        {"accessory-bar-action", NSBezelStyleAccessoryBarAction},
        {"accessory-bar", NSBezelStyleAccessoryBar},
        {"push-disclosure", NSBezelStylePushDisclosure},
        {"badge", NSBezelStyleBadge},
    };
    for (size_t i = 0; i < sizeof(styles) / sizeof(styles[0]); i++) {
        NSButton *b = [NSButton buttonWithTitle:TITLE target:nil action:NULL];
        b.bezelStyle = styles[i].style;
        char kind[64];
        snprintf(kind, sizeof(kind), "button-%s", styles[i].name);
        control(kind, size, b);
    }
    control("checkbox", size, [NSButton checkboxWithTitle:TITLE target:nil action:NULL]);
    control("radio", size, [NSButton radioButtonWithTitle:TITLE target:nil action:NULL]);
}

// How a width follows its title: the title's own width beside the control's, for titles of
// several lengths, so that the padding is known apart from the text.
static void widths(NSControlSize size)
{
    NSFont *font = [NSFont systemFontOfSize:[NSFont systemFontSizeForControlSize:size]];
    for (NSString *title in @[ @"", @"O", @"OK", @"Button", @"A longer title of words" ]) {
        CGFloat text = [title sizeWithAttributes:@{NSFontAttributeName : font}].width;
        NSButton *push = [NSButton buttonWithTitle:title target:nil action:NULL];
        NSButton *check = [NSButton checkboxWithTitle:title target:nil action:NULL];
        NSTextField *label = [NSTextField labelWithString:title];
        NSPopUpButton *popup = [[NSPopUpButton alloc] initWithFrame:NSZeroRect pullsDown:NO];
        [popup addItemWithTitle:title.length > 0 ? title : @" "];
        NSSegmentedControl *segmented =
            [NSSegmentedControl segmentedControlWithLabels:@[ title ]
                                              trackingMode:NSSegmentSwitchTrackingSelectOne
                                                    target:nil
                                                    action:NULL];
        for (NSControl *c in @[ push, check, label, popup, segmented ]) {
            c.controlSize = size;
            c.font = font;
        }
        probe_note("width",
                   "size=%s characters=%lu text=%g push=%g checkbox=%g label=%g pop-up=%g "
                   "segment=%g",
                   ak_size_name(size), (unsigned long)title.length, text,
                   push.intrinsicContentSize.width, check.intrinsicContentSize.width,
                   label.intrinsicContentSize.width, popup.intrinsicContentSize.width,
                   segmented.intrinsicContentSize.width);
    }
}

static void others(NSControlSize size)
{
    control("label", size, [NSTextField labelWithString:TITLE]);
    control("text-field", size, [NSTextField textFieldWithString:TITLE]);
    control("secure-field", size, [[NSSecureTextField alloc] initWithFrame:NSZeroRect]);
    control("search-field", size, [[NSSearchField alloc] initWithFrame:NSZeroRect]);
    control("combo-box", size, [[NSComboBox alloc] initWithFrame:NSZeroRect]);
    control("date-picker", size, [[NSDatePicker alloc] initWithFrame:NSZeroRect]);
    control("color-well", size, [[NSColorWell alloc] initWithFrame:NSZeroRect]);
    control("level-indicator", size, [[NSLevelIndicator alloc] initWithFrame:NSZeroRect]);
    control("stepper", size, [[NSStepper alloc] initWithFrame:NSZeroRect]);
    control("switch", size, [[NSSwitch alloc] initWithFrame:NSZeroRect]);
    control("slider-horizontal", size,
            [NSSlider sliderWithValue:0.5 minValue:0 maxValue:1 target:nil action:NULL]);
    NSSlider *vertical = [NSSlider sliderWithValue:0.5
                                          minValue:0
                                          maxValue:1
                                            target:nil
                                            action:NULL];
    vertical.vertical = YES;
    control("slider-vertical", size, vertical);

    NSPopUpButton *popup = [[NSPopUpButton alloc] initWithFrame:NSZeroRect pullsDown:NO];
    [popup addItemWithTitle:TITLE];
    control("pop-up", size, popup);
    NSPopUpButton *pull = [[NSPopUpButton alloc] initWithFrame:NSZeroRect pullsDown:YES];
    [pull addItemWithTitle:TITLE];
    control("pull-down", size, pull);

    NSSegmentedControl *segmented =
        [NSSegmentedControl segmentedControlWithLabels:@[ TITLE, TITLE, TITLE ]
                                          trackingMode:NSSegmentSwitchTrackingSelectOne
                                                target:nil
                                                action:NULL];
    control("segmented-3", size, segmented);

    NSProgressIndicator *bar = [[NSProgressIndicator alloc] initWithFrame:NSZeroRect];
    bar.style = NSProgressIndicatorStyleBar;
    bar.controlSize = size;
    [bar sizeToFit];
    view_line("control", "progress-bar", size, bar);
    NSProgressIndicator *spinner = [[NSProgressIndicator alloc] initWithFrame:NSZeroRect];
    spinner.style = NSProgressIndicatorStyleSpinning;
    spinner.controlSize = size;
    [spinner sizeToFit];
    view_line("control", "progress-spinner", size, spinner);
    probe_note("fit", "kind=progress-spinner size=%s size-to-fit=%gx%g", ak_size_name(size),
               spinner.frame.size.width, spinner.frame.size.height);
}

static void fonts(NSControlSize size)
{
    CGFloat points = [NSFont systemFontSizeForControlSize:size];
    font_line("font", "system", size, [NSFont systemFontOfSize:points]);
    font_line("font", "system-bold", size, [NSFont boldSystemFontOfSize:points]);
    font_line("font", "label", size, [NSFont labelFontOfSize:points]);
    font_line("font", "menu", size, [NSFont menuFontOfSize:0]);
    font_line("font", "menu-bar", size, [NSFont menuBarFontOfSize:0]);
    font_line("font", "message", size, [NSFont messageFontOfSize:0]);
    font_line("font", "title-bar", size, [NSFont titleBarFontOfSize:0]);
    font_line("font", "tool-tips", size, [NSFont toolTipsFontOfSize:0]);
    font_line("font", "control-content", size, [NSFont controlContentFontOfSize:0]);
    font_line("font", "palette", size, [NSFont paletteFontOfSize:0]);
}

static void text_styles(void)
{
    NSArray<NSString *> *names = @[
        @"large-title", @"title1", @"title2", @"title3", @"headline", @"subheadline", @"body",
        @"callout", @"footnote", @"caption1", @"caption2"
    ];
    NSArray<NSFontTextStyle> *styles = @[
        NSFontTextStyleLargeTitle, NSFontTextStyleTitle1, NSFontTextStyleTitle2,
        NSFontTextStyleTitle3, NSFontTextStyleHeadline, NSFontTextStyleSubheadline,
        NSFontTextStyleBody, NSFontTextStyleCallout, NSFontTextStyleFootnote,
        NSFontTextStyleCaption1, NSFontTextStyleCaption2
    ];
    for (NSUInteger i = 0; i < styles.count; i++) {
        NSFont *font = [NSFont preferredFontForTextStyle:styles[i] options:@{}];
        font_line("text-style", names[i].UTF8String, NSControlSizeRegular, font);
    }
    probe_note("font-size", "system=%g small-system=%g label=%g", NSFont.systemFontSize,
               NSFont.smallSystemFontSize, NSFont.labelFontSize);
}

static void scrollers(void)
{
    static const struct {
        const char *name;
        NSScrollerStyle style;
    } styles[] = {{"legacy", NSScrollerStyleLegacy}, {"overlay", NSScrollerStyleOverlay}};
    for (size_t s = 0; s < sizeof(styles) / sizeof(styles[0]); s++) {
        for (size_t i = 0; i < SIZE_COUNT; i++) {
            probe_note("scroller", "style=%s size=%s width=%g", styles[s].name,
                       ak_size_name(SIZES[i]),
                       [NSScroller scrollerWidthForControlSize:SIZES[i]
                                                 scrollerStyle:styles[s].style]);
        }
    }
    probe_note("scroller", "preferred-style=%ld", (long)NSScroller.preferredScrollerStyle);
}

int main(int argc, char **argv)
{
    @autoreleasepool {
        ak_start(argc, argv);
        for (NSAppearanceName appearance in @[ NSAppearanceNameAqua ]) {
            ak_with_appearance(appearance, ^{
              for (size_t i = 0; i < SIZE_COUNT; i++) {
                  buttons(SIZES[i]);
                  others(SIZES[i]);
                  widths(SIZES[i]);
                  fonts(SIZES[i]);
              }
              text_styles();
              scrollers();
            });
        }
    }
    return 0;
}
