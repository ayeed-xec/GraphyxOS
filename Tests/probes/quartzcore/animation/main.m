// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// quartzcore/animation: how values move. Most questions are asked of a paused layer: a
// layer with speed 0 shows its animations at its timeOffset, so an animation that begins at
// local time 1 is read at 1 + t by setting timeOffset, with no clock in the answer. The
// probe opens one small window of its own, and asks the same of a layer in no window.

#include "../qc.h"

static CALayer *root;

// A new paused layer in the window, or in no window at all.
static CALayer *paused(BOOL in_window)
{
    CALayer *layer = [CALayer layer];
    layer.bounds = CGRectMake(0, 0, 20, 20);
    layer.speed = 0;
    [CATransaction begin];
    [CATransaction setDisableActions:YES];
    if (in_window)
        [root addSublayer:layer];
    [CATransaction commit];
    [CATransaction flush];
    return layer;
}

// The presentation value of `key` with the layer's time at 1 + t.
static NSString *at(CALayer *layer, NSString *key, double t)
{
    [CATransaction begin];
    [CATransaction setDisableActions:YES];
    layer.timeOffset = 1 + t;
    [CATransaction commit];
    [CATransaction flush];
    CALayer *shown = layer.presentationLayer;
    if (shown == nil)
        return @"no-presentation-layer";
    return qc_key(shown, key);
}

static void add(CALayer *layer, CAAnimation *animation, NSString *key)
{
    animation.beginTime = 1;
    [CATransaction begin];
    [CATransaction setDisableActions:YES];
    [layer addAnimation:animation forKey:key];
    [CATransaction commit];
    [CATransaction flush];
}

static CABasicAnimation *ramp(void)
{
    CABasicAnimation *a = [CABasicAnimation animationWithKeyPath:@"zPosition"];
    a.fromValue = @0;
    a.toValue = @1;
    a.duration = 1;
    return a;
}

static void series(const char *check, const char *what, CAAnimation *animation, NSString *key,
                   const double *times, size_t count)
{
    CALayer *layer = paused(YES);
    add(layer, animation, @"probe");
    NSMutableString *s = [NSMutableString string];
    for (size_t i = 0; i < count; i++)
        [s appendFormat:@" %g:%@", times[i], at(layer, key, times[i])];
    probe_note(check, "case=%s key=%s values%s", what, key.UTF8String, s.UTF8String);
    [layer removeFromSuperlayer];
}

static void timing_function_values(void)
{
    double times[17];
    for (int i = 0; i <= 16; i++)
        times[i] = i / 16.0;
    NSArray<NSString *> *names = @[
        kCAMediaTimingFunctionLinear, kCAMediaTimingFunctionEaseIn, kCAMediaTimingFunctionEaseOut,
        kCAMediaTimingFunctionEaseInEaseOut, kCAMediaTimingFunctionDefault
    ];
    for (NSString *name in names) {
        CABasicAnimation *a = ramp();
        a.timingFunction = [CAMediaTimingFunction functionWithName:name];
        series("timing-function-values", name.UTF8String, a, @"zPosition", times, 17);
    }
    static const float custom[][4] = {
        {0.5f, -0.5f, 0.5f, 1.5f}, {0, 1, 1, 0}, {1, 0, 0, 1}, {-0.5f, 0, 1.5f, 1},
        {0.1f, 0.9f, 0.2f, 1},     {0, 0, 0, 0}, {1, 1, 1, 1}};
    for (size_t i = 0; i < sizeof(custom) / sizeof(custom[0]); i++) {
        CABasicAnimation *a = ramp();
        a.timingFunction = [CAMediaTimingFunction functionWithControlPoints:custom[i][0]:custom[i][1
        ]:custom[i][2]:custom[i][3]];
        char what[96];
        snprintf(what, sizeof(what), "bezier(%g,%g,%g,%g)", (double)custom[i][0],
                 (double)custom[i][1], (double)custom[i][2], (double)custom[i][3]);
        series("timing-function-values", what, a, @"zPosition", times, 17);
    }
    CABasicAnimation *none = ramp();
    series("timing-function-values", "none", none, @"zPosition", times, 17);
}

static void timing(void)
{
    static const double times[] = {-0.5, 0,    0.125, 0.25, 0.5, 0.75, 1, 1.125, 1.25,
                                   1.5,  1.75, 2,     2.25, 2.5, 2.75, 3, 3.5,   4};
    size_t n = sizeof(times) / sizeof(times[0]);
    NSArray<NSString *> *fills =
        @[ kCAFillModeRemoved, kCAFillModeForwards, kCAFillModeBackwards, kCAFillModeBoth ];
    char what[128];
    for (NSString *fill in fills) {
        for (int kept = 0; kept < 2; kept++) {
            CABasicAnimation *a = ramp();
            a.fillMode = fill;
            a.removedOnCompletion = !kept;
            snprintf(what, sizeof(what), "fill-%s-removed-on-completion-%d", fill.UTF8String,
                     !kept);
            series("timing", what, a, @"zPosition", times, n);
        }
    }
    struct {
        const char *name;
        BOOL reverses;
        float count;
        double repeat_duration;
        double offset;
        float speed;
    } cases[] = {
        {"autoreverses", YES, 0, 0, 0, 1},
        {"repeat-2.5", NO, 2.5f, 0, 0, 1},
        {"repeat-0.5", NO, 0.5f, 0, 0, 1},
        {"repeat-1.5-autoreverses", YES, 1.5f, 0, 0, 1},
        {"repeat-duration-2.5", NO, 0, 2.5, 0, 1},
        {"repeat-duration-0.5", NO, 0, 0.5, 0, 1},
        {"repeat-duration-2.5-autoreverses", YES, 0, 2.5, 0, 1},
        {"repeat-2-and-repeat-duration-1.5", NO, 2, 1.5, 0, 1},
        {"time-offset-0.25", NO, 0, 0, 0.25, 1},
        {"time-offset-0.25-repeat-2", NO, 2, 0, 0.25, 1},
        {"time-offset-minus-0.25", NO, 0, 0, -0.25, 1},
        {"speed-2", NO, 0, 0, 0, 2},
        {"speed-0.5", NO, 0, 0, 0, 0.5f},
        {"speed-2-time-offset-0.25", NO, 0, 0, 0.25, 2},
        {"speed-0", NO, 0, 0, 0, 0},
        {"speed-0-time-offset-0.25", NO, 0, 0, 0.25, 0},
        {"speed-minus-1", NO, 0, 0, 0, -1},
        {"speed-minus-1-time-offset-1", NO, 0, 0, 1, -1},
    };
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        CABasicAnimation *a = ramp();
        a.fillMode = kCAFillModeBoth;
        a.removedOnCompletion = NO;
        a.autoreverses = cases[i].reverses;
        a.repeatCount = cases[i].count;
        a.repeatDuration = cases[i].repeat_duration;
        a.timeOffset = cases[i].offset;
        a.speed = cases[i].speed;
        series("timing", cases[i].name, a, @"zPosition", times, n);
    }
    // A group cuts its members at its own duration and gives them its own time.
    CAAnimationGroup *group = [CAAnimationGroup animation];
    CABasicAnimation *late = ramp();
    late.beginTime = 0.5;
    late.fillMode = kCAFillModeBoth;
    group.animations = @[ late ];
    group.duration = 1;
    group.fillMode = kCAFillModeBoth;
    group.removedOnCompletion = NO;
    series("timing", "group-1s-member-begins-0.5", group, @"zPosition", times, n);
    CAAnimationGroup *fast = [CAAnimationGroup animation];
    fast.animations = @[ ramp() ];
    fast.duration = 2;
    fast.speed = 2;
    fast.fillMode = kCAFillModeBoth;
    fast.removedOnCompletion = NO;
    series("timing", "group-speed-2-member-1s", fast, @"zPosition", times, n);
    // Additive and cumulative, over a layer whose own value is 10.
    for (int mode = 0; mode < 3; mode++) {
        CALayer *layer = paused(YES);
        [CATransaction begin];
        [CATransaction setDisableActions:YES];
        layer.zPosition = 10;
        [CATransaction commit];
        CABasicAnimation *a = ramp();
        a.additive = mode != 1;
        a.cumulative = mode != 0;
        a.repeatCount = 3;
        a.fillMode = kCAFillModeBoth;
        a.removedOnCompletion = NO;
        add(layer, a, @"probe");
        NSMutableString *s = [NSMutableString string];
        for (size_t i = 0; i < n; i++)
            [s appendFormat:@" %g:%@", times[i], at(layer, @"zPosition", times[i])];
        probe_note("timing", "case=additive-%d-cumulative-%d key=zPosition values%s", mode != 1,
                   mode != 0, s.UTF8String);
        [layer removeFromSuperlayer];
    }
}

static void basic_values(void)
{
    static const double times[] = {0, 0.25, 0.5, 1};
    struct {
        const char *name;
        __unsafe_unretained id from, to, by;
    } cases[] = {
        {"from-to", @2, @6, nil}, {"from-by", @2, nil, @6},    {"by-to", nil, @6, @4},
        {"from", @2, nil, nil},   {"to", nil, @6, nil},        {"by", nil, nil, @6},
        {"none", nil, nil, nil},  {"all-three", @2, @6, @100},
    };
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        CALayer *layer = paused(YES);
        [CATransaction begin];
        [CATransaction setDisableActions:YES];
        layer.zPosition = 10;
        [CATransaction commit];
        CABasicAnimation *a = [CABasicAnimation animationWithKeyPath:@"zPosition"];
        a.fromValue = cases[i].from;
        a.toValue = cases[i].to;
        a.byValue = cases[i].by;
        a.duration = 1;
        a.fillMode = kCAFillModeBoth;
        add(layer, a, @"probe");
        NSMutableString *s = [NSMutableString string];
        for (size_t j = 0; j < 4; j++)
            [s appendFormat:@" %g:%@", times[j], at(layer, @"zPosition", times[j])];
        probe_note("basic", "case=%s model=10 values%s", cases[i].name, s.UTF8String);
        [layer removeFromSuperlayer];
    }
}

static CGImageRef picture(uint32_t pixel)
{
    CGColorSpaceRef space = CGColorSpaceCreateWithName(kCGColorSpaceSRGB);
    uint32_t pixels[4] = {pixel, pixel, pixel, pixel};
    CGContextRef c = CGBitmapContextCreate(pixels, 2, 2, 8, 8, space,
                                           (CGBitmapInfo)kCGImageAlphaPremultipliedLast);
    CGImageRef image = c ? CGBitmapContextCreateImage(c) : NULL;
    CGContextRelease(c);
    CGColorSpaceRelease(space);
    must(image != NULL, "CGBitmapContextCreateImage");
    return image;
}

static void between(const char *what, NSString *key, id from, id to)
{
    static const double times[] = {0, 0.25, 0.5, 0.75, 1};
    CABasicAnimation *a = [CABasicAnimation animationWithKeyPath:key];
    a.fromValue = from;
    a.toValue = to;
    a.duration = 1;
    a.fillMode = kCAFillModeBoth;
    series("interpolate", what, a, key, times, 5);
}

static void interpolate(void)
{
    CGColorRef red = CGColorCreateSRGB(1, 0, 0, 1);
    CGColorRef clear_blue = CGColorCreateSRGB(0, 0, 1, 0);
    CGColorRef half_green = CGColorCreateSRGB(0, 1, 0, 0.5);
    CGColorRef gray = CGColorCreateGenericGray(0.25, 1);
    between("color-red-to-clear-blue", @"backgroundColor", (__bridge id)red,
            (__bridge id)clear_blue);
    between("color-red-to-half-green", @"backgroundColor", (__bridge id)red,
            (__bridge id)half_green);
    between("color-gray-space-to-red", @"backgroundColor", (__bridge id)gray, (__bridge id)red);
    CGColorRelease(red);
    CGColorRelease(clear_blue);
    CGColorRelease(half_green);
    CGColorRelease(gray);
    NSValue *identity = [NSValue valueWithCATransform3D:CATransform3DIdentity];
    struct {
        const char *name;
        CATransform3D to;
    } turns[] = {
        {"transform-to-quarter-turn-z", CATransform3DMakeRotation(M_PI / 2, 0, 0, 1)},
        {"transform-to-half-turn-z", CATransform3DMakeRotation(M_PI, 0, 0, 1)},
        {"transform-to-three-quarter-turn-z", CATransform3DMakeRotation(3 * M_PI / 2, 0, 0, 1)},
        {"transform-to-full-turn-z", CATransform3DMakeRotation(2 * M_PI, 0, 0, 1)},
        {"transform-to-quarter-turn-x", CATransform3DMakeRotation(M_PI / 2, 1, 0, 0)},
        {"transform-to-turn-111", CATransform3DMakeRotation(2, 1, 1, 1)},
        {"transform-to-scale-3", CATransform3DMakeScale(3, 3, 3)},
        {"transform-to-mirror-x", CATransform3DMakeScale(-1, 1, 1)},
        {"transform-to-translate", CATransform3DMakeTranslation(10, 20, 30)},
        {"transform-to-scale-and-turn",
         CATransform3DConcat(CATransform3DMakeScale(2, 3, 1),
                             CATransform3DMakeRotation(M_PI / 2, 0, 0, 1))},
        {"transform-to-shear",
         CATransform3DMakeAffineTransform(CGAffineTransformMake(1, 0, 1, 1, 0, 0))},
    };
    for (size_t i = 0; i < sizeof(turns) / sizeof(turns[0]); i++)
        between(turns[i].name, @"transform", identity,
                [NSValue valueWithCATransform3D:turns[i].to]);
    CATransform3D depth = CATransform3DIdentity;
    depth.m34 = -0.01;
    between("transform-to-perspective", @"transform", identity,
            [NSValue valueWithCATransform3D:depth]);
    between("transform-quarter-to-minus-quarter", @"transform",
            [NSValue valueWithCATransform3D:CATransform3DMakeRotation(M_PI / 2, 0, 0, 1)],
            [NSValue valueWithCATransform3D:CATransform3DMakeRotation(-M_PI / 2, 0, 0, 1)]);
    between("rotation-z-key-path-to-three-turns", @"transform.rotation.z", @0, @(6 * M_PI));
    between("scale-key-path", @"transform.scale", @1, @3);
    between("translation-key-path", @"transform.translation",
            [NSValue valueWithSize:NSMakeSize(0, 0)], [NSValue valueWithSize:NSMakeSize(10, 20)]);
    between("bounds", @"bounds", [NSValue valueWithRect:NSMakeRect(0, 0, 10, 10)],
            [NSValue valueWithRect:NSMakeRect(4, 8, 30, 50)]);
    between("position", @"position", [NSValue valueWithPoint:NSMakePoint(0, 0)],
            [NSValue valueWithPoint:NSMakePoint(10, -20)]);
    between("position-x-key-path", @"position.x", @0, @10);
    between("shadow-offset", @"shadowOffset", [NSValue valueWithSize:NSMakeSize(0, 0)],
            [NSValue valueWithSize:NSMakeSize(10, 20)]);
    between("opacity-past-1", @"opacity", @0, @3);
    between("hidden", @"hidden", @NO, @YES);
    between("masks-to-bounds", @"masksToBounds", @NO, @YES);
    between("contents-gravity", @"contentsGravity", kCAGravityCenter, kCAGravityTop);
    between("name-not-animatable", @"name", @"from", @"to");
    between("own-key-number", @"numberOfTheProbe", @0, @10);
    CGPathRef small = CGPathCreateWithRect(CGRectMake(0, 0, 10, 10), NULL);
    CGPathRef large = CGPathCreateWithRect(CGRectMake(0, 0, 30, 50), NULL);
    CGPathRef oval = CGPathCreateWithEllipseInRect(CGRectMake(0, 0, 30, 50), NULL);
    between("shadow-path-rect-to-rect", @"shadowPath", (__bridge id)small, (__bridge id)large);
    between("shadow-path-rect-to-oval", @"shadowPath", (__bridge id)small, (__bridge id)oval);
    CGPathRelease(small);
    CGPathRelease(large);
    CGPathRelease(oval);
    CGImageRef first = picture(0xff0000ff);
    CGImageRef second = picture(0xffff0000);
    CALayer *layer = paused(YES);
    CABasicAnimation *a = [CABasicAnimation animationWithKeyPath:@"contents"];
    a.fromValue = (__bridge id)first;
    a.toValue = (__bridge id)second;
    a.duration = 1;
    a.fillMode = kCAFillModeBoth;
    add(layer, a, @"probe");
    NSMutableString *s = [NSMutableString string];
    static const double times[] = {0, 0.25, 0.5, 0.75, 1};
    for (size_t i = 0; i < 5; i++) {
        [CATransaction begin];
        [CATransaction setDisableActions:YES];
        layer.timeOffset = 1 + times[i];
        [CATransaction commit];
        [CATransaction flush];
        id shown = layer.presentationLayer.contents;
        [s appendFormat:@" %g:%s", times[i],
                        shown == (__bridge id)first    ? "from"
                        : shown == (__bridge id)second ? "to"
                        : shown == nil                 ? "nil"
                                                       : "other"];
    }
    probe_note("interpolate", "case=contents values%s", s.UTF8String);
    [layer removeFromSuperlayer];
    CGImageRelease(first);
    CGImageRelease(second);
}

static void keyframes(void)
{
    double times[17];
    for (int i = 0; i <= 16; i++)
        times[i] = i / 16.0;
    NSArray<NSString *> *modes = @[
        kCAAnimationLinear, kCAAnimationDiscrete, kCAAnimationPaced, kCAAnimationCubic,
        kCAAnimationCubicPaced
    ];
    char what[128];
    for (NSString *mode in modes) {
        CAKeyframeAnimation *a = [CAKeyframeAnimation animationWithKeyPath:@"zPosition"];
        a.values = @[ @0, @10, @4, @20 ];
        a.calculationMode = mode;
        a.duration = 1;
        snprintf(what, sizeof(what), "numbers-%s", mode.UTF8String);
        series("keyframe", what, a, @"zPosition", times, 17);
        a = [CAKeyframeAnimation animationWithKeyPath:@"zPosition"];
        a.values = @[ @0, @10, @4, @20 ];
        a.keyTimes = @[ @0, @0.5, @0.75, @1 ];
        a.calculationMode = mode;
        a.duration = 1;
        snprintf(what, sizeof(what), "numbers-key-times-%s", mode.UTF8String);
        series("keyframe", what, a, @"zPosition", times, 17);
        a = [CAKeyframeAnimation animationWithKeyPath:@"position"];
        a.values = @[
            [NSValue valueWithPoint:NSMakePoint(0, 0)], [NSValue valueWithPoint:NSMakePoint(30, 0)],
            [NSValue valueWithPoint:NSMakePoint(30, 10)],
            [NSValue valueWithPoint:NSMakePoint(0, 50)]
        ];
        a.calculationMode = mode;
        a.duration = 1;
        snprintf(what, sizeof(what), "points-%s", mode.UTF8String);
        series("keyframe", what, a, @"position", times, 17);
    }
    CAKeyframeAnimation *eased = [CAKeyframeAnimation animationWithKeyPath:@"zPosition"];
    eased.values = @[ @0, @10, @20 ];
    eased.timingFunctions = @[
        [CAMediaTimingFunction functionWithName:kCAMediaTimingFunctionEaseIn],
        [CAMediaTimingFunction functionWithName:kCAMediaTimingFunctionEaseOut]
    ];
    eased.timingFunction =
        [CAMediaTimingFunction functionWithName:kCAMediaTimingFunctionEaseInEaseOut];
    eased.duration = 1;
    series("keyframe", "segment-functions-and-own-function", eased, @"zPosition", times, 17);
    CAKeyframeAnimation *shaped = [CAKeyframeAnimation animationWithKeyPath:@"zPosition"];
    shaped.values = @[ @0, @10, @4, @20 ];
    shaped.calculationMode = kCAAnimationCubic;
    shaped.tensionValues = @[ @0.5, @0.5, @0.5, @0.5 ];
    shaped.continuityValues = @[ @-0.5, @-0.5, @-0.5, @-0.5 ];
    shaped.biasValues = @[ @0.25, @0.25, @0.25, @0.25 ];
    shaped.duration = 1;
    series("keyframe", "cubic-tension-0.5-continuity-minus-0.5-bias-0.25", shaped, @"zPosition",
           times, 17);
    CAKeyframeAnimation *one = [CAKeyframeAnimation animationWithKeyPath:@"zPosition"];
    one.values = @[ @7 ];
    one.duration = 1;
    series("keyframe", "one-value", one, @"zPosition", times, 17);
    CAKeyframeAnimation *late = [CAKeyframeAnimation animationWithKeyPath:@"zPosition"];
    late.values = @[ @0, @10 ];
    late.keyTimes = @[ @0.25, @0.75 ];
    late.duration = 1;
    series("keyframe", "key-times-0.25-to-0.75", late, @"zPosition", times, 17);
    CGMutablePathRef path = CGPathCreateMutable();
    CGPathMoveToPoint(path, NULL, 0, 0);
    CGPathAddLineToPoint(path, NULL, 40, 0);
    CGPathAddCurveToPoint(path, NULL, 60, 0, 60, 40, 40, 40);
    CGPathCloseSubpath(path);
    for (NSString *mode in modes) {
        for (int turned = 0; turned < 2; turned++) {
            CAKeyframeAnimation *a = [CAKeyframeAnimation animationWithKeyPath:@"position"];
            a.path = path;
            a.calculationMode = mode;
            a.rotationMode = turned ? kCAAnimationRotateAuto : nil;
            a.duration = 1;
            snprintf(what, sizeof(what), "path-%s-rotate-%d", mode.UTF8String, turned);
            series("keyframe", what, a, @"position", times, 17);
            if (turned) {
                a = [a copy];
                series("keyframe", what, a, @"transform", times, 17);
            }
        }
    }
    CGPathRelease(path);
    NSArray<NSString *> *functions = @[
        kCAValueFunctionRotateX, kCAValueFunctionRotateZ, kCAValueFunctionScale,
        kCAValueFunctionScaleY, kCAValueFunctionTranslate, kCAValueFunctionTranslateZ
    ];
    static const double three[] = {0, 0.5, 1};
    for (NSString *name in functions) {
        CABasicAnimation *a = [CABasicAnimation animationWithKeyPath:@"transform"];
        BOOL triple =
            [name isEqual:kCAValueFunctionScale] || [name isEqual:kCAValueFunctionTranslate];
        a.fromValue = triple ? (id) @[ @1, @2, @3 ] : (id) @1;
        a.toValue = triple ? (id) @[ @3, @6, @9 ] : (id) @3;
        a.valueFunction = [CAValueFunction functionWithName:name];
        a.duration = 1;
        snprintf(what, sizeof(what), "value-function-%s", name.UTF8String);
        series("keyframe", what, a, @"transform", three, 3);
    }
}

static void springs(void)
{
    static const double parameters[][4] = {
        {1, 100, 10, 0}, {1, 100, 20, 0},   {1, 100, 30, 0}, {1, 100, 1, 0},   {1, 100, 0, 0},
        {2, 100, 10, 0}, {1, 400, 10, 0},   {1, 100, 10, 5}, {1, 100, 10, -5}, {1, 100, 20, 10},
        {0.5, 50, 5, 0}, {1, 1000, 100, 0}, {1, 10, 1, 0},   {3, 300, 60, 0},
    };
    double times[33];
    for (int i = 0; i <= 32; i++)
        times[i] = i / 16.0;
    char what[128];
    for (size_t i = 0; i < sizeof(parameters) / sizeof(parameters[0]); i++) {
        CASpringAnimation *a = [CASpringAnimation animationWithKeyPath:@"zPosition"];
        a.fromValue = @0;
        a.toValue = @1;
        a.mass = parameters[i][0];
        a.stiffness = parameters[i][1];
        a.damping = parameters[i][2];
        a.initialVelocity = parameters[i][3];
        probe_note("spring",
                   "case=settling mass=%g stiffness=%g damping=%g velocity=%g "
                   "settling-duration=%s duration-before-set=%s",
                   parameters[i][0], parameters[i][1], parameters[i][2], parameters[i][3],
                   qc_number(a.settlingDuration).UTF8String, qc_number(a.duration).UTF8String);
        a.duration = 2;
        a.fillMode = kCAFillModeBoth;
        snprintf(what, sizeof(what), "curve-mass-%g-stiffness-%g-damping-%g-velocity-%g",
                 parameters[i][0], parameters[i][1], parameters[i][2], parameters[i][3]);
        series("spring", what, a, @"zPosition", times, 33);
    }
    // The same spring cut short and stretched: does the duration scale the curve or cut it?
    for (int i = 0; i < 2; i++) {
        CASpringAnimation *a = [CASpringAnimation animationWithKeyPath:@"zPosition"];
        a.fromValue = @0;
        a.toValue = @1;
        a.duration = i ? 4 : 0.5;
        a.fillMode = kCAFillModeBoth;
        series("spring", i ? "default-spring-duration-4" : "default-spring-duration-0.5", a,
               @"zPosition", times, 33);
    }
    CASpringAnimation *unset = [CASpringAnimation animationWithKeyPath:@"zPosition"];
    unset.fromValue = @0;
    unset.toValue = @1;
    unset.fillMode = kCAFillModeBoth;
    series("spring", "default-spring-duration-not-set", unset, @"zPosition", times, 33);
    static const double perceptual[][2] = {{0.5, 0}, {0.5, 0.3}, {0.5, -0.3},
                                           {1, 0},   {1, 0.5},   {0.25, 0.15},
                                           {2, 0.9}, {0.5, 1},   {0.5, -1}};
    for (size_t i = 0; i < sizeof(perceptual) / sizeof(perceptual[0]); i++) {
        CASpringAnimation *a =
            [[CASpringAnimation alloc] initWithPerceptualDuration:perceptual[i][0]
                                                           bounce:perceptual[i][1]];
        probe_note("spring",
                   "case=perceptual duration=%g bounce=%g mass=%s stiffness=%s "
                   "damping=%s settling-duration=%s animation-duration=%s "
                   "reads-perceptual=%s reads-bounce=%s allows-overdamping=%s",
                   perceptual[i][0], perceptual[i][1], qc_number(a.mass).UTF8String,
                   qc_number(a.stiffness).UTF8String, qc_number(a.damping).UTF8String,
                   qc_number(a.settlingDuration).UTF8String, qc_number(a.duration).UTF8String,
                   qc_key(a, @"perceptualDuration").UTF8String, qc_key(a, @"bounce").UTF8String,
                   qc_key(a, @"allowsOverdamping").UTF8String);
    }
}

static NSString *describe_action(id action)
{
    if (action == nil)
        return @"nil";
    if (action == [NSNull null])
        return @"null";
    NSMutableString *s =
        [NSMutableString stringWithFormat:@"%@", NSStringFromClass([action class])];
    if ([action isKindOfClass:[CAAnimation class]])
        [s appendFormat:@" %@", qc_keys(action, @[
                            @"duration", @"beginTime", @"fillMode", @"timingFunction",
                            @"removedOnCompletion"
                        ])];
    if ([action isKindOfClass:[CAPropertyAnimation class]])
        [s appendFormat:@" %@", qc_keys(action, @[ @"keyPath", @"additive" ])];
    if ([action isKindOfClass:[CABasicAnimation class]])
        [s appendFormat:@" %@", qc_keys(action, @[ @"fromValue", @"toValue", @"byValue" ])];
    if ([action isKindOfClass:[CATransition class]])
        [s appendFormat:@" %@", qc_keys(action, @[ @"type", @"subtype" ])];
    return s;
}

static NSArray<NSString *> *action_keys(void)
{
    return @[
        @"bounds",
        @"position",
        @"zPosition",
        @"anchorPoint",
        @"anchorPointZ",
        @"transform",
        @"sublayerTransform",
        @"frame",
        @"hidden",
        @"doubleSided",
        @"masksToBounds",
        @"opacity",
        @"contents",
        @"contentsRect",
        @"contentsGravity",
        @"contentsScale",
        @"contentsCenter",
        @"backgroundColor",
        @"cornerRadius",
        @"borderWidth",
        @"borderColor",
        @"shadowColor",
        @"shadowOpacity",
        @"shadowOffset",
        @"shadowRadius",
        @"shadowPath",
        @"mask",
        @"sublayers",
        @"filters",
        @"compositingFilter",
        @"backgroundFilters",
        @"shouldRasterize",
        @"rasterizationScale",
        @"name",
        @"speed",
        @"timeOffset",
        @"beginTime",
        @"delegate",
        @"keyOfTheProbe",
        kCAOnOrderIn,
        kCAOnOrderOut,
        kCATransition
    ];
}

@interface Actor : NSObject <CALayerDelegate, CAAnimationDelegate>
@property(copy) NSString *answer;
@property double committed;
@end

@implementation Actor
- (id<CAAction>)actionForLayer:(CALayer *)layer forKey:(NSString *)event
{
    (void)layer;
    (void)event;
    if ([self.answer isEqual:@"null"])
        return (id<CAAction>)[NSNull null];
    if ([self.answer isEqual:@"animation"]) {
        CABasicAnimation *a = [CABasicAnimation animation];
        a.duration = 7;
        return a;
    }
    return nil;
}
- (void)animationDidStart:(CAAnimation *)anim
{
    probe_note("delegate", "event=did-start after-commit-ms=%.1f main-thread=%d begin-time-set=%d",
               (ws_now() - self.committed) * 1000, [NSThread isMainThread], anim.beginTime != 0);
}
- (void)animationDidStop:(CAAnimation *)anim finished:(BOOL)flag
{
    (void)anim;
    probe_note("delegate", "event=did-stop after-commit-ms=%.1f main-thread=%d finished=%d",
               (ws_now() - self.committed) * 1000, [NSThread isMainThread], flag);
}
@end

static void implicit(void)
{
    for (int in_window = 0; in_window < 2; in_window++) {
        CALayer *layer = [CALayer layer];
        layer.bounds = CGRectMake(0, 0, 20, 20);
        if (in_window) {
            [CATransaction begin];
            [CATransaction setDisableActions:YES];
            [root addSublayer:layer];
            [CATransaction commit];
            [CATransaction flush];
        }
        for (NSString *key in action_keys()) {
            probe_note("implicit", "case=action-for-key in-window=%d key=%s action=%s", in_window,
                       key.UTF8String, describe_action([layer actionForKey:key]).UTF8String);
            probe_note("implicit", "case=class-default key=%s action=%s", key.UTF8String,
                       describe_action([CALayer defaultActionForKey:key]).UTF8String);
        }
        [CATransaction begin];
        [CATransaction setAnimationDuration:2];
        [CATransaction
            setAnimationTimingFunction:[CAMediaTimingFunction
                                           functionWithName:kCAMediaTimingFunctionEaseIn]];
        probe_note("implicit", "case=in-transaction-2s-ease-in in-window=%d action=%s", in_window,
                   describe_action([layer actionForKey:@"opacity"]).UTF8String);
        [CATransaction setDisableActions:YES];
        probe_note("implicit", "case=actions-disabled in-window=%d action=%s", in_window,
                   describe_action([layer actionForKey:@"opacity"]).UTF8String);
        [CATransaction commit];

        // What a real change leaves on the layer.
        layer.opacity = 0.5f;
        layer.position = CGPointMake(30, 40);
        layer.backgroundColor = CGColorGetConstantColor(kCGColorBlack);
        probe_note("implicit", "case=after-set in-window=%d keys=%s opacity=%s position=%s",
                   in_window, qc_describe(layer.animationKeys).UTF8String,
                   describe_action([layer animationForKey:@"opacity"]).UTF8String,
                   describe_action([layer animationForKey:@"position"]).UTF8String);
        [CATransaction flush];
        probe_note("implicit", "case=after-flush in-window=%d keys=%s opacity=%s", in_window,
                   qc_describe(layer.animationKeys).UTF8String,
                   describe_action([layer animationForKey:@"opacity"]).UTF8String);
        layer.opacity = 1;
        probe_note("implicit", "case=second-set-while-running in-window=%d keys=%s opacity=%s",
                   in_window, qc_describe(layer.animationKeys).UTF8String,
                   describe_action([layer animationForKey:@"opacity"]).UTF8String);
        [layer removeAllAnimations];

        // The search order: delegate, actions, style, class.
        Actor *actor = [Actor new];
        layer.delegate = actor;
        layer.actions = @{@"opacity" : [CATransition animation]};
        layer.style = @{
            @"actions" : @{
                @"opacity" : [CAAnimationGroup animation],
                @"zPosition" : [CAAnimationGroup animation]
            }
        };
        actor.answer = @"nil";
        probe_note("implicit", "case=delegate-nil in-window=%d opacity=%s zPosition=%s", in_window,
                   describe_action([layer actionForKey:@"opacity"]).UTF8String,
                   describe_action([layer actionForKey:@"zPosition"]).UTF8String);
        actor.answer = @"null";
        probe_note("implicit", "case=delegate-null in-window=%d opacity=%s", in_window,
                   describe_action([layer actionForKey:@"opacity"]).UTF8String);
        actor.answer = @"animation";
        probe_note("implicit", "case=delegate-animation in-window=%d opacity=%s", in_window,
                   describe_action([layer actionForKey:@"opacity"]).UTF8String);
        actor.answer = @"nil";
        layer.actions = (id) @{@"opacity" : [NSNull null]};
        probe_note("implicit", "case=actions-null in-window=%d opacity=%s", in_window,
                   describe_action([layer actionForKey:@"opacity"]).UTF8String);
        layer.delegate = nil;
        [layer removeFromSuperlayer];
    }
}

static void keys_and_copies(void)
{
    CALayer *layer = paused(YES);
    CABasicAnimation *a = ramp();
    [layer addAnimation:a forKey:@"b"];
    [layer addAnimation:a forKey:@"a"];
    [layer addAnimation:a forKey:nil];
    [layer addAnimation:a forKey:nil];
    [layer addAnimation:a forKey:@"c"];
    [layer addAnimation:a forKey:@"b"];
    CAAnimation *kept = [layer animationForKey:@"b"];
    probe_note("keys",
               "case=added-b-a-nil-nil-c-b keys=%s same-object-as-added=%d "
               "same-object-twice=%d",
               qc_describe(layer.animationKeys).UTF8String, kept == a,
               kept == [layer animationForKey:@"b"]);
    @try {
        kept.duration = 3;
        probe_note("keys", "case=change-after-add result=taken duration=%g", kept.duration);
    }
    @catch (NSException *e) {
        probe_note("keys", "case=change-after-add result=raises-%s", e.name.UTF8String);
    }
    [layer removeAnimationForKey:@"a"];
    probe_note("keys", "case=removed-a keys=%s", qc_describe(layer.animationKeys).UTF8String);
    [layer removeAllAnimations];
    probe_note("keys", "case=removed-all keys=%s", qc_describe(layer.animationKeys).UTF8String);
    [layer removeFromSuperlayer];

    // Duration 0 and begin time 0: what is read back before and after the commit.
    CALayer *live = [CALayer layer];
    live.bounds = CGRectMake(0, 0, 20, 20);
    [root addSublayer:live];
    [CATransaction flush];
    [CATransaction begin];
    [CATransaction setAnimationDuration:2];
    CABasicAnimation *zero = [CABasicAnimation animationWithKeyPath:@"zPosition"];
    zero.fromValue = @0;
    zero.toValue = @1;
    [live addAnimation:zero forKey:@"zero"];
    probe_note("default-duration", "case=before-commit transaction=2 read=%s",
               qc_keys([live animationForKey:@"zero"], @[ @"duration", @"beginTime" ]).UTF8String);
    [CATransaction commit];
    double now = CACurrentMediaTime();
    [CATransaction flush];
    CAAnimation *after = [live animationForKey:@"zero"];
    probe_note("default-duration", "case=after-commit read-duration=%g", after.duration);
    probe_note("begin-time", "case=after-commit begin-is-0=%d begin-minus-commit-ms=%.3f",
               after.beginTime == 0, (after.beginTime - now) * 1000);
    ws_spin(0.5);
    double value = live.presentationLayer.zPosition;
    after = [live animationForKey:@"zero"];
    probe_note("default-duration", "case=half-a-second-later still-there=%d value=%g", after != nil,
               value);
    probe_note("begin-time", "case=half-a-second-later begin-is-0=%d begin-minus-commit-ms=%.3f",
               after.beginTime == 0, (after.beginTime - now) * 1000);
    ws_spin(2);
    probe_note("default-duration", "case=2.5-seconds-later still-there=%d",
               [live animationForKey:@"zero"] != nil);
    [live removeFromSuperlayer];
}

static void presentation(void)
{
    CALayer *alone = [CALayer layer];
    alone.zPosition = 3;
    CALayer *shown = alone.presentationLayer;
    probe_note("presentation", "case=no-window-never-committed layer=%s",
               shown ? NSStringFromClass([shown class]).UTF8String : "nil");
    [CATransaction flush];
    shown = alone.presentationLayer;
    probe_note("presentation", "case=no-window-after-flush layer=%s value=%s",
               shown ? NSStringFromClass([shown class]).UTF8String : "nil",
               shown ? qc_key(shown, @"zPosition").UTF8String : "-");
    CALayer *still = paused(NO);
    CABasicAnimation *a = ramp();
    a.fillMode = kCAFillModeBoth;
    add(still, a, @"probe");
    probe_note("presentation", "case=no-window-paused-animation at-0.5=%s",
               at(still, @"zPosition", 0.5).UTF8String);

    CALayer *layer = [CALayer layer];
    layer.bounds = CGRectMake(0, 0, 20, 20);
    [root addSublayer:layer];
    shown = layer.presentationLayer;
    probe_note("presentation", "case=in-window-before-commit layer=%s",
               shown ? NSStringFromClass([shown class]).UTF8String : "nil");
    [CATransaction flush];
    CALayer *first = layer.presentationLayer;
    CALayer *second = layer.presentationLayer;
    probe_note("presentation",
               "case=in-window-after-flush layer=%s same-object-twice=%d "
               "model-of-it-is-layer=%d its-presentation-is-itself=%d "
               "model-of-layer-is-layer=%d its-superlayer-is-presentation=%d",
               first ? NSStringFromClass([first class]).UTF8String : "nil", first == second,
               first.modelLayer == layer, first.presentationLayer == first,
               layer.modelLayer == layer, first.superlayer == root.presentationLayer);
    ws_spin(0.05);
    probe_note("presentation", "case=next-turn same-object-as-before=%d",
               layer.presentationLayer == first);
    [CATransaction begin];
    [CATransaction setDisableActions:YES];
    layer.zPosition = 9;
    probe_note("presentation", "case=set-without-action before-commit=%s",
               qc_key(layer.presentationLayer, @"zPosition").UTF8String);
    [CATransaction commit];
    [CATransaction flush];
    probe_note("presentation", "case=set-without-action after-flush=%s",
               qc_key(layer.presentationLayer, @"zPosition").UTF8String);
    [layer removeFromSuperlayer];
}

static void delegates_and_completions(void)
{
    CALayer *layer = [CALayer layer];
    layer.bounds = CGRectMake(0, 0, 20, 20);
    [root addSublayer:layer];
    [CATransaction flush];

    Actor *actor = [Actor new];
    CABasicAnimation *a = ramp();
    a.duration = 0.2;
    a.delegate = actor;
    actor.committed = ws_now();
    [layer addAnimation:a forKey:@"timed"];
    [CATransaction flush];
    ws_spin(0.5);
    a = ramp();
    a.duration = 5;
    a.delegate = actor;
    actor.committed = ws_now();
    [layer addAnimation:a forKey:@"cut"];
    [CATransaction flush];
    ws_spin(0.1);
    [layer removeAnimationForKey:@"cut"];
    ws_spin(0.2);

    // Nested transactions, each with a block and an animation of another length.
    __block double began = ws_now();
    [CATransaction begin];
    [CATransaction setCompletionBlock:^{
      probe_note("completion", "case=nested block=outer after-ms=%.0f main-thread=%d",
                 (ws_now() - began) * 1000, [NSThread isMainThread]);
    }];
    a = ramp();
    a.duration = 0.1;
    [layer addAnimation:a forKey:@"outer"];
    [CATransaction begin];
    [CATransaction setCompletionBlock:^{
      probe_note("completion", "case=nested block=inner after-ms=%.0f main-thread=%d",
                 (ws_now() - began) * 1000, [NSThread isMainThread]);
    }];
    a = ramp();
    a.duration = 0.4;
    [layer addAnimation:a forKey:@"inner"];
    [CATransaction commit];
    [CATransaction commit];
    ws_spin(0.8);

    // A block, then an animation removed early; a block set twice; a block with an
    // animation that repeats for ever.
    began = ws_now();
    [CATransaction begin];
    [CATransaction setCompletionBlock:^{
      probe_note("completion", "case=animation-removed-at-100ms after-ms=%.0f",
                 (ws_now() - began) * 1000);
    }];
    a = ramp();
    a.duration = 5;
    [layer addAnimation:a forKey:@"long"];
    [CATransaction commit];
    ws_spin(0.1);
    [layer removeAnimationForKey:@"long"];
    ws_spin(0.3);
    began = ws_now();
    [CATransaction begin];
    [CATransaction setCompletionBlock:^{
      probe_note("completion", "case=block-set-twice block=first after-ms=%.0f",
                 (ws_now() - began) * 1000);
    }];
    [CATransaction setCompletionBlock:^{
      probe_note("completion", "case=block-set-twice block=second after-ms=%.0f",
                 (ws_now() - began) * 1000);
    }];
    [CATransaction commit];
    ws_spin(0.2);
    began = ws_now();
    [CATransaction begin];
    [CATransaction setCompletionBlock:^{
      probe_note("completion", "case=implicit-animation-of-0.3s after-ms=%.0f",
                 (ws_now() - began) * 1000);
    }];
    [CATransaction setAnimationDuration:0.3];
    layer.opacity = 0.5f;
    [CATransaction commit];
    ws_spin(0.6);

    // From a thread that has no run loop.
    __block BOOL done = NO;
    NSThread *thread = [[NSThread alloc] initWithBlock:^{
      double start = ws_now();
      [CATransaction begin];
      [CATransaction setCompletionBlock:^{
        probe_note("completion", "case=committed-on-second-thread after-ms=%.0f main-thread=%d",
                   (ws_now() - start) * 1000, [NSThread isMainThread]);
        done = YES;
      }];
      CABasicAnimation *b = ramp();
      b.duration = 0.1;
      [layer addAnimation:b forKey:@"thread"];
      [CATransaction commit];
    }];
    [thread start];
    BOOL came = ws_until(2, ^BOOL {
      return done;
    });
    probe_note("completion", "case=committed-on-second-thread came=%d", came);
    [layer removeFromSuperlayer];
}

static void transaction_values(void)
{
    [CATransaction begin];
    [CATransaction setAnimationDuration:2];
    [CATransaction setDisableActions:YES];
    [CATransaction setValue:@"outer" forKey:@"keyOfTheProbe"];
    [CATransaction begin];
    probe_note("transaction-values",
               "case=inner-sets-nothing duration=%g disable-actions=%d own-key=%s "
               "duration-by-key=%s",
               [CATransaction animationDuration], [CATransaction disableActions],
               qc_describe([CATransaction valueForKey:@"keyOfTheProbe"]).UTF8String,
               qc_describe([CATransaction valueForKey:kCATransactionAnimationDuration]).UTF8String);
    [CATransaction setAnimationDuration:5];
    [CATransaction setValue:@"inner" forKey:@"keyOfTheProbe"];
    [CATransaction commit];
    probe_note("transaction-values", "case=after-inner-commit duration=%g own-key=%s",
               [CATransaction animationDuration],
               qc_describe([CATransaction valueForKey:@"keyOfTheProbe"]).UTF8String);
    [CATransaction commit];
    probe_note("transaction-values",
               "case=after-outer-commit duration=%g disable-actions=%d "
               "own-key=%s",
               [CATransaction animationDuration], [CATransaction disableActions],
               qc_describe([CATransaction valueForKey:@"keyOfTheProbe"]).UTF8String);
    // Values set with no explicit transaction belong to the implicit one.
    [CATransaction setAnimationDuration:3];
    probe_note("transaction-values", "case=implicit-set-3 duration=%g",
               [CATransaction animationDuration]);
    [CATransaction flush];
    probe_note("transaction-values", "case=implicit-after-flush duration=%g",
               [CATransaction animationDuration]);
    ws_spin(0.05);
    probe_note("transaction-values", "case=implicit-next-turn duration=%g",
               [CATransaction animationDuration]);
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
        timing_function_values();
        timing();
        basic_values();
        interpolate();
        keyframes();
        springs();
        implicit();
        keys_and_copies();
        presentation();
        delegates_and_completions();
        transaction_values();
        [w close];
    }
    return 0;
}
