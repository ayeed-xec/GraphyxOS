// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// quartzcore/speed: how long the program's side of Core Animation takes on this Mac, for
// the steps a program can time itself: setting a property, making an implicit animation,
// committing many changed layers, reading presentation values, hit testing. The numbers
// are goals for Docs/spec/QuartzCore.md, "Performance", never expected values of a test.

#include "../qc.h"

#include <objc/runtime.h>

enum { LAYERS = 1000, RUNS = 30 };

static CALayer *root;
static NSMutableArray<CALayer *> *layers;

static void measure(const char *what, double scale, const char *unit, void (^body)(void))
{
    double samples[RUNS];
    for (int i = 0; i < RUNS; i++) {
        @autoreleasepool {
            double start = ws_now();
            body();
            samples[i] = (ws_now() - start) * scale;
            [CATransaction flush];
            [CATransaction begin];
            [CATransaction setDisableActions:YES];
            for (CALayer *layer in layers)
                [layer removeAllAnimations];
            [CATransaction commit];
            [CATransaction flush];
        }
    }
    ws_stats("speed", what, samples, RUNS, unit);
}

int main(int argc, char **argv)
{
    probe_enter(argc, argv);
    alarm(120);
    @autoreleasepool {
        ws_app(NSApplicationActivationPolicyAccessory);
        NSWindow *w = ws_window(NSMakeRect(200, 200, 400, 400), NSWindowStyleMaskBorderless);
        NSView *v = [[NSView alloc] initWithFrame:NSMakeRect(0, 0, 400, 400)];
        root = [CALayer layer];
        v.layer = root;
        v.wantsLayer = YES;
        w.contentView = v;
        [w orderFront:nil];
        layers = [NSMutableArray array];
        [CATransaction begin];
        [CATransaction setDisableActions:YES];
        for (int i = 0; i < LAYERS; i++) {
            CALayer *layer = [CALayer layer];
            layer.frame = CGRectMake(i % 40 * 10, i / 40 * 10, 8, 8);
            layer.backgroundColor = CGColorGetConstantColor(kCGColorBlack);
            [root addSublayer:layer];
            [layers addObject:layer];
        }
        [CATransaction commit];
        [CATransaction flush];
        ws_spin(0.3);
        probe_note("speed", "what=set-up layers=%d runs=%d instance-size=%zu", LAYERS, RUNS,
                   class_getInstanceSize([CALayer class]));

        __block float opacity = 0.5f;
        // Per layer: the time for all of them, in ns for one.
        measure("make-layer", 1e9 / LAYERS, "ns", ^{
          for (int i = 0; i < LAYERS; i++)
              (void)[CALayer layer];
        });
        measure("set-opacity-actions-disabled", 1e9 / LAYERS, "ns", ^{
          [CATransaction begin];
          [CATransaction setDisableActions:YES];
          opacity = opacity == 0.5f ? 0.75f : 0.5f;
          for (CALayer *layer in layers)
              layer.opacity = opacity;
          [CATransaction commit];
        });
        measure("set-opacity-implicit-animation", 1e9 / LAYERS, "ns", ^{
          opacity = opacity == 0.5f ? 0.75f : 0.5f;
          for (CALayer *layer in layers)
              layer.opacity = opacity;
        });
        measure("set-position-actions-disabled", 1e9 / LAYERS, "ns", ^{
          [CATransaction begin];
          [CATransaction setDisableActions:YES];
          for (CALayer *layer in layers)
              layer.position = CGPointMake(layer.position.x + 1, layer.position.y);
          [CATransaction commit];
        });
        measure("read-opacity", 1e9 / LAYERS, "ns", ^{
          float sum = 0;
          for (CALayer *layer in layers)
              sum += layer.opacity;
          if (sum < 0)
              abort();
        });
        measure("add-basic-animation", 1e9 / LAYERS, "ns", ^{
          CABasicAnimation *a = [CABasicAnimation animationWithKeyPath:@"zPosition"];
          a.fromValue = @0;
          a.toValue = @1;
          a.duration = 10;
          for (CALayer *layer in layers)
              [layer addAnimation:a forKey:@"probe"];
        });
        measure("presentation-layer", 1e9 / LAYERS, "ns", ^{
          for (CALayer *layer in layers)
              (void)layer.presentationLayer;
        });
        measure("hit-test-root", 1e9 / LAYERS, "ns", ^{
          for (int i = 0; i < LAYERS; i++)
              (void)[root hitTest:CGPointMake(i % 400, i % 250)];
        });
        // Whole commits, in ms.
        measure("flush-nothing-changed", 1e3, "ms", ^{
          [CATransaction flush];
        });
        measure("flush-1000-opacity-actions-disabled", 1e3, "ms", ^{
          [CATransaction begin];
          [CATransaction setDisableActions:YES];
          opacity = opacity == 0.5f ? 0.75f : 0.5f;
          for (CALayer *layer in layers)
              layer.opacity = opacity;
          [CATransaction commit];
          [CATransaction flush];
        });
        measure("flush-1000-implicit-animations", 1e3, "ms", ^{
          opacity = opacity == 0.5f ? 0.75f : 0.5f;
          for (CALayer *layer in layers)
              layer.opacity = opacity;
          [CATransaction flush];
        });
        measure("flush-1000-new-layers", 1e3, "ms", ^{
          [CATransaction begin];
          [CATransaction setDisableActions:YES];
          CALayer *group = [CALayer layer];
          for (int i = 0; i < LAYERS; i++) {
              CALayer *layer = [CALayer layer];
              layer.frame = CGRectMake(i % 40 * 10, i / 40 * 10, 8, 8);
              [group addSublayer:layer];
          }
          [root addSublayer:group];
          [CATransaction commit];
          [CATransaction flush];
          [CATransaction begin];
          [CATransaction setDisableActions:YES];
          [group removeFromSuperlayer];
          [CATransaction commit];
        });
        [w close];
    }
    return 0;
}
