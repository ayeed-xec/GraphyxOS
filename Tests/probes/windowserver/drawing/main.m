// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// windowserver/drawing: how an IOSurface is shared between this probe and a child it
// starts, row alignment, pixel formats and colour spaces, what a view draws into, when
// a CATransaction commits, and how long the server holds a surface used as contents.

#include "../ws.h"

#import <CoreVideo/CoreVideo.h>
#import <IOSurface/IOSurfaceObjC.h>
#import <IOSurface/IOSurface.h>
#include <mach/mach.h>
#include <spawn.h>
#include <sys/wait.h>

__asm__(".linker_option \"-framework\", \"IOSurface\"");
__asm__(".linker_option \"-framework\", \"CoreVideo\"");

extern char **environ;

static IOSurfaceRef surface(size_t width, size_t height, size_t row)
{
    NSMutableDictionary *p = [@{
        (__bridge NSString *)kIOSurfaceWidth : @(width),
        (__bridge NSString *)kIOSurfaceHeight : @(height),
        (__bridge NSString *)kIOSurfaceBytesPerElement : @4,
        (__bridge NSString *)kIOSurfacePixelFormat : @((uint32_t)'BGRA'),
    } mutableCopy];
    if (row != 0)
        p[(__bridge NSString *)kIOSurfaceBytesPerRow] = @(row);
    return IOSurfaceCreate((__bridge CFDictionaryRef)p);
}

static uint32_t peek(IOSurfaceRef s)
{
    IOSurfaceLock(s, kIOSurfaceLockReadOnly, NULL);
    uint32_t value = *(uint32_t *)IOSurfaceGetBaseAddress(s);
    IOSurfaceUnlock(s, kIOSurfaceLockReadOnly, NULL);
    return value;
}

static void poke(IOSurfaceRef s, uint32_t value)
{
    IOSurfaceLock(s, 0, NULL);
    *(uint32_t *)IOSurfaceGetBaseAddress(s) = value;
    IOSurfaceUnlock(s, 0, NULL);
}

#define SHARED 2
struct ask {
    mach_msg_header_t header;
};
struct answer {
    mach_msg_header_t header;
    mach_msg_body_t body;
    mach_msg_port_descriptor_t port[SHARED];
    uint32_t id[SHARED];
    uint32_t unshared;
    uint64_t base;
};
struct answer_in {
    struct answer a;
    mach_msg_trailer_t trailer;
};

// The two sides take turns over two pipes, one byte a turn.
static void turn(int out, int in)
{
    char c = '.';
    must(write(out, &c, 1) == 1 && read(in, &c, 1) == 1, "turn");
}

static int child(int in, int out)
{
    mach_port_array_t ports = NULL;
    mach_msg_type_number_t count = 0;
    must(mach_ports_lookup(mach_task_self(), &ports, &count) == KERN_SUCCESS && count > 0 &&
             ports[0] != MACH_PORT_NULL,
         "mach_ports_lookup");
    mach_port_t reply = MACH_PORT_NULL;
    must(mach_port_allocate(mach_task_self(), MACH_PORT_RIGHT_RECEIVE, &reply) == KERN_SUCCESS,
         "reply port");
    struct ask q = {{0}};
    q.header.msgh_bits =
        MACH_MSGH_BITS(MACH_MSG_TYPE_COPY_SEND, MACH_MSG_TYPE_MAKE_SEND_ONCE);
    q.header.msgh_size = sizeof(q);
    q.header.msgh_remote_port = ports[0];
    q.header.msgh_local_port = reply;
    must(mach_msg(&q.header, MACH_SEND_MSG, sizeof(q), 0, MACH_PORT_NULL, 0, MACH_PORT_NULL) ==
             KERN_SUCCESS,
         "ask");
    struct answer_in m;
    memset(&m, 0, sizeof(m));
    must(mach_msg(&m.a.header, MACH_RCV_MSG, 0, sizeof(m), reply, 5000, MACH_PORT_NULL) ==
             KERN_SUCCESS,
         "answer");
    double t = ws_now();
    IOSurfaceRef s = IOSurfaceLookupFromMachPort(m.a.port[0].name);
    IOSurfaceRef kept = IOSurfaceLookupFromMachPort(m.a.port[1].name);
    must(s != NULL && kept != NULL, "IOSurfaceLookupFromMachPort");
    probe_note("share", "side=child step=opened id-same=%d base-same=%d two-lookups-us=%.0f",
               IOSurfaceGetID(s) == m.a.id[0], (uint64_t)IOSurfaceGetBaseAddress(s) == m.a.base,
               (ws_now() - t) * 1e6);
    probe_note("share", "side=child step=read first-pixel=%#x seed=%u", peek(s),
               IOSurfaceGetSeed(s));
    IOSurfaceRef by_id = IOSurfaceLookup(m.a.id[0]);
    IOSurfaceRef unshared = IOSurfaceLookup(m.a.unshared);
    probe_note("share", "side=child step=lookup-by-id shared-already=%d never-shared=%d",
               by_id != NULL, unshared != NULL);
    poke(s, 0xff0000ff);
    probe_note("share", "side=child step=wrote seed=%u", IOSurfaceGetSeed(s));
    turn(out, in); // the parent looks at the use count
    IOSurfaceIncrementUseCount(s);
    turn(out, in); // the parent looks, takes a write lock, and answers while holding it
    t = ws_now();
    int locked = IOSurfaceLock(s, 0, NULL);
    double waited = (ws_now() - t) * 1000;
    IOSurfaceUnlock(s, 0, NULL);
    probe_note("share", "side=child step=lock-while-parent-holds-it result=%d waited-ms=%.1f",
               locked, waited);
    turn(out, in); // the parent drops its last reference to the second surface
    probe_note("share", "side=child step=owner-released first-pixel=%#x", peek(kept));
    turn(out, in);
    _exit(0); // the use count is still raised
}

static void sharing(const char *self, char *work)
{
    IOSurfaceRef s = surface(64, 64, 0);
    IOSurfaceRef second = surface(64, 64, 0);
    IOSurfaceRef unshared = surface(64, 64, 0);
    must(s && second && unshared, "IOSurfaceCreate");
    poke(second, 0x12345678);
    probe_note("seed", "step=created seed=%u", IOSurfaceGetSeed(s));
    poke(s, 0xffff0000);
    probe_note("seed", "step=write-lock seed=%u", IOSurfaceGetSeed(s));
    (void)peek(s);
    probe_note("seed", "step=read-only-lock seed=%u", IOSurfaceGetSeed(s));

    mach_port_t service = MACH_PORT_NULL;
    must(mach_port_allocate(mach_task_self(), MACH_PORT_RIGHT_RECEIVE, &service) == KERN_SUCCESS,
         "service port");
    must(mach_port_insert_right(mach_task_self(), service, service, MACH_MSG_TYPE_MAKE_SEND) ==
             KERN_SUCCESS,
         "send right");
    must(mach_ports_register(mach_task_self(), &service, 1) == KERN_SUCCESS,
         "mach_ports_register");
    int down[2];
    int up[2];
    must(pipe(down) == 0 && pipe(up) == 0, "pipe");
    char a[16];
    char b[16];
    snprintf(a, sizeof(a), "%d", down[0]);
    snprintf(b, sizeof(b), "%d", up[1]);
    char *args[] = {(char *)self, work, "child", a, b, NULL};
    pid_t pid = 0;
    must(posix_spawn(&pid, self, NULL, NULL, args, environ) == 0, "posix_spawn");
    struct {
        struct ask q;
        mach_msg_trailer_t trailer;
    } got;
    must(mach_msg(&got.q.header, MACH_RCV_MSG, 0, sizeof(got), service, 5000, MACH_PORT_NULL) ==
             KERN_SUCCESS,
         "child asked");
    struct answer m;
    memset(&m, 0, sizeof(m));
    m.header.msgh_bits =
        MACH_MSGH_BITS(MACH_MSG_TYPE_MOVE_SEND_ONCE, 0) | MACH_MSGH_BITS_COMPLEX;
    m.header.msgh_size = sizeof(m);
    m.header.msgh_remote_port = got.q.header.msgh_remote_port;
    m.body.msgh_descriptor_count = SHARED;
    IOSurfaceRef list[SHARED] = {s, second};
    probe_note("in-use", "step=no-port-made in-use=%d", IOSurfaceIsInUse(s));
    for (int i = 0; i < SHARED; i++) {
        m.port[i].name = IOSurfaceCreateMachPort(list[i]);
        m.port[i].disposition = MACH_MSG_TYPE_MOVE_SEND;
        m.port[i].type = MACH_MSG_PORT_DESCRIPTOR;
        m.id[i] = IOSurfaceGetID(list[i]);
    }
    m.unshared = IOSurfaceGetID(unshared);
    m.base = (uint64_t)IOSurfaceGetBaseAddress(s);
    probe_note("share", "side=parent step=before in-use=%d message-bytes=%zu surface-bytes=%zu",
               IOSurfaceIsInUse(s), sizeof(m), IOSurfaceGetAllocSize(s));
    must(mach_msg(&m.header, MACH_SEND_MSG, sizeof(m), 0, MACH_PORT_NULL, 0, MACH_PORT_NULL) ==
             KERN_SUCCESS,
         "answer child");
    char c;
    must(read(up[0], &c, 1) == 1, "child turn 0");
    probe_note("in-use", "step=child-opened-it in-use=%d", IOSurfaceIsInUse(s));
    must(write(down[1], ".", 1) == 1, "turn 0");
    must(read(up[0], &c, 1) == 1, "child turn 1");
    probe_note("in-use", "step=child-raised-count in-use=%d", IOSurfaceIsInUse(s));
    probe_note("share", "side=parent step=after-child-wrote first-pixel=%#x seed=%u in-use=%d "
                        "own-use-count=%d",
               peek(s), IOSurfaceGetSeed(s), IOSurfaceIsInUse(s), IOSurfaceGetUseCount(s));
    IOSurfaceLock(s, 0, NULL);
    must(write(down[1], ".", 1) == 1, "turn 1");
    usleep(300000);
    IOSurfaceUnlock(s, 0, NULL);
    must(read(up[0], &c, 1) == 1, "child turn 2");
    CFRelease(second);
    must(write(down[1], ".", 1) == 1, "turn 2");
    must(read(up[0], &c, 1) == 1, "child turn 3");
    probe_note("share", "side=parent step=child-alive in-use=%d", IOSurfaceIsInUse(s));
    must(write(down[1], ".", 1) == 1, "turn 3");
    int status = 0;
    waitpid(pid, &status, 0);
    usleep(50000);
    probe_note("share", "side=parent step=child-exited status=%d in-use=%d first-pixel=%#x",
               WEXITSTATUS(status), IOSurfaceIsInUse(s), peek(s));
    CFRelease(s);
    CFRelease(unshared);
}

static void rows(void)
{
    size_t widths[] = {1, 15, 16, 17, 32, 33, 64, 65, 100, 300, 301, 1000, 1710, 3420};
    for (size_t i = 0; i < sizeof(widths) / sizeof(widths[0]); i++) {
        IOSurfaceRef s = surface(widths[i], 10, 0);
        CGColorSpaceRef rgb = CGColorSpaceCreateDeviceRGB();
        CGContextRef c = CGBitmapContextCreate(NULL, widths[i], 10, 8, 0, rgb,
                                               (CGBitmapInfo)kCGImageAlphaPremultipliedFirst |
                                                   kCGBitmapByteOrder32Little);
        probe_note("row", "width=%zu tight=%zu iosurface=%zu alloc=%zu bitmap-context=%zu",
                   widths[i], widths[i] * 4, s ? IOSurfaceGetBytesPerRow(s) : 0,
                   s ? IOSurfaceGetAllocSize(s) : 0, c ? CGBitmapContextGetBytesPerRow(c) : 0);
        CGContextRelease(c);
        CGColorSpaceRelease(rgb);
        if (s)
            CFRelease(s);
    }
    probe_note("row-align", "bytes-per-row-1-becomes=%zu alloc-1-becomes=%zu max-width=%zu "
                            "max-height=%zu max-row=%zu",
               IOSurfaceAlignProperty(kIOSurfaceBytesPerRow, 1),
               IOSurfaceAlignProperty(kIOSurfaceAllocSize, 1),
               IOSurfaceGetPropertyMaximum(kIOSurfaceWidth),
               IOSurfaceGetPropertyMaximum(kIOSurfaceHeight),
               IOSurfaceGetPropertyMaximum(kIOSurfaceBytesPerRow));
    size_t asked[] = {256, 257, 260, 264, 272, 288, 320, 512};
    for (size_t i = 0; i < sizeof(asked) / sizeof(asked[0]); i++) {
        IOSurfaceRef s = surface(64, 10, asked[i]);
        probe_note("row-asked", "width=64 asked=%zu created=%d got=%zu", asked[i], s != NULL,
                   s ? IOSurfaceGetBytesPerRow(s) : 0);
        if (s)
            CFRelease(s);
    }
}

static void formats(void)
{
    const uint32_t raw[] = {'BGRA', 'RGBA', 'zzzz', 0};
    for (size_t i = 0; i < sizeof(raw) / sizeof(raw[0]); i++) {
        IOSurfaceRef s = IOSurfaceCreate((__bridge CFDictionaryRef) @{
            (__bridge NSString *)kIOSurfaceWidth : @64,
            (__bridge NSString *)kIOSurfaceHeight : @64,
            (__bridge NSString *)kIOSurfaceBytesPerElement : @4,
            (__bridge NSString *)kIOSurfacePixelFormat : @(raw[i]),
        });
        probe_note("raw-format", "code=%#x created=%d kept=%d", raw[i], s != NULL,
                   s != NULL && IOSurfaceGetPixelFormat(s) == raw[i]);
        if (s)
            CFRelease(s);
    }
    static const uint32_t codes[] = {'BGRA', 'RGBA', 'ARGB', 'ABGR', 'l10r', 'R10k', 'w30r',
                                     'b3a8', 'RGhA', 'RGfA', 'L008', 'L010', 'L016', 'L00h',
                                     'L00f', '2C08', '420v', '420f', '422v', 'x420', 'xf20',
                                     '2vuy', 'yuvs', '&BGA', '&w4r', 'b64a', 'zzzz'};
    NSDictionary *attributes = @{(__bridge NSString *)kCVPixelBufferIOSurfacePropertiesKey : @{}};
    for (size_t i = 0; i < sizeof(codes) / sizeof(codes[0]); i++) {
        CVPixelBufferRef buffer = NULL;
        CVReturn made = CVPixelBufferCreate(NULL, 100, 100, codes[i],
                                            (__bridge CFDictionaryRef)attributes, &buffer);
        char code[5] = {(char)(codes[i] >> 24), (char)(codes[i] >> 16), (char)(codes[i] >> 8),
                        (char)codes[i], 0};
        IOSurfaceRef s = buffer ? CVPixelBufferGetIOSurface(buffer) : NULL;
        if (s == NULL) {
            probe_note("format", "code=%s result=%d surface=no", code, made);
            if (buffer)
                CVPixelBufferRelease(buffer);
            continue;
        }
        size_t planes = IOSurfaceGetPlaneCount(s);
        NSMutableString *detail = [NSMutableString string];
        for (size_t p = 0; p < (planes ? planes : 1); p++)
            [detail appendFormat:@" plane%zu=%zux%zu,element=%zu,row=%zu", p,
                                 IOSurfaceGetWidthOfPlane(s, p), IOSurfaceGetHeightOfPlane(s, p),
                                 IOSurfaceGetBytesPerElementOfPlane(s, p),
                                 IOSurfaceGetBytesPerRowOfPlane(s, p)];
        probe_note("format", "code=%s result=%d surface=yes planes=%zu alloc=%zu%s", code, made,
                   planes, IOSurfaceGetAllocSize(s), detail.UTF8String);
        CVPixelBufferRelease(buffer);
    }
}

// The name only when it is one of the system's constants: a display profile is a file
// that can carry a person's name.
static const char *space_name(CGColorSpaceRef space)
{
    if (space == NULL)
        return "none";
    CFStringRef name = CGColorSpaceGetName(space);
    NSString *s = (__bridge NSString *)name;
    return [s hasPrefix:@"kCGColorSpace"] ? s.UTF8String : "unnamed-profile";
}

@interface DrawView : NSView
@property const char *what;
@end

@implementation DrawView
- (void)drawRect:(NSRect)dirty
{
    CGContextRef c = [NSGraphicsContext currentContext].CGContext;
    CGAffineTransform m = CGContextGetCTM(c);
    CGColorSpaceRef space = CGBitmapContextGetColorSpace(c);
    probe_note("draw-context",
               "case=%s bitmap=%zux%zu row=%zu bits=%zu info=%#x space=%s ctm-scale=%g,%g "
               "dirty=%gx%g",
               self.what, CGBitmapContextGetWidth(c), CGBitmapContextGetHeight(c),
               CGBitmapContextGetBytesPerRow(c), CGBitmapContextGetBitsPerPixel(c),
               CGBitmapContextGetBitmapInfo(c), space_name(space), m.a, m.d, dirty.size.width,
               dirty.size.height);
    [[NSColor systemPinkColor] setFill];
    NSRectFill(dirty);
}
@end

static void contexts(void)
{
    static const struct {
        const char *name;
        NSWindowDepth depth;
    } cases[] = {
        {"default", 0},
        {"24-bit", NSWindowDepthTwentyfourBitRGB},
        {"64-bit", NSWindowDepthSixtyfourBitRGB},
        {"128-bit", NSWindowDepthOnehundredtwentyeightBitRGB},
    };
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        NSWindow *w = ws_window(NSMakeRect(200, 200, 301, 200), NSWindowStyleMaskBorderless);
        if (cases[i].depth != 0)
            w.depthLimit = cases[i].depth;
        DrawView *v = [[DrawView alloc] initWithFrame:NSMakeRect(0, 0, 301, 200)];
        v.what = cases[i].name;
        w.contentView = v;
        [w orderFront:nil];
        ws_spin(0.2);
        probe_note("window-colour",
                   "case=%s space=%s is-screen-space=%d screen-space=%s layer-backed=%d "
                   "layer-class=%s contents-class=%s contents-format=%s",
                   cases[i].name, space_name(w.colorSpace.CGColorSpace),
                   [w.colorSpace isEqual:w.screen.colorSpace],
                   space_name(w.screen.colorSpace.CGColorSpace), v.layer != nil,
                   v.layer ? object_getClassName(v.layer) : "-",
                   v.layer.contents ? object_getClassName(v.layer.contents) : "-",
                   v.layer ? v.layer.contentsFormat.UTF8String : "-");
        [w close];
    }
}

static NSMutableArray<NSString *> *trace;

static void mark(NSString *what)
{
    @synchronized(trace) {
        [trace addObject:[NSString stringWithFormat:@"%@", what]];
    }
}

@interface TraceLayer : CALayer
@end

@implementation TraceLayer
- (void)layoutSublayers
{
    [super layoutSublayers];
    mark([NSThread isMainThread] ? @"layout" : @"layout(thread)");
}
- (void)drawInContext:(CGContextRef)context
{
    (void)context;
    mark([NSThread isMainThread] ? @"draw" : @"draw(thread)");
}
@end

static void flush_trace(const char *name)
{
    @synchronized(trace) {
        probe_note("transaction", "case=%s order=%s", name,
                   [trace componentsJoinedByString:@" "].UTF8String);
        [trace removeAllObjects];
    }
}

static TraceLayer *live_layer;

static void touch(void)
{
    [live_layer setNeedsLayout];
    [live_layer setNeedsDisplay];
}

// Runs the block inside the run loop and marks the loop's stages after it, up to the
// end of the turn: T before timers, S before sources, W before waiting, A after waiting,
// E exit, each with the observer's order. The loop is AppKit's own (events) or a bare
// CFRunLoop.
static void in_loop_kind(const char *name, BOOL bare, dispatch_block_t block)
{
    ws_spin(0.2);
    @synchronized(trace) {
        [trace removeAllObjects];
    }
    __block BOOL on = NO;
    long orders[] = {LONG_MIN, -2000001, -1, 0, 1999999, 2000000, 2000001, LONG_MAX};
    NSMutableArray *observers = [NSMutableArray array];
    for (size_t i = 0; i < sizeof(orders) / sizeof(orders[0]); i++) {
        long order = orders[i];
        CFRunLoopObserverRef o = CFRunLoopObserverCreateWithHandler(
            NULL, kCFRunLoopAllActivities, true, order,
            ^(CFRunLoopObserverRef observer, CFRunLoopActivity activity) {
              (void)observer;
              if (!on)
                  return;
              const char *stage = activity == kCFRunLoopBeforeTimers    ? "T"
                                  : activity == kCFRunLoopBeforeSources ? "S"
                                  : activity == kCFRunLoopBeforeWaiting ? "W"
                                  : activity == kCFRunLoopAfterWaiting  ? "A"
                                  : activity == kCFRunLoopExit          ? "E"
                                                                        : "entry";
              NSString *place = order == LONG_MIN   ? @"first"
                                : order == LONG_MAX ? @"last"
                                                    : [@(order) stringValue];
              mark([NSString stringWithFormat:@"%s@%@", stage, place]);
              if (order == LONG_MAX &&
                  (activity == kCFRunLoopBeforeWaiting || activity == kCFRunLoopExit))
                  on = NO;
            });
        CFRunLoopAddObserver(CFRunLoopGetMain(), o, kCFRunLoopCommonModes);
        [observers addObject:CFBridgingRelease(o)];
    }
    CFRunLoopPerformBlock(CFRunLoopGetMain(), kCFRunLoopCommonModes, ^{
      block();
      on = YES;
    });
    CFRunLoopWakeUp(CFRunLoopGetMain());
    if (bare)
        CFRunLoopRunInMode(kCFRunLoopDefaultMode, 0.3, false);
    else
        ws_spin(0.3);
    for (id o in observers)
        CFRunLoopObserverInvalidate((__bridge CFRunLoopObserverRef)o);
    flush_trace(name);
}

static void in_loop(const char *name, dispatch_block_t block)
{
    in_loop_kind(name, NO, block);
}

static void transactions(void)
{
    trace = [NSMutableArray array];
    NSWindow *w = ws_window(NSMakeRect(200, 200, 300, 200), NSWindowStyleMaskBorderless);
    NSView *v = [[NSView alloc] initWithFrame:NSMakeRect(0, 0, 300, 200)];
    CALayer *root = [CALayer layer];
    v.layer = root;
    v.wantsLayer = YES;
    w.contentView = v;
    live_layer = [TraceLayer layer];
    live_layer.frame = CGRectMake(10, 10, 100, 100);
    [root addSublayer:live_layer];
    [w orderFront:nil];
    ws_spin(0.3);

    in_loop("nothing-changed", ^{
      mark(@"block");
    });
    in_loop("implicit", ^{
      touch();
      mark(@"block-end");
    });
    in_loop_kind("implicit-bare-run-loop", YES, ^{
      touch();
      mark(@"block-end");
    });
    in_loop("explicit-alone", ^{
      [CATransaction begin];
      touch();
      mark(@"commit-call");
      [CATransaction commit];
      mark(@"commit-returned");
    });
    in_loop("explicit-after-implicit-change", ^{
      live_layer.opacity = live_layer.opacity == 1 ? 0.9f : 1;
      [CATransaction begin];
      touch();
      mark(@"commit-call");
      [CATransaction commit];
      mark(@"commit-returned");
    });
    in_loop("flush", ^{
      touch();
      mark(@"flush-call");
      [CATransaction flush];
      mark(@"flush-returned");
    });
    in_loop("flush-inside-explicit", ^{
      [CATransaction begin];
      touch();
      mark(@"flush-call");
      [CATransaction flush];
      mark(@"flush-returned");
      [CATransaction commit];
      mark(@"commit-returned");
    });
    in_loop("completion-no-animation", ^{
      [CATransaction begin];
      [CATransaction setDisableActions:YES];
      [CATransaction setCompletionBlock:^{
        mark(@"completion");
      }];
      live_layer.opacity = live_layer.opacity == 1 ? 0.9f : 1;
      [CATransaction commit];
      mark(@"commit-returned");
    });
    in_loop("two-changes-one-turn", ^{
      touch();
      touch();
      mark(@"block-end");
    });
    in_loop("thread-without-loop", ^{
      NSThread *t = [[NSThread alloc] initWithBlock:^{
        touch();
        mark(@"thread-end");
      }];
      [t start];
    });
    __block double began = 0;
    __block double ended = 0;
    [CATransaction begin];
    [CATransaction setAnimationDuration:0.25];
    [CATransaction setCompletionBlock:^{
      ended = ws_now();
    }];
    live_layer.position = CGPointMake(200, 100);
    began = ws_now();
    [CATransaction commit];
    CGFloat model = live_layer.position.x;
    ws_until(3, ^BOOL {
      return ended != 0;
    });
    probe_note("transaction", "case=animated-0.25s model-value-at-once=%g completion-after-ms=%.0f",
               model, (ended - began) * 1000);
    [w close];
}

static void server_hold(void)
{
    NSWindow *w = ws_window(NSMakeRect(200, 200, 200, 200), NSWindowStyleMaskBorderless);
    w.level = NSFloatingWindowLevel;
    NSView *v = [[NSView alloc] initWithFrame:NSMakeRect(0, 0, 200, 200)];
    CALayer *root = [CALayer layer];
    v.layer = root;
    v.wantsLayer = YES;
    w.contentView = v;
    [w orderFront:nil];
    ws_spin(0.3);
    IOSurfaceRef first = surface(400, 400, 0);
    IOSurfaceRef next = surface(400, 400, 0);
    must(first && next, "IOSurfaceCreate");
    probe_note("server-hold", "step=before in-use=%d", IOSurfaceIsInUse(first));
    [CATransaction setDisableActions:YES];
    root.contents = (__bridge id)first;
    [CATransaction flush];
    double t = ws_now();
    BOOL held = ws_until(2, ^BOOL {
      return IOSurfaceIsInUse(first);
    });
    probe_note("server-hold", "step=committed-as-contents in-use=%d after-ms=%.1f own-count=%d",
               held, (ws_now() - t) * 1000, IOSurfaceGetUseCount(first));
    ws_spin(0.5);
    probe_note("server-hold", "step=half-second-later in-use=%d", IOSurfaceIsInUse(first));
    [CATransaction setDisableActions:YES];
    root.contents = (__bridge id)next;
    [CATransaction flush];
    t = ws_now();
    BOOL dropped = ws_until(2, ^BOOL {
      return !IOSurfaceIsInUse(first);
    });
    probe_note("server-hold", "step=replaced old-in-use=%d after-ms=%.1f new-in-use=%d", !dropped,
               (ws_now() - t) * 1000, IOSurfaceIsInUse(next));
    [w orderOut:nil];
    [CATransaction flush];
    ws_spin(0.5);
    probe_note("server-hold", "step=window-ordered-out in-use=%d", IOSurfaceIsInUse(next));
    [w close];
    CFRelease(first);
    CFRelease(next);
}

int main(int argc, char **argv)
{
    if (argc == 5 && strcmp(argv[2], "child") == 0) {
        alarm(30);
        return child(atoi(argv[3]), atoi(argv[4]));
    }
    probe_enter(argc, argv);
    alarm(90);
    @autoreleasepool {
        sharing(argv[0], argv[1]);
        rows();
        formats();
        ws_app(NSApplicationActivationPolicyAccessory);
        contexts();
        transactions();
        server_hold();
    }
    return 0;
}
