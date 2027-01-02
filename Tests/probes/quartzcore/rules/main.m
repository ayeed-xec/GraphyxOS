// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// quartzcore/rules: the rules behind results that quartzcore/values and
// quartzcore/animation gave at one point only (R358 to R363). When an overdamped spring
// rests, which angles are read from a turn, how mirrored matrices are mixed, where a
// path's piece is halved and a key frame's value held, how short an axis may be, where
// setFrame: puts a turned layer, and which layers are asked for an action. Opens one small
// window of its own and takes no picture. Animations are read from a paused layer, as in
// quartzcore/animation.

#include "../qc.h"

static CALayer *root;

static CALayer *paused(void)
{
    CALayer *layer = [CALayer layer];
    layer.bounds = CGRectMake(0, 0, 20, 20);
    layer.speed = 0;
    [CATransaction begin];
    [CATransaction setDisableActions:YES];
    [root addSublayer:layer];
    [CATransaction commit];
    [CATransaction flush];
    return layer;
}

static NSString *at(CALayer *layer, NSString *key, double t)
{
    [CATransaction begin];
    [CATransaction setDisableActions:YES];
    layer.timeOffset = 1 + t;
    [CATransaction commit];
    [CATransaction flush];
    CALayer *shown = layer.presentationLayer;
    return shown != nil ? qc_key(shown, key) : @"no-presentation-layer";
}

static void series(const char *check, NSString *what, CAAnimation *animation, NSString *key,
                   const double *times, size_t count)
{
    CALayer *layer = paused();
    animation.beginTime = 1;
    animation.fillMode = kCAFillModeBoth;
    [CATransaction begin];
    [CATransaction setDisableActions:YES];
    [layer addAnimation:animation forKey:@"probe"];
    [CATransaction commit];
    NSMutableString *s = [NSMutableString string];
    for (size_t i = 0; i < count; i++)
        [s appendFormat:@" %.17g:%@", times[i], at(layer, key, times[i])];
    probe_note(check, "case=%s key=%s values%s", what.UTF8String, key.UTF8String, s.UTF8String);
    [layer removeFromSuperlayer];
}

// R358.

static NSString *spring_facts(CASpringAnimation *a)
{
    return [NSString
        stringWithFormat:@"mass=%@ stiffness=%@ damping=%@ velocity=%@ allows-overdamping=%d "
                         @"settling-duration=%@",
                         qc_number(a.mass), qc_number(a.stiffness), qc_number(a.damping),
                         qc_number(a.initialVelocity), a.allowsOverdamping,
                         qc_number(a.settlingDuration)];
}

// The curve for the eight steps of a tenth of a second up to the settling time and two after
// it: the rule is a limit on one of these values.
static void spring_curve(NSString *what, CASpringAnimation *a)
{
    double times[11];
    double rest = a.settlingDuration;
    if (!(rest < 100))
        return;
    for (int i = 0; i < 11; i++)
        times[i] = fmax(0, rest + 0.1 * (i - 8));
    a.keyPath = @"zPosition";
    a.fromValue = @0;
    a.toValue = @1;
    a.duration = rest + 1;
    series("spring-curve", what, a, @"zPosition", times, 11);
}

static void springs(void)
{
    static const double durations[] = {0.1, 0.2, 0.35, 0.5, 0.75, 1, 2, 5};
    static const double bounces[] = {-0.9, -0.8,  -0.7, -0.6, -0.5, -0.4, -0.3, -0.25, -0.2, -0.15,
                                     -0.1, -0.05, 0,    0.05, 0.1,  0.2,  0.3,  0.5,   0.7,  0.9};
    for (size_t i = 0; i < sizeof(durations) / sizeof(durations[0]); i++) {
        for (size_t j = 0; j < sizeof(bounces) / sizeof(bounces[0]); j++) {
            CASpringAnimation *a =
                [[CASpringAnimation alloc] initWithPerceptualDuration:durations[i]
                                                               bounce:bounces[j]];
            NSString *what =
                [NSString stringWithFormat:@"perceptual-%g-bounce-%g", durations[i], bounces[j]];
            probe_note("spring-rest", "case=%s %s", what.UTF8String, spring_facts(a).UTF8String);
            if (bounces[j] < 0 && (i == 1 || i == 3 || i == 5))
                spring_curve(what, a);
        }
    }
    // The same springs by mass, stiffness and damping, with the switch off and on, and with a
    // velocity: does the rule belong to the spring or to the way it was made?
    static const double ratios[] = {0.5, 0.9, 0.99, 1, 1.01, 1.1, 1.25, 1.5, 2, 3, 5, 10};
    static const double stiffness[] = {25, 100, 157.91367041742973, 400};
    static const double velocities[] = {0, 5, -5, 20};
    for (size_t i = 0; i < 4; i++) {
        for (size_t j = 0; j < sizeof(ratios) / sizeof(ratios[0]); j++) {
            for (size_t k = 0; k < (i == 1 ? 4 : 1); k++) {
                for (int allowed = 0; allowed < 2; allowed++) {
                    CASpringAnimation *a = [CASpringAnimation animationWithKeyPath:@"zPosition"];
                    a.stiffness = stiffness[i];
                    a.damping = ratios[j] * 2 * sqrt(stiffness[i]);
                    a.initialVelocity = velocities[k];
                    a.allowsOverdamping = allowed;
                    NSString *what = [NSString
                        stringWithFormat:@"stiffness-%g-ratio-%g-velocity-%g-overdamping-%d",
                                         stiffness[i], ratios[j], velocities[k], allowed];
                    probe_note("spring-rest", "case=%s %s", what.UTF8String,
                               spring_facts(a).UTF8String);
                    if (i == 1 && k == 0 && allowed && ratios[j] > 1)
                        spring_curve(what, a);
                }
            }
        }
    }
}

// R359.

static NSValue *boxed(CATransform3D t)
{
    return [NSValue valueWithCATransform3D:t];
}

static void angles(void)
{
    static const double axes[][3] = {{1, 0, 0}, {0, 1, 0}, {0, 0, 1}, {1, 1, 0}, {1, 0, 1},
                                     {0, 1, 1}, {1, 1, 1}, {1, 2, 3}, {3, 1, -2}};
    static const double degrees[] = {-170, -135, -100, -90, -80, 45,  80,  89,  90,
                                     91,   100,  120,  135, 150, 179, 180, 190, 270};
    NSArray<NSString *> *keys = @[
        @"transform.rotation.x", @"transform.rotation.y", @"transform.rotation.z",
        @"transform.scale.x", @"transform.scale.y", @"transform.scale.z"
    ];
    CALayer *layer = [CALayer layer];
    for (size_t i = 0; i < sizeof(axes) / sizeof(axes[0]); i++) {
        for (size_t j = 0; j < sizeof(degrees) / sizeof(degrees[0]); j++) {
            layer.transform = CATransform3DMakeRotation(degrees[j] * M_PI / 180, axes[i][0],
                                                        axes[i][1], axes[i][2]);
            probe_note("angles", "case=about-%g,%g,%g-by-%g %s", axes[i][0], axes[i][1], axes[i][2],
                       degrees[j], qc_keys(layer, keys).UTF8String);
        }
    }
    // Set one after another, where more than a quarter about y cannot be read back alone.
    static const double three[][3] = {{20, 100, 30},   {100, 20, 30}, {100, 100, 100},
                                      {-120, 95, 170}, {0, 90, 45},   {10, -90, 20}};
    for (size_t i = 0; i < sizeof(three) / sizeof(three[0]); i++) {
        CATransform3D x = CATransform3DMakeRotation(three[i][0] * M_PI / 180, 1, 0, 0);
        CATransform3D y = CATransform3DMakeRotation(three[i][1] * M_PI / 180, 0, 1, 0);
        CATransform3D z = CATransform3DMakeRotation(three[i][2] * M_PI / 180, 0, 0, 1);
        layer.transform = CATransform3DConcat(CATransform3DConcat(x, y), z);
        probe_note("angles", "case=x-%g-then-y-%g-then-z-%g %s", three[i][0], three[i][1],
                   three[i][2], qc_keys(layer, keys).UTF8String);
    }
}

static void mirrors(void)
{
    static const double times[] = {0, 0.25, 0.5, 0.75, 1};
    static const double scales[][3] = {{-1, 1, 1},  {1, -1, 1},  {1, 1, -1},   {-1, -1, 1},
                                       {-1, 1, -1}, {1, -1, -1}, {-1, -1, -1}, {2, -3, 4}};
    CATransform3D turn = CATransform3DMakeRotation(0.5, 0, 0, 1);
    for (size_t i = 0; i < sizeof(scales) / sizeof(scales[0]); i++) {
        CATransform3D m = CATransform3DMakeScale(scales[i][0], scales[i][1], scales[i][2]);
        for (int mode = 0; mode < 3; mode++) {
            CABasicAnimation *a = [CABasicAnimation animationWithKeyPath:@"transform"];
            a.fromValue = boxed(mode == 2 ? m : CATransform3DIdentity);
            a.toValue = boxed(mode == 0 ? m : CATransform3DConcat(m, turn));
            a.duration = 1;
            static const char *const names[] = {"identity-to-mirror", "identity-to-mirror-turned",
                                                "mirror-to-mirror-turned"};
            series("mirrors",
                   [NSString stringWithFormat:@"%s-%g,%g,%g", names[mode], scales[i][0],
                                              scales[i][1], scales[i][2]],
                   a, @"transform", times, 5);
        }
    }
}

// R360.

// A paced walk along a line of 100 sizes and one cubic of one size. At the time t the place on
// the line is t times the whole length, so one value there tells the length of the cubic.
static void pieces(void)
{
    static const double times[] = {0.05, 0.1, 0.25};
    static const double sizes[] = {1, 10, 100, 1000};
    static const double bends[] = {0, 0.05, 0.1, 0.15, 0.2, 0.25, 0.3, 0.4, 0.5, 0.75, 1, 1.5};
    for (size_t i = 0; i < sizeof(sizes) / sizeof(sizes[0]); i++) {
        for (size_t j = 0; j < sizeof(bends) / sizeof(bends[0]); j++) {
            double d = sizes[i];
            double h = bends[j] * d;
            CGMutablePathRef path = CGPathCreateMutable();
            CGPathMoveToPoint(path, NULL, -100 * d, 0);
            CGPathAddLineToPoint(path, NULL, 0, 0);
            CGPathAddCurveToPoint(path, NULL, 0, h, d, h, d, 0);
            CAKeyframeAnimation *a = [CAKeyframeAnimation animationWithKeyPath:@"position"];
            a.path = path;
            a.calculationMode = kCAAnimationPaced;
            a.duration = 1;
            series("path-length", [NSString stringWithFormat:@"size-%g-bend-%g", d, bends[j]], a,
                   @"position", times, 3);
            CGPathRelease(path);
        }
    }
    // The steps inside one piece: between them the place moves evenly.
    double fine[65];
    for (int i = 0; i <= 64; i++)
        fine[i] = i / 64.0;
    CGMutablePathRef one = CGPathCreateMutable();
    CGPathMoveToPoint(one, NULL, 0, 0);
    CGPathAddCurveToPoint(one, NULL, 0, 100, 100, 100, 100, 0);
    CAKeyframeAnimation *a = [CAKeyframeAnimation animationWithKeyPath:@"position"];
    a.path = one;
    a.calculationMode = kCAAnimationPaced;
    a.duration = 1;
    series("path-steps", @"one-cubic", a, @"position", fine, 65);
    CGPathRelease(one);
}

static void key_times(void)
{
    static const double near[] = {0.0001,  0.0002, 0.0003, 0.0004, 0.0005, 0.0006, 0.0008, 0.00095,
                                  0.00105, 0.0015, 0.002,  0.003,  0.004,  0.005,  0.0068, 0.01};
    double times[33];
    static const double durations[] = {1, 10};
    for (int i = 0; i < 2; i++) {
        size_t n = 0;
        for (int side = -1; side <= 1; side += 2) {
            for (size_t j = 0; j < 16; j++)
                times[n++] = (0.5 + side * near[j]) * durations[i];
        }
        times[n++] = 0.5 * durations[i];
        for (int big = 0; big < 2; big++) {
            CAKeyframeAnimation *a = [CAKeyframeAnimation animationWithKeyPath:@"zPosition"];
            a.values = big ? @[ @0, @1000, @4000 ] : @[ @0, @1, @4 ];
            a.duration = durations[i];
            series("key-time",
                   [NSString stringWithFormat:@"duration-%g-size-%d", durations[i], big ? 1000 : 1],
                   a, @"zPosition", times, n);
        }
    }
}

// R361.

static void short_axes(void)
{
    static const double lengths[] = {1e-12, 1e-10, 1e-9, 2e-9, 5e-9, 1e-8, 2e-8, 5e-8, 1e-7,
                                     1e-6,  1e-5,  2e-5, 5e-5, 1e-4, 1e-3, 1e-2, 0.1,  0.5};
    for (size_t i = 0; i < sizeof(lengths) / sizeof(lengths[0]); i++) {
        for (int all = 0; all < 2; all++) {
            double v = lengths[i];
            CATransform3D t = CATransform3DMakeRotation(0.5, v, all ? v : 0, all ? v : 0);
            probe_note("short-axis", "case=%s-%g value=%s identity=%d", all ? "three" : "x", v,
                       qc_transform(t).UTF8String, CATransform3DIsIdentity(t));
        }
    }
}

static void turned_frames(void)
{
    static const double anchors[][2] = {{0.5, 0.5}, {0.25, 0.75}, {1, 0}, {0, 1}, {2, -1}};
    static const double degrees[] = {0, 30, 90, 180, 200};
    for (size_t i = 0; i < sizeof(anchors) / sizeof(anchors[0]); i++) {
        for (size_t j = 0; j < sizeof(degrees) / sizeof(degrees[0]); j++) {
            for (int scaled = 0; scaled < 2; scaled++) {
                CALayer *layer = [CALayer layer];
                layer.bounds = CGRectMake(3, 4, 10, 10);
                layer.anchorPoint = CGPointMake(anchors[i][0], anchors[i][1]);
                CATransform3D t = CATransform3DMakeRotation(degrees[j] * M_PI / 180, 0, 0, 1);
                layer.transform = scaled ? CATransform3DScale(t, 2, -3, 1) : t;
                layer.frame = CGRectMake(5, 7, 30, 80);
                probe_note("turned-frame", "case=anchor-%g,%g-by-%g-scaled-%d %s", anchors[i][0],
                           anchors[i][1], degrees[j], scaled,
                           qc_keys(layer, @[ @"bounds", @"position", @"frame" ]).UTF8String);
            }
        }
    }
}

// R362.

static NSMutableArray<NSString *> *asked;

@interface ProbeAskedLayer : CALayer
@end

@implementation ProbeAskedLayer

+ (id<CAAction>)defaultActionForKey:(NSString *)event
{
    [asked addObject:[NSString stringWithFormat:@"class:%@", event]];
    return [super defaultActionForKey:event];
}

- (id<CAAction>)actionForKey:(NSString *)event
{
    [asked addObject:[NSString stringWithFormat:@"%@:%@", self.name, event]];
    return [super actionForKey:event];
}

@end

@interface ProbeAskedDelegate : NSObject <CALayerDelegate>
@end

@implementation ProbeAskedDelegate

- (id<CAAction>)actionForLayer:(CALayer *)layer forKey:(NSString *)event
{
    (void)layer;
    [asked addObject:[NSString stringWithFormat:@"delegate:%@", event]];
    return nil;
}

@end

static void tell(const char *where, const char *what, CALayer *layer)
{
    probe_note("asked", "case=%s-%s asked=%s animations=%s", where, what,
               asked.count ? [asked componentsJoinedByString:@","].UTF8String : "nothing",
               qc_describe(layer.animationKeys).UTF8String);
    [asked removeAllObjects];
    [layer removeAllAnimations];
}

static ProbeAskedLayer *asked_layer(NSString *name, ProbeAskedDelegate *delegate)
{
    ProbeAskedLayer *layer = [ProbeAskedLayer layer];
    layer.name = name;
    layer.bounds = CGRectMake(0, 0, 10, 10);
    layer.delegate = delegate;
    return layer;
}

static void actions(void)
{
    ProbeAskedDelegate *delegate = [[ProbeAskedDelegate alloc] init];
    asked = [NSMutableArray array];
    for (int shown = 0; shown < 2; shown++) {
        const char *where = shown ? "in-window" : "no-window";
        ProbeAskedLayer *layer = asked_layer(@"layer", delegate);
        if (shown)
            [root addSublayer:layer];
        [CATransaction flush];
        [asked removeAllObjects];
        [layer removeAllAnimations];
        layer.opacity = 0.5f;
        tell(where, "set-opacity", layer);
        layer.opacity = 0.5f;
        tell(where, "set-the-same-opacity", layer);
        layer.frame = CGRectMake(1, 2, 30, 40);
        tell(where, "set-frame", layer);
        layer.name = @"layer";
        tell(where, "set-name", layer);
        [layer setValue:@3 forKey:@"keyOfTheProbe"];
        tell(where, "set-own-key", layer);
        [CATransaction begin];
        [CATransaction setDisableActions:YES];
        layer.opacity = 0.7f;
        [CATransaction commit];
        tell(where, "set-opacity-disabled", layer);
        layer.actions = @{@"opacity" : [CATransition animation]};
        [asked removeAllObjects];
        layer.opacity = 0.2f;
        tell(where, "set-opacity-with-actions", layer);

        ProbeAskedLayer *child = asked_layer(@"child", nil);
        ProbeAskedLayer *other = asked_layer(@"other", nil);
        [CATransaction flush];
        [asked removeAllObjects];
        [layer addSublayer:child];
        tell(where, "add-sublayer", layer);
        [layer insertSublayer:other atIndex:0];
        tell(where, "insert-sublayer", layer);
        [layer addSublayer:other];
        tell(where, "add-again-to-reorder", layer);
        [layer replaceSublayer:child with:asked_layer(@"new", nil)];
        tell(where, "replace-sublayer", layer);
        [other removeFromSuperlayer];
        tell(where, "remove-from-superlayer", layer);
        layer.sublayers = @[ child, other ];
        tell(where, "set-sublayers", layer);
        layer.sublayers = nil;
        tell(where, "set-sublayers-nil", layer);
        layer.mask = child;
        tell(where, "set-mask", layer);
        layer.mask = nil;
        tell(where, "set-mask-nil", layer);
        [CATransaction flush];
        tell(where, "flush", layer);
        [layer removeFromSuperlayer];
    }
    // An animation added by hand to a layer that no window shows: does it start and end?
    CALayer *alone = [CALayer layer];
    CABasicAnimation *a = [CABasicAnimation animationWithKeyPath:@"opacity"];
    a.fromValue = @0;
    a.duration = 0.1;
    __block double ended = -1;
    double const start = CACurrentMediaTime();
    [CATransaction begin];
    [CATransaction setCompletionBlock:^{
      ended = CACurrentMediaTime() - start;
    }];
    [alone addAnimation:a forKey:@"probe"];
    [CATransaction commit];
    probe_note("alone", "case=before-commit keys=%s", qc_describe(alone.animationKeys).UTF8String);
    [CATransaction flush];
    probe_note("alone", "case=after-flush keys=%s begin-is-0=%d",
               qc_describe(alone.animationKeys).UTF8String,
               [alone animationForKey:@"probe"].beginTime == 0);
    ws_spin(0.3);
    probe_note("alone", "case=later keys=%s completion-ran=%d completion-after-ms=%.0f",
               qc_describe(alone.animationKeys).UTF8String, ended >= 0, ended * 1000);
}

// R363.

// Whether another thread can change a layer now, or waits until this one is done.
static NSString *other_thread(void)
{
    dispatch_semaphore_t done = dispatch_semaphore_create(0);
    [NSThread detachNewThreadWithBlock:^{
      CALayer *layer = [CALayer layer];
      layer.position = CGPointMake(1, 1);
      dispatch_semaphore_signal(done);
    }];
    long late = dispatch_semaphore_wait(done, dispatch_time(DISPATCH_TIME_NOW, NSEC_PER_SEC / 2));
    return late ? @"waits" : @"goes-on";
}

@interface ProbeBusyLayer : CALayer
@property BOOL throws;
@property int laidOut;
@end

@implementation ProbeBusyLayer

@dynamic throws, laidOut;

- (void)layoutSublayers
{
    self.laidOut++;
    if (self.throws) {
        self.throws = NO;
        [NSException raise:@"Probe" format:@"from layout"];
    }
    [asked addObject:[@"layout:" stringByAppendingString:other_thread()]];
}

- (void)display
{
    [asked addObject:[@"display:" stringByAppendingString:other_thread()]];
}

@end

static void busy(void)
{
    asked = [NSMutableArray array];
    ProbeBusyLayer *layer = [ProbeBusyLayer layer];
    ProbeBusyLayer *other = [ProbeBusyLayer layer];
    [root addSublayer:layer];
    [root addSublayer:other];
    [CATransaction flush];
    [asked removeAllObjects];
    [layer setNeedsLayout];
    [layer setNeedsDisplay];
    [CATransaction flush];
    tell("in-window", "flush", layer);
    [layer setNeedsLayout];
    [layer layoutIfNeeded];
    tell("in-window", "layout-if-needed", layer);
    // Last, because a Mac may end the program here: then a case has its first line only. The flush
    // above is the same without an exception.
    for (int commit = 0; commit < 2; commit++) {
        const char *caught = "nothing";
        int before = other.laidOut;
        layer.throws = YES;
        probe_note("layout-throws", "case=%s begins", commit ? "commit" : "commit-and-flush");
        @try {
            [CATransaction begin];
            [layer setNeedsLayout];
            [other setNeedsLayout];
            [CATransaction commit];
            if (!commit)
                [CATransaction flush];
        }
        @catch (NSException *e) {
            caught = e.name.UTF8String;
        }
        int at_once = other.laidOut - before;
        NSString *thread = other_thread();
        ws_spin(0.1);
        probe_note("layout-throws",
                   "case=%s caught=%s another-thread=%s other-laid-out=%d after-a-turn=%d",
                   commit ? "commit" : "commit-and-flush", caught, thread.UTF8String, at_once,
                   other.laidOut - before);
        [asked removeAllObjects];
        [layer setNeedsLayout];
        [CATransaction flush];
        tell("in-window", "flush-after-an-exception", layer);
    }
}

int main(int argc, char **argv)
{
    probe_enter(argc, argv);
    alarm(120);
    @autoreleasepool {
        ws_app(NSApplicationActivationPolicyAccessory);
        NSWindow *w = ws_window(NSMakeRect(200, 200, 200, 200), NSWindowStyleMaskBorderless);
        NSView *v = [[NSView alloc] initWithFrame:NSMakeRect(0, 0, 200, 200)];
        root = [CALayer layer];
        v.layer = root;
        v.wantsLayer = YES;
        w.contentView = v;
        [w orderFront:nil];
        ws_spin(0.3);
        springs();
        angles();
        mirrors();
        pieces();
        key_times();
        short_axes();
        turned_frames();
        actions();
        busy();
        [w close];
    }
    return 0;
}
