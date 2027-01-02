// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// appkit/render: what public numbers do not give of a standard control: where its drawn
// edge really is, how round its corners are, and which colours it is filled with, for each
// appearance and for the states public API can set. The control is drawn into a bitmap of
// ours in memory, in a window that is never put on the screen. Only numbers and a hash of
// the pixels are printed: no pixel, no picture and no file leaves the process. The titles
// are empty, so no glyph is drawn. No screen is captured and no setting is changed: for the
// accent colours the probe starts itself again with the value in its own argument domain.

#include "../ak.h"

#import <QuartzCore/QuartzCore.h>

__asm__(".linker_option \"-framework\", \"QuartzCore\"");

#include <CommonCrypto/CommonDigest.h>
#include <mach-o/dyld.h>
#include <math.h>
#include <spawn.h>

extern char **environ;

static const CGFloat MARGIN = 12; // room around the control for what it draws outside

// The drawn picture of one view, as numbers. Alpha and colours are read through
// NSBitmapImageRep's own accessors, so the pixel format does not matter.
struct picture {
    NSBitmapImageRep *rep;
    const char *path; // how it was drawn
    NSInteger wide, high;
    double scale; // pixels a point
};

static double alpha_at(const struct picture *p, NSInteger x, NSInteger y)
{
    NSColor *c = [p->rep colorAtX:x y:y];
    return c != nil ? c.alphaComponent : 0;
}

static double drawn_share(const struct picture *p)
{
    NSInteger drawn = 0;
    for (NSInteger y = 0; y < p->high; y++) {
        for (NSInteger x = 0; x < p->wide; x++)
            drawn += alpha_at(p, x, y) > 0.004 ? 1 : 0;
    }
    return p->wide * p->high > 0 ? (double)drawn / (double)(p->wide * p->high) : 0;
}

// First by the public caching call; when that gives an empty picture, as it can for a view
// drawn by layers, by rendering the view's layer into a bitmap context of ours.
static struct picture draw(NSView *container)
{
    struct picture p = {nil, "cache-display", 0, 0, 1};
    [container layoutSubtreeIfNeeded];
    NSBitmapImageRep *rep = [container bitmapImageRepForCachingDisplayInRect:container.bounds];
    if (rep != nil) {
        [container cacheDisplayInRect:container.bounds toBitmapImageRep:rep];
        p.rep = rep;
        p.wide = rep.pixelsWide;
        p.high = rep.pixelsHigh;
        p.scale = container.bounds.size.width > 0
                      ? (double)rep.pixelsWide / container.bounds.size.width
                      : 1;
        if (drawn_share(&p) > 0)
            return p;
    }

    double scale = container.window != nil ? container.window.backingScaleFactor : 1;
    size_t wide = (size_t)ceil(container.bounds.size.width * scale);
    size_t high = (size_t)ceil(container.bounds.size.height * scale);
    CGColorSpaceRef space = CGColorSpaceCreateWithName(kCGColorSpaceSRGB);
    CGContextRef context = CGBitmapContextCreate(NULL, wide, high, 8, 0, space,
                                                 (CGBitmapInfo)kCGImageAlphaPremultipliedLast);
    CGColorSpaceRelease(space);
    if (context == NULL)
        return p;
    container.wantsLayer = YES;
    [container layoutSubtreeIfNeeded];
    [container displayIfNeeded];
    CGContextScaleCTM(context, scale, scale);
    if (!container.layer.geometryFlipped && container.flipped) {
        CGContextTranslateCTM(context, 0, container.bounds.size.height);
        CGContextScaleCTM(context, 1, -1);
    }
    [container.layer renderInContext:context];
    CGImageRef image = CGBitmapContextCreateImage(context);
    CGContextRelease(context);
    if (image == NULL)
        return p;
    p.rep = [[NSBitmapImageRep alloc] initWithCGImage:image];
    CGImageRelease(image);
    p.path = "layer-render";
    p.wide = p.rep.pixelsWide;
    p.high = p.rep.pixelsHigh;
    p.scale = scale;
    return p;
}

static void hash_line(const char *check, const char *name, const struct picture *p)
{
    unsigned char digest[CC_SHA256_DIGEST_LENGTH];
    char text[2 * CC_SHA256_DIGEST_LENGTH + 1];
    const unsigned char *bytes = p->rep.bitmapData;
    NSInteger length = p->rep.bytesPerRow * p->high;
    if (bytes == NULL || length <= 0) {
        probe_note(check, "%s hash=none", name);
        return;
    }
    // Row by row and only the pixels: what lies behind a row's end is not defined.
    NSInteger row_bytes = p->wide * (p->rep.bitsPerPixel / 8);
    if (row_bytes <= 0 || row_bytes > p->rep.bytesPerRow) {
        probe_note(check, "%s hash=none", name);
        return;
    }
    CC_SHA256_CTX state;
    CC_SHA256_Init(&state);
    for (NSInteger y = 0; y < p->high; y++)
        CC_SHA256_Update(&state, bytes + y * p->rep.bytesPerRow, (CC_LONG)row_bytes);
    CC_SHA256_Final(digest, &state);
    for (size_t i = 0; i < sizeof(digest); i++)
        snprintf(text + 2 * i, 3, "%02x", digest[i]);
    probe_note(check, "%s pixels=%ldx%ld format=%lu bits=%ld hash=%s", name, (long)p->wide,
               (long)p->high, (unsigned long)p->rep.bitmapFormat, (long)p->rep.bitsPerPixel, text);
}

static void colour_line(const char *check, const char *name, const char *where,
                        const struct picture *p, NSInteger x, NSInteger y)
{
    if (x < 0 || y < 0 || x >= p->wide || y >= p->high)
        return;
    NSColor *c = [[p->rep colorAtX:x y:y] colorUsingColorSpace:[NSColorSpace sRGBColorSpace]];
    if (c == nil) {
        probe_note(check, "%s at=%s srgb=none", name, where);
        return;
    }
    probe_note(check, "%s at=%s r=%.5f g=%.5f b=%.5f a=%.5f", name, where, c.redComponent,
               c.greenComponent, c.blueComponent, c.alphaComponent);
}

// The radius of the top left corner, from where each row of the drawn shape begins: for a
// circle of radius r the row whose centre is t below the top begins r - sqrt(r^2 - (r-t)^2)
// from the left. The r with the least squared difference is printed with that difference.
static void corner_line(const char *name, const struct picture *p, NSInteger left, NSInteger top,
                        NSInteger right, NSInteger bottom)
{
    NSInteger rows = (bottom - top + 1) / 2;
    NSInteger span = right - left + 1;
    if (rows < 2 || span < 4) {
        probe_note("corner", "%s radius=none", name);
        return;
    }
    if (rows > 64)
        rows = 64;
    double starts[64];
    NSInteger indented = 0;
    for (NSInteger row = 0; row < rows; row++) {
        NSInteger x = left;
        while (x <= right && alpha_at(p, x, top + row) < 0.5)
            x++;
        starts[row] = (double)(x - left);
        indented += x > left ? 1 : 0;
    }
    double best = 0, best_error = INFINITY;
    double limit = (double)(span < (bottom - top + 1) ? span : (bottom - top + 1)) / 2;
    for (double r = 0; r <= limit; r += 0.25) {
        double error = 0;
        for (NSInteger row = 0; row < rows; row++) {
            double t = (double)row + 0.5;
            double model = t < r ? r - sqrt(r * r - (r - t) * (r - t)) : 0;
            error += (starts[row] - model) * (starts[row] - model);
        }
        if (error < best_error) {
            best_error = error;
            best = r;
        }
    }
    probe_note("corner", "%s radius=%g rms=%.3f first-row-indent=%g indented-rows=%g", name,
               best / p->scale, sqrt(best_error / (double)rows) / p->scale, starts[0] / p->scale,
               (double)indented / p->scale);
}

static void measure(const char *appearance, const char *kind, NSView *control)
{
    NSRect frame = control.frame;
    NSView *container =
        [[NSView alloc] initWithFrame:NSMakeRect(0, 0, frame.size.width + 2 * MARGIN,
                                                 frame.size.height + 2 * MARGIN)];
    NSWindow *window = [[NSWindow alloc] initWithContentRect:container.frame
                                                   styleMask:NSWindowStyleMaskBorderless
                                                     backing:NSBackingStoreBuffered
                                                       defer:YES];
    window.releasedWhenClosed = NO;
    window.appearance = [NSAppearance appearanceNamed:(NSAppearanceName) @(appearance)];
    window.backgroundColor = NSColor.clearColor;
    window.opaque = NO;
    window.contentView = container;
    [control setFrameOrigin:NSMakePoint(MARGIN, MARGIN)];
    [container addSubview:control];

    char name[160];
    snprintf(name, sizeof(name), "appearance=%s kind=%s", appearance + strlen("NSAppearanceName"),
             kind);
    struct picture p = draw(container);
    if (p.rep == nil) {
        probe_note("drawn", "%s path=none", name);
        return;
    }
    double share = drawn_share(&p);
    probe_note("drawn", "%s path=%s scale=%g frame=%gx%g share=%.4f", name, p.path, p.scale,
               frame.size.width, frame.size.height, share);
    hash_line("hash", name, &p);
    if (share <= 0)
        return;

    // The box of what is clearly drawn; rows count from the top in a bitmap.
    NSInteger left = p.wide, right = -1, top = p.high, bottom = -1;
    for (NSInteger y = 0; y < p.high; y++) {
        for (NSInteger x = 0; x < p.wide; x++) {
            if (alpha_at(&p, x, y) < 0.5)
                continue;
            left = x < left ? x : left;
            right = x > right ? x : right;
            top = y < top ? y : top;
            bottom = y > bottom ? y : bottom;
        }
    }
    if (right < left) {
        probe_note("edge", "%s solid=none", name);
        return;
    }
    // Against the control's frame: positive is inside the frame, negative outside it.
    double margin = MARGIN * p.scale;
    probe_note("edge", "%s inset-left=%g inset-top=%g inset-right=%g inset-bottom=%g drawn=%gx%g",
               name, ((double)left - margin) / p.scale, ((double)top - margin) / p.scale,
               (margin + frame.size.width * p.scale - 1 - (double)right) / p.scale,
               (margin + frame.size.height * p.scale - 1 - (double)bottom) / p.scale,
               (double)(right - left + 1) / p.scale, (double)(bottom - top + 1) / p.scale);
    corner_line(name, &p, left, top, right, bottom);

    NSInteger middle_x = (left + right) / 2, middle_y = (top + bottom) / 2;
    NSInteger step = (NSInteger)(2 * p.scale);
    colour_line("colour", name, "centre", &p, middle_x, middle_y);
    colour_line("colour", name, "edge-top", &p, middle_x, top);
    colour_line("colour", name, "inside-top", &p, middle_x, top + step);
    colour_line("colour", name, "inside-bottom", &p, middle_x, bottom - step);
    colour_line("colour", name, "edge-bottom", &p, middle_x, bottom);
    colour_line("colour", name, "quarter-left", &p, left + (right - left) / 4, middle_y);
    colour_line("colour", name, "quarter-right", &p, right - (right - left) / 4, middle_y);
}

static NSButton *button(NSBezelStyle style, CGFloat width)
{
    NSButton *b = [NSButton buttonWithTitle:@"" target:nil action:NULL];
    b.bezelStyle = style;
    [b sizeToFit];
    [b setFrameSize:NSMakeSize(width, b.frame.size.height)];
    return b;
}

static void controls(const char *appearance)
{
    measure(appearance, "push", button(NSBezelStylePush, 80));
    NSButton *pressed = button(NSBezelStylePush, 80);
    [pressed highlight:YES];
    measure(appearance, "push-highlighted", pressed);
    NSButton *disabled = button(NSBezelStylePush, 80);
    disabled.enabled = NO;
    measure(appearance, "push-disabled", disabled);
    NSButton *standard = button(NSBezelStylePush, 80);
    standard.keyEquivalent = @"\r";
    measure(appearance, "push-default", standard);
    NSButton *tinted = button(NSBezelStylePush, 80);
    tinted.bezelColor = NSColor.controlAccentColor;
    measure(appearance, "push-accent-bezel", tinted);
    measure(appearance, "flexible-push", button(NSBezelStyleFlexiblePush, 80));
    measure(appearance, "toolbar", button(NSBezelStyleToolbar, 80));
    measure(appearance, "small-square", button(NSBezelStyleSmallSquare, 80));
    measure(appearance, "help", button(NSBezelStyleHelpButton, 24));

    NSButton *off = [NSButton checkboxWithTitle:@"" target:nil action:NULL];
    [off sizeToFit];
    measure(appearance, "checkbox-off", off);
    NSButton *on = [NSButton checkboxWithTitle:@"" target:nil action:NULL];
    on.state = NSControlStateValueOn;
    [on sizeToFit];
    measure(appearance, "checkbox-on", on);
    NSButton *radio = [NSButton radioButtonWithTitle:@"" target:nil action:NULL];
    radio.state = NSControlStateValueOn;
    [radio sizeToFit];
    measure(appearance, "radio-on", radio);

    NSTextField *field = [NSTextField textFieldWithString:@""];
    [field setFrameSize:NSMakeSize(120, field.intrinsicContentSize.height)];
    measure(appearance, "text-field", field);

    NSPopUpButton *popup = [[NSPopUpButton alloc] initWithFrame:NSZeroRect pullsDown:NO];
    [popup addItemWithTitle:@""];
    [popup sizeToFit];
    [popup setFrameSize:NSMakeSize(100, popup.frame.size.height)];
    measure(appearance, "pop-up", popup);

    NSSegmentedControl *segmented =
        [NSSegmentedControl segmentedControlWithLabels:@[ @"", @"", @"" ]
                                          trackingMode:NSSegmentSwitchTrackingSelectOne
                                                target:nil
                                                action:NULL];
    for (NSInteger i = 0; i < 3; i++)
        [segmented setWidth:40 forSegment:i];
    segmented.selectedSegment = 0;
    [segmented sizeToFit];
    measure(appearance, "segmented-first-selected", segmented);

    NSSlider *slider = [NSSlider sliderWithValue:0.5 minValue:0 maxValue:1 target:nil action:NULL];
    [slider setFrameSize:NSMakeSize(120, slider.intrinsicContentSize.height)];
    measure(appearance, "slider-half", slider);

    NSSwitch *switch_off = [[NSSwitch alloc] initWithFrame:NSZeroRect];
    [switch_off sizeToFit];
    measure(appearance, "switch-off", switch_off);
    NSSwitch *switch_on = [[NSSwitch alloc] initWithFrame:NSZeroRect];
    switch_on.state = NSControlStateValueOn;
    [switch_on sizeToFit];
    measure(appearance, "switch-on", switch_on);

    NSProgressIndicator *bar =
        [[NSProgressIndicator alloc] initWithFrame:NSMakeRect(0, 0, 120, 20)];
    bar.style = NSProgressIndicatorStyleBar;
    bar.indeterminate = NO;
    bar.doubleValue = 50;
    [bar sizeToFit];
    [bar setFrameSize:NSMakeSize(120, bar.frame.size.height)];
    measure(appearance, "progress-half", bar);

    NSStepper *stepper = [[NSStepper alloc] initWithFrame:NSZeroRect];
    [stepper sizeToFit];
    measure(appearance, "stepper", stepper);

    NSBox *box = [[NSBox alloc] initWithFrame:NSMakeRect(0, 0, 120, 60)];
    box.titlePosition = NSNoTitle;
    measure(appearance, "box", box);
}

// One accent, in a process of its own: the value is in the argument domain of this process's
// defaults only. Prints what the accent colour then is, and draws the two controls that
// show it most.
static int accent_child(const char *number)
{
    @autoreleasepool {
        [NSApplication sharedApplication];
        [NSApp setActivationPolicy:NSApplicationActivationPolicyProhibited];
        NSColor *c =
            [NSColor.controlAccentColor colorUsingColorSpace:[NSColorSpace sRGBColorSpace]];
        probe_note("accent", "number=%s r=%.5f g=%.5f b=%.5f a=%.5f", number, c.redComponent,
                   c.greenComponent, c.blueComponent, c.alphaComponent);
        char kind[48];
        NSButton *standard = button(NSBezelStylePush, 80);
        standard.keyEquivalent = @"\r";
        snprintf(kind, sizeof(kind), "accent%s-push-default", number);
        measure("NSAppearanceNameAqua", kind, standard);
        NSButton *on = [NSButton checkboxWithTitle:@"" target:nil action:NULL];
        on.state = NSControlStateValueOn;
        [on sizeToFit];
        snprintf(kind, sizeof(kind), "accent%s-checkbox-on", number);
        measure("NSAppearanceNameAqua", kind, on);
    }
    return 0;
}

static void accents(const char *work)
{
    char self[4096];
    uint32_t room = sizeof(self);
    if (_NSGetExecutablePath(self, &room) != 0) {
        probe_note("accent", "self=not-found");
        return;
    }
    // The numbers the setting is seen to take; -1 and 0 to 6.
    static const char *const numbers[] = {"-1", "0", "1", "2", "3", "4", "5", "6"};
    for (size_t i = 0; i < sizeof(numbers) / sizeof(numbers[0]); i++) {
        char *const arguments[] = {self,
                                   (char *)(uintptr_t)work,
                                   "--accent",
                                   (char *)(uintptr_t)numbers[i],
                                   "-AppleAccentColor",
                                   i == 0 ? "<integer>-1</integer>" : (char *)(uintptr_t)numbers[i],
                                   NULL};
        pid_t child;
        fflush(stdout);
        if (posix_spawn(&child, self, NULL, NULL, arguments, environ) != 0) {
            probe_note("accent", "number=%s spawn=failed", numbers[i]);
            continue;
        }
        int status = 0;
        while (waitpid(child, &status, 0) < 0 && errno == EINTR) {
        }
        if (!WIFEXITED(status) || WEXITSTATUS(status) != 0)
            probe_note("accent", "number=%s child-status=%d", numbers[i], status);
    }
}

int main(int argc, char **argv)
{
    if (argc == 6 && strcmp(argv[2], "--accent") == 0) {
        must(chdir(argv[1]) == 0, "chdir work directory");
        alarm(30);
        return accent_child(argv[3]);
    }
    @autoreleasepool {
        ak_start(argc, argv);
        alarm(240);
        for (NSAppearanceName appearance in ak_appearances())
            controls(appearance.UTF8String);
        accents(argv[1]);
    }
    return 0;
}
