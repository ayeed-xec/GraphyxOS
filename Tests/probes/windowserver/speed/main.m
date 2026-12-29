// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// windowserver/speed: time to create, show, move, resize and close a window, time from a
// commit to the frame that shows it, and memory per window; 100 runs each. "seen" is
// when the server's own description of the window has the change. It is found by asking
// again and again, so it is late by up to one question, whose cost is the "ask" line.
// "presented" is the time Metal reports the frame reached the display.

#include "../ws.h"

#import <Metal/Metal.h>
#include <mach/mach.h>

__asm__(".linker_option \"-framework\", \"Metal\"");
__asm__(".linker_option \"-framework\", \"IOKit\"");
#import <IOKit/ps/IOPowerSources.h>

enum { RUNS = 100 };

static double call_ms[RUNS];
static double flush_ms[RUNS];
static double seen_ms[RUNS];

@interface FillView : NSView
@end
@implementation FillView
- (void)drawRect:(NSRect)dirty
{
    [[NSColor systemIndigoColor] setFill];
    NSRectFill(dirty);
}
@end

// Every pixel differs from its neighbours, so no part can be stored as one colour.
@interface NoiseView : NSView
@end
@implementation NoiseView
- (void)drawRect:(NSRect)dirty
{
    (void)dirty;
    size_t width = (size_t)self.bounds.size.width * 2;
    size_t height = (size_t)self.bounds.size.height * 2;
    NSMutableData *data = [NSMutableData dataWithLength:width * height * 4];
    arc4random_buf(data.mutableBytes, data.length);
    CGDataProviderRef provider = CGDataProviderCreateWithCFData((__bridge CFDataRef)data);
    CGColorSpaceRef rgb = CGColorSpaceCreateWithName(kCGColorSpaceSRGB);
    CGImageRef image = CGImageCreate(width, height, 8, 32, width * 4, rgb,
                                     (CGBitmapInfo)kCGImageAlphaNoneSkipLast, provider, NULL,
                                     false, kCGRenderingIntentDefault);
    CGContextDrawImage([NSGraphicsContext currentContext].CGContext, self.bounds, image);
    CGImageRelease(image);
    CGColorSpaceRelease(rgb);
    CGDataProviderRelease(provider);
}
@end

static NSWindow *drawn(NSRect rect, NSWindowStyleMask style)
{
    NSWindow *w = ws_window(rect, style);
    w.contentView = [[FillView alloc] initWithFrame:NSMakeRect(0, 0, 1, 1)];
    return w;
}

static CGWindowID number(NSWindow *w)
{
    return (CGWindowID)w.windowNumber;
}

// Times one change: the call, the flush that commits it, and the server knowing it.
static BOOL timed(int i, dispatch_block_t change, BOOL (^seen)(void))
{
    double t = ws_now();
    change();
    double called = ws_now();
    [CATransaction flush];
    double flushed = ws_now();
    BOOL ok = NO;
    while (!(ok = seen()) && ws_now() - t < 0.5)
        ;
    call_ms[i] = (called - t) * 1000;
    flush_ms[i] = (flushed - called) * 1000;
    seen_ms[i] = (ws_now() - t) * 1000;
    return ok;
}

static void report(const char *what, int missed)
{
    char name[64];
    snprintf(name, sizeof(name), "%s/call", what);
    ws_stats("speed", name, call_ms, RUNS, "ms");
    snprintf(name, sizeof(name), "%s/flush", what);
    ws_stats("speed", name, flush_ms, RUNS, "ms");
    snprintf(name, sizeof(name), "%s/seen", what);
    ws_stats("speed", name, seen_ms, RUNS, "ms");
    if (missed != 0)
        probe_note("speed", "what=%s not-seen-in-500ms=%d", what, missed);
}

static void ask_cost(void)
{
    NSWindow *w = drawn(NSMakeRect(200, 200, 400, 300), NSWindowStyleMaskBorderless);
    [w orderFront:nil];
    ws_spin(0.2);
    for (int i = 0; i < RUNS; i++) {
        double t = ws_now();
        (void)ws_info(number(w));
        call_ms[i] = (ws_now() - t) * 1000;
    }
    ws_stats("speed", "ask/one-window", call_ms, RUNS, "ms");
    [w close];
}

static void life(const char *style_name, NSWindowStyleMask style)
{
    static double make_ms[RUNS];
    static double show_call[RUNS], show_flush[RUNS], show_seen[RUNS];
    static double close_call[RUNS], close_flush[RUNS], close_seen[RUNS];
    int missed = 0;
    for (int i = 0; i < RUNS; i++) {
        @autoreleasepool {
            double t = ws_now();
            NSWindow *w = drawn(NSMakeRect(200, 200, 400, 300), style);
            make_ms[i] = (ws_now() - t) * 1000;
            CGWindowID id1 = number(w);
            missed += !timed(
                i,
                ^{
                  [w orderFront:nil];
                },
                ^BOOL {
                  return ws_onscreen(ws_info(id1));
                });
            show_call[i] = call_ms[i];
            show_flush[i] = flush_ms[i];
            show_seen[i] = seen_ms[i];
            ws_spin(0.02);
            missed += !timed(
                i,
                ^{
                  [w close];
                },
                ^BOOL {
                  return !ws_onscreen(ws_info(id1));
                });
            close_call[i] = call_ms[i];
            close_flush[i] = flush_ms[i];
            close_seen[i] = seen_ms[i];
        }
        ws_spin(0.01);
    }
    char name[64];
    snprintf(name, sizeof(name), "create-%s/call", style_name);
    ws_stats("speed", name, make_ms, RUNS, "ms");
    memcpy(call_ms, show_call, sizeof(call_ms));
    memcpy(flush_ms, show_flush, sizeof(call_ms));
    memcpy(seen_ms, show_seen, sizeof(call_ms));
    snprintf(name, sizeof(name), "show-%s", style_name);
    report(name, missed);
    memcpy(call_ms, close_call, sizeof(call_ms));
    memcpy(flush_ms, close_flush, sizeof(call_ms));
    memcpy(seen_ms, close_seen, sizeof(call_ms));
    snprintf(name, sizeof(name), "close-%s", style_name);
    report(name, 0);
}

static void change(void)
{
    NSWindow *w = drawn(NSMakeRect(200, 200, 400, 300), NSWindowStyleMaskBorderless);
    CGWindowID id1 = number(w);
    [w orderFront:nil];
    ws_spin(0.3);
    int missed = 0;
    for (int i = 0; i < RUNS; i++) {
        CGFloat x = 200 + (i % 2 ? 0 : 40) + i;
        missed += !timed(
            i,
            ^{
              [w setFrameOrigin:NSMakePoint(x, 200)];
            },
            ^BOOL {
              return ws_bounds(ws_info(id1)).origin.x == x;
            });
        ws_spin(0.013);
    }
    report("move", missed);
    missed = 0;
    for (int i = 0; i < RUNS; i++) {
        CGFloat width = 400 + (i % 2 ? 0 : 60) + i;
        missed += !timed(
            i,
            ^{
              [w setFrame:NSMakeRect(200, 200, width, 300) display:YES];
            },
            ^BOOL {
              return ws_bounds(ws_info(id1)).size.width == width;
            });
        ws_spin(0.013);
    }
    report("resize-with-redraw", missed);
    [w close];
}

static void frames(BOOL with_transaction)
{
    id<MTLDevice> device = MTLCreateSystemDefaultDevice();
    const char *name = with_transaction ? "in-transaction" : "direct";
    if (device == nil) {
        probe_note("frame", "case=%s device=none", name);
        return;
    }
    id<MTLCommandQueue> queue = [device newCommandQueue];
    NSWindow *w = ws_window(NSMakeRect(200, 200, 400, 300), NSWindowStyleMaskBorderless);
    w.level = NSFloatingWindowLevel;
    CAMetalLayer *layer = [CAMetalLayer layer];
    layer.device = device;
    layer.pixelFormat = MTLPixelFormatBGRA8Unorm;
    layer.contentsScale = 2;
    layer.drawableSize = CGSizeMake(800, 600);
    layer.presentsWithTransaction = with_transaction;
    NSView *v = [[NSView alloc] initWithFrame:NSMakeRect(0, 0, 400, 300)];
    v.layer = layer;
    v.wantsLayer = YES;
    w.contentView = v;
    [w orderFront:nil];
    ws_spin(0.3);
    static double presented[RUNS + 10];
    static double committed[RUNS + 10];
    static double returned[RUNS + 10];
    for (int i = 0; i < RUNS + 10; i++) {
        @autoreleasepool {
            // A wait of no fixed length, so runs start at every phase of a refresh.
            ws_spin(0.02 + arc4random_uniform(1000) * 0.0000167);
            id<CAMetalDrawable> drawable = [layer nextDrawable];
            must(drawable != nil, "drawable");
            presented[i] = 0;
            __block double *slot = &presented[i];
            [drawable addPresentedHandler:^(id<MTLDrawable> d) {
              *slot = d.presentedTime > 0 ? d.presentedTime : -1;
            }];
            MTLRenderPassDescriptor *pass = [MTLRenderPassDescriptor renderPassDescriptor];
            pass.colorAttachments[0].texture = drawable.texture;
            pass.colorAttachments[0].loadAction = MTLLoadActionClear;
            pass.colorAttachments[0].storeAction = MTLStoreActionStore;
            pass.colorAttachments[0].clearColor = MTLClearColorMake(i % 2, 0.5, 0.5, 1);
            committed[i] = ws_now();
            id<MTLCommandBuffer> buffer = [queue commandBuffer];
            [[buffer renderCommandEncoderWithDescriptor:pass] endEncoding];
            if (with_transaction) {
                [buffer commit];
                [buffer waitUntilScheduled];
                [drawable present];
                [CATransaction flush];
            }
            else {
                [buffer presentDrawable:drawable];
                [buffer commit];
            }
            returned[i] = ws_now();
        }
    }
    ws_spin(0.5);
    static double latency[RUNS];
    static double cost[RUNS];
    size_t n = 0;
    int lost = 0;
    for (int i = 10; i < RUNS + 10; i++) { // the first ten warm the pipeline up
        cost[i - 10] = (returned[i] - committed[i]) * 1000;
        if (presented[i] > 0)
            latency[n++] = (presented[i] - committed[i]) * 1000;
        else
            lost++;
    }
    char what[64];
    snprintf(what, sizeof(what), "%s/commit-to-presented", name);
    ws_stats("frame", what, latency, n, "ms");
    snprintf(what, sizeof(what), "%s/commit-call", name);
    ws_stats("frame", what, cost, RUNS, "ms");
    probe_note("frame", "case=%s without-time=%d", name, lost);
    [w close];
}

static struct task_vm_info vm(void)
{
    struct task_vm_info info;
    memset(&info, 0, sizeof(info));
    mach_msg_type_number_t count = TASK_VM_INFO_COUNT;
    must(task_info(mach_task_self(), TASK_VM_INFO, (task_info_t)&info, &count) == KERN_SUCCESS,
         "task_info");
    return info;
}

static void memory(const char *name, NSSize size, Class view)
{
    static double footprint[RUNS];
    static double graphics[RUNS];
    NSMutableArray *windows = [NSMutableArray array];
    for (int i = 0; i < RUNS + 5; i++) {
        struct task_vm_info before = vm();
        @autoreleasepool {
            NSRect r = NSMakeRect(200, 200, size.width, size.height);
            NSWindow *w = ws_window(r, NSWindowStyleMaskBorderless);
            if (view != nil)
                w.contentView = [[view alloc] initWithFrame:NSMakeRect(0, 0, 1, 1)];
            [w orderFront:nil];
            [windows addObject:w];
        }
        ws_spin(0.03);
        struct task_vm_info after = vm();
        if (i >= 5) { // the first windows also load what every later one shares
            footprint[i - 5] =
                ((double)after.phys_footprint - (double)before.phys_footprint) / 1024;
            graphics[i - 5] = ((double)after.ledger_tag_graphics_footprint -
                               (double)before.ledger_tag_graphics_footprint) /
                              1024;
        }
    }
    char what[96];
    snprintf(what, sizeof(what), "%s/footprint-per-window", name);
    ws_stats("memory", what, footprint, RUNS, "KiB");
    snprintf(what, sizeof(what), "%s/graphics-per-window", name);
    ws_stats("memory", what, graphics, RUNS, "KiB");
    NSDictionary *info = ws_info(number(windows[0]));
    probe_note("memory", "case=%s pixels-at-2x-KiB=%.0f kCGWindowMemoryUsage=%lld", name,
               size.width * size.height * 16 / 1024,
               [info[(__bridge NSString *)kCGWindowMemoryUsage] longLongValue]);
    for (NSWindow *w in windows)
        [w close];
    [windows removeAllObjects];
    ws_spin(0.5);
}

int main(int argc, char **argv)
{
    probe_enter(argc, argv);
    alarm(180);
    @autoreleasepool {
        ws_app(NSApplicationActivationPolicyAccessory);
        CFTypeRef power = IOPSCopyPowerSourcesInfo();
        NSString *source = power ? (__bridge NSString *)IOPSGetProvidingPowerSourceType(power) : nil;
        probe_note("conditions", "power=%s low-power-mode=%d thermal-state=%ld",
                   source ? source.UTF8String : "unknown",
                   [NSProcessInfo processInfo].lowPowerModeEnabled,
                   (long)[NSProcessInfo processInfo].thermalState);
        if (power)
            CFRelease(power);
        ask_cost();
        life("borderless", NSWindowStyleMaskBorderless);
        life("titled", NSWindowStyleMaskTitled | NSWindowStyleMaskClosable |
                           NSWindowStyleMaskMiniaturizable | NSWindowStyleMaskResizable);
        change();
        frames(YES);
        frames(NO);
        memory("400x300-plain", NSMakeSize(400, 300), nil);
        memory("400x300-one-colour", NSMakeSize(400, 300), [FillView class]);
        memory("800x600-one-colour", NSMakeSize(800, 600), [FillView class]);
        memory("400x300-noise", NSMakeSize(400, 300), [NoiseView class]);
        memory("800x600-noise", NSMakeSize(800, 600), [NoiseView class]);
    }
    return 0;
}
