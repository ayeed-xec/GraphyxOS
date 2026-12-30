// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// windowserver/displays: the modes, refresh rate and scale of each active display and
// how its display link ticks. Reads only; no mode is set. Display names, serial
// numbers and colour profile names are not printed: a profile can carry a person's name.

#include "../ws.h"

__asm__(".linker_option \"-framework\", \"CoreVideo\"");
#import <CoreVideo/CoreVideo.h>

static void modes(int index, CGDirectDisplayID display)
{
    CGRect b = CGDisplayBounds(display);
    CGSize mm = CGDisplayScreenSize(display);
    probe_note("display",
               "index=%d main=%d builtin=%d active=%d asleep=%d mirrored=%d bounds=%g,%g,%gx%g "
               "pixels=%zux%zu mm=%.0fx%.0f rotation=%g",
               index, CGDisplayIsMain(display), CGDisplayIsBuiltin(display),
               CGDisplayIsActive(display), CGDisplayIsAsleep(display),
               CGDisplayIsInMirrorSet(display), b.origin.x, b.origin.y, b.size.width, b.size.height,
               CGDisplayPixelsWide(display), CGDisplayPixelsHigh(display), mm.width, mm.height,
               CGDisplayRotation(display));
    CGColorSpaceRef space = CGDisplayCopyColorSpace(display);
    probe_note("display-colour", "index=%d model=%d components=%zu wide-gamut=%d", index,
               CGColorSpaceGetModel(space), CGColorSpaceGetNumberOfComponents(space),
               CGColorSpaceIsWideGamutRGB(space));
    CGColorSpaceRelease(space);
    CGDisplayModeRef now = CGDisplayCopyDisplayMode(display);
    NSDictionary *options =
        @{(__bridge NSString *)kCGDisplayShowDuplicateLowResolutionModes : @YES};
    NSArray *plain = CFBridgingRelease(CGDisplayCopyAllDisplayModes(display, NULL));
    NSArray *all =
        CFBridgingRelease(CGDisplayCopyAllDisplayModes(display, (__bridge CFDictionaryRef)options));
    probe_note("mode-count", "index=%d default=%lu with-duplicates=%lu", index,
               (unsigned long)plain.count, (unsigned long)all.count);
    for (id item in all) {
        CGDisplayModeRef m = (__bridge CGDisplayModeRef)item;
        probe_note("mode",
                   "index=%d points=%zux%zu pixels=%zux%zu hz=%g flags=%#x desktop-usable=%d "
                   "current=%d",
                   index, CGDisplayModeGetWidth(m), CGDisplayModeGetHeight(m),
                   CGDisplayModeGetPixelWidth(m), CGDisplayModeGetPixelHeight(m),
                   CGDisplayModeGetRefreshRate(m), CGDisplayModeGetIOFlags(m),
                   CGDisplayModeIsUsableForDesktopGUI(m), CFEqual(m, now));
    }
    CGDisplayModeRelease(now);
}

static void screens(void)
{
    int index = 0;
    for (NSScreen *s in [NSScreen screens]) {
        probe_note("screen",
                   "index=%d scale=%g max-fps=%ld min-interval-ms=%.4f max-interval-ms=%.4f "
                   "granularity-ms=%.4f depth-bits=%ld",
                   index, s.backingScaleFactor, (long)s.maximumFramesPerSecond,
                   s.minimumRefreshInterval * 1000, s.maximumRefreshInterval * 1000,
                   s.displayUpdateGranularity * 1000, (long)NSBitsPerPixelFromDepth(s.depth));
        probe_note("screen-edr", "index=%d now=%g potential=%g reference=%g", index,
                   s.maximumExtendedDynamicRangeColorComponentValue,
                   s.maximumPotentialExtendedDynamicRangeColorComponentValue,
                   s.maximumReferenceExtendedDynamicRangeColorComponentValue);
        index++;
    }
}

#define TICKS 301

@interface Ticker : NSObject {
  @public
    double called[TICKS];
    double timestamp[TICKS];
    double target[TICKS];
    double duration[TICKS];
    int count;
}
- (void)tick:(CADisplayLink *)link;
@end

@implementation Ticker
- (void)tick:(CADisplayLink *)link
{
    if (count >= TICKS)
        return;
    called[count] = CACurrentMediaTime();
    timestamp[count] = link.timestamp;
    target[count] = link.targetTimestamp;
    duration[count] = link.duration;
    count++;
}
@end

static void describe(const char *what, Ticker *t)
{
    static double v[TICKS];
    int n = t->count;
    probe_note("display-link", "case=%s ticks=%d", what, n);
    if (n < 3)
        return;
#define SERIES(label, expression)                                                                  \
    do {                                                                                           \
        for (int i = 1; i < n; i++)                                                                \
            v[i - 1] = (expression) * 1000;                                                        \
        char name[96];                                                                             \
        snprintf(name, sizeof(name), "%s/%s", what, label);                                        \
        ws_stats("display-link", name, v, (size_t)n - 1, "ms");                                    \
    } while (0)
    SERIES("timestamp-step", t->timestamp[i] - t->timestamp[i - 1]);
    SERIES("callback-step", t->called[i] - t->called[i - 1]);
    SERIES("callback-after-timestamp", t->called[i] - t->timestamp[i]);
    SERIES("target-after-timestamp", t->target[i] - t->timestamp[i]);
    SERIES("duration", t->duration[i]);
}

static void run_link(const char *what, NSWindow *w, float rate, int ticks, double limit)
{
    Ticker *t = [Ticker new];
    CADisplayLink *link = [w.contentView displayLinkWithTarget:t selector:@selector(tick:)];
    if (rate > 0)
        link.preferredFrameRateRange = CAFrameRateRangeMake(rate, rate, rate);
    [link addToRunLoop:[NSRunLoop mainRunLoop] forMode:NSRunLoopCommonModes];
    double end = ws_now() + limit;
    while (t->count < ticks && ws_now() < end)
        ws_spin(0.05);
    [link invalidate];
    describe(what, t);
}

struct cv_state {
    double called[TICKS];
    double now[TICKS];
    double output[TICKS];
    volatile int count;
};

static CVReturn cv_tick(CVDisplayLinkRef link, const CVTimeStamp *now, const CVTimeStamp *output,
                        CVOptionFlags in, CVOptionFlags *out, void *context)
{
    (void)link;
    (void)in;
    (void)out;
    struct cv_state *s = context;
    int i = s->count;
    if (i < TICKS) {
        double hz = CVGetHostClockFrequency();
        s->called[i] = (double)CVGetCurrentHostTime() / hz;
        s->now[i] = (double)now->hostTime / hz;
        s->output[i] = (double)output->hostTime / hz;
        s->count = i + 1;
    }
    return kCVReturnSuccess;
}

#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wdeprecated-declarations"
static void core_video(void)
{
    static struct cv_state s;
    static double v[TICKS];
    CVDisplayLinkRef link = NULL;
    CVReturn made = CVDisplayLinkCreateWithActiveCGDisplays(&link);
    if (made != kCVReturnSuccess) {
        probe_note("cv-link", "create=%d", made);
        return;
    }
    CVTime nominal = CVDisplayLinkGetNominalOutputVideoRefreshPeriod(link);
    CVDisplayLinkSetOutputCallback(link, cv_tick, &s);
    CVDisplayLinkStart(link);
    double end = ws_now() + 8;
    while (s.count < TICKS && ws_now() < end)
        ws_spin(0.05);
    probe_note("cv-link", "nominal-ms=%.4f actual-ms=%.4f ticks=%d",
               1000.0 * (double)nominal.timeValue / nominal.timeScale,
               1000.0 * CVDisplayLinkGetActualOutputVideoRefreshPeriod(link), s.count);
    CVDisplayLinkStop(link);
    int n = s.count;
    for (int i = 1; i < n; i++)
        v[i - 1] = (s.output[i] - s.output[i - 1]) * 1000;
    ws_stats("cv-link", "output-step", v, n > 0 ? (size_t)n - 1 : 0, "ms");
    for (int i = 1; i < n; i++)
        v[i - 1] = (s.called[i] - s.called[i - 1]) * 1000;
    ws_stats("cv-link", "callback-step", v, n > 0 ? (size_t)n - 1 : 0, "ms");
    for (int i = 1; i < n; i++)
        v[i - 1] = (s.output[i] - s.called[i]) * 1000;
    ws_stats("cv-link", "output-after-callback", v, n > 0 ? (size_t)n - 1 : 0, "ms");
    CVDisplayLinkRelease(link);
}
#pragma clang diagnostic pop

int main(int argc, char **argv)
{
    probe_enter(argc, argv);
    alarm(120);
    @autoreleasepool {
        ws_app(NSApplicationActivationPolicyAccessory);
        CGDirectDisplayID ids[16];
        uint32_t count = 0;
        must(CGGetActiveDisplayList(16, ids, &count) == kCGErrorSuccess, "display list");
        probe_note("display-count", "count=%u", count);
        for (uint32_t i = 0; i < count; i++)
            modes((int)i, ids[i]);
        screens();
        NSWindow *w = ws_window(NSMakeRect(200, 200, 300, 200), NSWindowStyleMaskBorderless);
        w.level = NSFloatingWindowLevel;
        [w orderFront:nil];
        ws_spin(0.3);
        run_link("visible", w, 0, TICKS, 8);
        run_link("asked-30", w, 30, 91, 5);
        run_link("asked-24", w, 24, 73, 5);
        [w orderOut:nil];
        ws_spin(0.3);
        run_link("ordered-out", w, 0, 121, 3);
        [w orderFront:nil];
        [w setFrameOrigin:NSMakePoint(20000, 20000)];
        ws_spin(0.3);
        run_link("off-every-display", w, 0, 121, 3);
        [w close];
        core_video();
    }
    return 0;
}
