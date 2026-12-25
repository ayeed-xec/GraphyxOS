/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * The UI runtime's end-to-end check: an ordinary app — a delegate that builds a
 * preferences window in applicationDidFinishLaunching — driven by synthetic
 * mouse and keyboard events through NSApplicationRun, with the rendered window
 * compared against what the app set.
 *
 *   ui-runtime [frames-directory]
 *
 * Prints one line per check and "ui-runtime: N checks passed" on success.
 */

#include <AppKit/AppKit.h>
#include <Foundation/Foundation.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static NSApplication *app;
static NSWindow *window;
static NSTextField *nameField;
static NSButton *encryptBox;
static NSSlider *cacheSlider;
static NSLabel *cacheValue;
static NSLabel *statusLabel;
static NSProgressIndicator *progress;
static NSButton *applyButton;

static int checks;
static int failures;

#define CHECK(cond, name)                                                                          \
    do {                                                                                           \
        if (cond) {                                                                                \
            checks++;                                                                              \
            printf("ok   - %s\n", name);                                                           \
        }                                                                                          \
        else {                                                                                     \
            failures++;                                                                            \
            printf("FAIL - %s\n", name);                                                           \
        }                                                                                          \
    } while (0)

/* No printf on the freestanding target, so numbers are formatted by hand. */
static void format_fixed(char *out, size_t capacity, double value, int decimals)
{
    if (decimals < 0)
        decimals = 0;
    long scale = 1;
    for (int i = 0; i < decimals; i++)
        scale *= 10;
    long long scaled = (long long)(value * (double)scale + 0.5);
    if (scaled == 0) {
        snprintf(out, capacity, "0");
        return;
    }
    char digits[32];
    int n = 0;
    while (scaled > 0 && n < (int)sizeof digits) {
        if (decimals > 0 && n == decimals)
            digits[n++] = '.';
        digits[n++] = (char)('0' + (int)(scaled % 10));
        scaled /= 10;
    }
    while (n < decimals + 2)
        digits[n++] = '0';
    for (int i = 0; i < n && i < (int)capacity - 1; i++)
        out[i] = digits[n - 1 - i];
    out[n < (int)capacity ? n : (int)capacity - 1] = '\0';
}

static const char *slider_text(char *buffer, size_t capacity)
{
    format_fixed(buffer, capacity, NSSliderGetValue(cacheSlider), 0);
    size_t length = strlen(buffer);
    if (length + 2 < capacity) {
        buffer[length] = '%';
        buffer[length + 1] = '\0';
    }
    return buffer;
}

/* Actions: target/action as AppKit has it, with the C function pointer standing
 * in for @selector. */
static void applyAction(void *target, void *sender)
{
    (void)target;
    (void)sender;
    char pct[16];
    slider_text(pct, sizeof pct);
    char text[256];
    snprintf(text, sizeof text, "Applied to %s (FileVault %s, cache %s)",
             NSTextFieldStringValue(nameField), NSButtonGetState(encryptBox) ? "on" : "off", pct);
    NSLabelSetStringValue(statusLabel, text);
    NSProgressIndicatorSetDoubleValue(progress, 0.62);
}

static void revertAction(void *target, void *sender)
{
    (void)target;
    (void)sender;
    NSTextFieldSetStringValue(nameField, "Macintosh HD");
    NSButtonSetState(encryptBox, false);
    NSSliderSetValue(cacheSlider, 50);
    char pct[16];
    NSLabelSetStringValue(cacheValue, slider_text(pct, sizeof pct));
    NSLabelSetStringValue(statusLabel, "Reverted");
    NSProgressIndicatorSetDoubleValue(progress, 0.35);
}

static void sliderAction(void *target, void *sender)
{
    (void)target;
    (void)sender;
    char pct[16];
    NSLabelSetStringValue(cacheValue, slider_text(pct, sizeof pct));
}

static void launch(NSApplication *application, void *info)
{
    (void)info;

    window = NSWindowCreate(CGRectMake(0, 0, 620, 440), "Storage");
    if (window == NULL)
        return;
    NSWindowMakeKeyAndOrderFront(window);
    NSApplicationAddWindow(application, window);

    NSView *content = NSWindowContentView(window);

    NSView *header = NSLabelCreateWithFrame(CGRectMake(24, 20, 400, 28), "Storage");
    NSLabelSetFontSize(header, 20);
    NSViewAddSubview(content, header);

    NSView *subtitle = NSLabelCreateWithFrame(CGRectMake(24, 52, 560, 16),
                                              "Manage how this volume is stored and cached");
    NSLabelSetColor(subtitle, NSColorSecondaryLabel());
    NSViewAddSubview(content, subtitle);

    NSView *rule = NSViewCreateWithFrame(CGRectMake(24, 80, 572, 1));
    NSViewSetBackgroundColor(rule, NSColorSeparator());
    NSViewAddSubview(content, rule);

    NSView *nameLabel = NSLabelCreateWithFrame(CGRectMake(24, 100, 100, 16), "Volume");
    NSViewAddSubview(content, nameLabel);

    nameField = NSTextFieldCreateWithFrame(CGRectMake(24, 122, 360, 28), "Macintosh HD");
    NSTextFieldSetPlaceholder(nameField, "Volume name");
    NSControlSetTargetAction(nameField, NULL, applyAction);
    NSViewAddSubview(content, nameField);

    encryptBox = NSButtonCreateWithFrame(CGRectMake(24, 164, 300, 20), "Encrypt with FileVault");
    NSButtonSetCheckbox(encryptBox, true);
    NSViewAddSubview(content, encryptBox);

    NSView *cacheLabel = NSLabelCreateWithFrame(CGRectMake(24, 200, 120, 16), "Cache size");
    NSViewAddSubview(content, cacheLabel);

    cacheSlider = NSSliderCreateWithFrame(CGRectMake(24, 220, 400, 24), 0, 100, 50);
    NSControlSetTargetAction(cacheSlider, NULL, sliderAction);
    NSViewAddSubview(content, cacheSlider);

    cacheValue = NSLabelCreateWithFrame(CGRectMake(436, 224, 60, 16), "50%");
    NSViewAddSubview(content, cacheValue);

    progress = NSProgressIndicatorCreateWithFrame(CGRectMake(24, 264, 572, 12));
    NSProgressIndicatorSetDoubleValue(progress, 0.35);
    NSViewAddSubview(content, progress);

    NSView *usage = NSLabelCreateWithFrame(CGRectMake(24, 284, 400, 16), "38.2 GB of 110 GB used");
    NSLabelSetColor(usage, NSColorSecondaryLabel());
    NSViewAddSubview(content, usage);

    NSButton *apply = NSButtonCreateWithFrame(CGRectMake(24, 328, 110, 32), "Apply");
    NSControlSetTargetAction(apply, NULL, applyAction);
    NSViewAddSubview(content, apply);
    applyButton = apply;

    NSButton *revert = NSButtonCreateWithFrame(CGRectMake(146, 328, 110, 32), "Revert");
    NSControlSetTargetAction(revert, NULL, revertAction);
    NSViewAddSubview(content, revert);

    statusLabel = NSLabelCreateWithFrame(CGRectMake(24, 384, 572, 16), "");
    NSLabelSetColor(statusLabel, NSColorSecondaryLabel());
    NSViewAddSubview(content, statusLabel);
}

/* Driving events -------------------------------------------------------- */

static CGPoint window_point(NSView *view)
{
    CGRect frame = NSViewFrameInWindow(view);
    return CGPointMake(frame.origin.x + frame.size.width / 2,
                       frame.origin.y + frame.size.height / 2 + NSWindowTitlebarHeight());
}

static void click(CGPoint point)
{
    NSApplicationPostEvent(app, NSEventMouseCreate(NSEventTypeMouseDown, point));
    NSApplicationPostEvent(app, NSEventMouseCreate(NSEventTypeMouseUp, point));
    NSApplicationRun(app);
}

static void press(uint16_t keyCode, const char *characters)
{
    NSApplicationPostEvent(app, NSEventKeyCreate(keyCode, characters));
    NSApplicationRun(app);
}

static void type_text(const char *text)
{
    char one[2] = {0, 0};
    for (const char *p = text; *p != '\0'; p++) {
        one[0] = *p;
        press(0, one);
    }
}

static bool any_white(CGImageRef image, size_t x0, size_t y0, size_t width, size_t height)
{
    for (size_t y = y0; y < y0 + height; y++) {
        for (size_t x = x0; x < x0 + width; x++) {
            CGFloat rgba[4];
            if (!NSWindowSnapshotPixel(image, x, y, rgba))
                continue;
            if (rgba[0] > 0.85 && rgba[1] > 0.85 && rgba[2] > 0.85)
                return true;
        }
    }
    return false;
}

static void write_png(CGImageRef image, const char *directory, const char *name)
{
    char path[1024];
    snprintf(path, sizeof path, "%s/%s", directory, name);

    uint8_t *png = NULL;
    size_t len = 0;
    if (CGImagePNGData(image, &png, &len) != 0) {
        printf("FAIL - could not encode %s\n", path);
        failures++;
        return;
    }
    FILE *f = fopen(path, "wb");
    if (f == NULL) {
        printf("FAIL - could not write %s\n", path);
        failures++;
    }
    else {
        size_t wrote = fwrite(png, 1, len, f);
        int closed = fclose(f);
        if (wrote != len || closed != 0) {
            printf("FAIL - could not write %s\n", path);
            failures++;
        }
    }
    free(png);
}

int main(int argc, char **argv)
{
    const char *frames = argc > 1 ? argv[1] : ".";

    app = NSApplicationShared();
    NSApplicationDelegate delegate = {launch, NULL, NULL, NULL};
    NSApplicationSetDelegate(app, &delegate);

    NSApplicationRun(app); /* fires applicationDidFinishLaunching */

    CHECK(window != NULL, "delegate built its window");
    CHECK(NSApplicationWindowCount(app) == 1, "one window ordered front");
    CHECK(NSWindowIsVisible(window), "window is visible");
    CHECK(NSWindowTitlebarHeight() == 28, "titlebar is 28 points");

    CGImageRef initial = NSWindowSnapshot(window);
    CHECK(initial != NULL, "window renders to a bitmap");
    CHECK(CGImageGetWidth(initial) == 620 && CGImageGetHeight(initial) == 468,
          "snapshot is 620x468 (content plus titlebar)");

    CGImageRef rendered = initial;
    CGFloat rgba[4];

    CHECK(NSWindowSnapshotPixel(rendered, 18, 14, rgba) && rgba[0] > 0.9 && rgba[1] < 0.6,
          "titlebar draws the close control");
    CHECK(NSWindowSnapshotPixel(rendered, 5, 40 + 28, rgba) && rgba[0] > 0.8 && rgba[0] < 1.0,
          "content has the window background");
    CHECK(NSWindowSnapshotPixel(rendered, 30, 122 + 8 + 28, rgba) && rgba[0] > 0.95 &&
              rgba[1] > 0.95,
          "text field draws its white fill");

    /* type into the name field */
    click(window_point(nameField));
    CHECK(strcmp(NSTextFieldStringValue(nameField), "Macintosh HD") == 0,
          "clicking the field does not change its value");
    type_text(" X");
    CHECK(strcmp(NSTextFieldStringValue(nameField), "Macintosh HD X") == 0,
          "typing appends to the field");
    press(51, "\x7f");
    press(51, "\x7f");
    CHECK(strcmp(NSTextFieldStringValue(nameField), "Macintosh HD") == 0,
          "backspace deletes characters");

    /* toggle the checkbox twice, leaving it on */
    CHECK(NSButtonGetState(encryptBox) == false, "checkbox starts off");
    click(window_point(encryptBox));
    CHECK(NSButtonGetState(encryptBox) == true, "first click turns it on");
    click(window_point(encryptBox));
    CHECK(NSButtonGetState(encryptBox) == false, "second click turns it off");
    click(window_point(encryptBox));

    /* click three quarters along the slider's track */
    CGRect sliderFrame = NSViewFrameInWindow(cacheSlider);
    CGFloat sliderX = sliderFrame.origin.x + 8 + (sliderFrame.size.width - 16) * 0.75;
    click(CGPointMake(sliderX, sliderFrame.origin.y + sliderFrame.size.height / 2 +
                                   NSWindowTitlebarHeight()));
    CGFloat cache = NSSliderGetValue(cacheSlider);
    CHECK(cache > 70 && cache < 78, "slider follows the click position");
    CHECK(strcmp(NSLabelStringValue(cacheValue), "75%") == 0 ||
              strcmp(NSLabelStringValue(cacheValue), "76%") == 0,
          "slider action updated the value label");

    CHECK(strcmp(NSLabelStringValue(statusLabel), "") == 0, "no status before Apply");

    NSView *applyView = NSViewSubviewAt(NSWindowContentView(window),
                                        NSViewSubviewCount(NSWindowContentView(window)) - 3);
    click(window_point(applyView));

    CHECK(strstr(NSLabelStringValue(statusLabel), "Applied to Macintosh HD") != NULL,
          "Apply ran the target/action and set the status label");
    CHECK(NSProgressIndicatorDoubleValue(progress) > 0.6, "Apply moved the progress indicator");
    CHECK(strstr(NSLabelStringValue(statusLabel), "FileVault on") != NULL,
          "the applied summary reads the checkbox state");

    CGImageRef applied = NSWindowSnapshot(window);
    CHECK(applied != NULL, "window renders after the interaction");
    CGImageRef after = applied;

    /* the progress track is now nearly full: sample inside its filled part */
    CHECK(NSWindowSnapshotPixel(after, 200, 264 + 5 + 28, rgba) && rgba[2] > 0.8 && rgba[0] < 0.3,
          "progress indicator paints the accent colour");
    CHECK(any_white(after, 24, 164 + 2 + 28, 16, 16), "checkbox paints its check mark");

    write_png(initial, frames, "01-initial.png");
    write_png(applied, frames, "02-applied.png");

    CGImageRelease(initial);
    CGImageRelease(applied);

    CHECK(NSApplicationWindowCount(app) == 1, "still one window at the end");

    /* B-F1 (doc 15 §5): the constants a real app links against, exercised
     * through the public header only. The point is the link, not the table. */
    NSEdgeInsets insets = NSEdgeInsetsMake(1, 2, 3, 4);
    CHECK(insets.top == 1 && insets.left == 2 && insets.bottom == 3 && insets.right == 4,
          "NSEdgeInsetsMake keeps argument order top/left/bottom/right");
    CHECK(NSEdgeInsetsEqual(insets, NSEdgeInsetsMake(1, 2, 3, 4)),
          "NSEdgeInsetsEqual accepts equal insets");
    CHECK(!NSEdgeInsetsEqual(insets, NSEdgeInsetsMake(1, 2, 3, 5)) &&
              !NSEdgeInsetsEqual(NSEdgeInsetsZero, insets),
          "NSEdgeInsetsEqual rejects a changed edge");
    CHECK(NSEdgeInsetsZero.top == 0 && NSEdgeInsetsZero.left == 0 && NSEdgeInsetsZero.bottom == 0 &&
              NSEdgeInsetsZero.right == 0 &&
              NSEdgeInsetsEqual(NSEdgeInsetsZero, NSEdgeInsetsMake(0, 0, 0, 0)),
          "NSEdgeInsetsZero resolves from the framework and is four zeros");

    printf("\n");
    if (failures == 0)
        printf("ui-runtime: %d checks passed\n", checks);
    else
        printf("ui-runtime: %d checks passed, %d failed\n", checks, failures);
    return failures == 0 ? 0 : 1;
}
