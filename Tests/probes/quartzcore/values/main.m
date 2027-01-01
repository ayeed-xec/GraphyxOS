// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// quartzcore/values: what layers, animations and transforms are before anything is drawn.
// Default values, the control points of the named timing functions, the bits that the
// CATransform3D functions give, key paths into structures and transforms, and hit
// testing. No window is opened and nothing is committed to the window server.

#include "../qc.h"

static NSArray<NSString *> *timing_keys(void)
{
    return @[
        @"beginTime", @"duration", @"speed", @"timeOffset", @"repeatCount", @"repeatDuration",
        @"autoreverses", @"fillMode"
    ];
}

static void defaults(void)
{
    NSArray<NSString *> *layer_keys = [timing_keys() arrayByAddingObjectsFromArray:@[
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
        @"geometryFlipped",
        @"masksToBounds",
        @"opacity",
        @"opaque",
        @"contents",
        @"contentsRect",
        @"contentsGravity",
        @"contentsScale",
        @"contentsCenter",
        @"contentsFormat",
        @"minificationFilter",
        @"magnificationFilter",
        @"minificationFilterBias",
        @"backgroundColor",
        @"cornerRadius",
        @"maskedCorners",
        @"cornerCurve",
        @"borderWidth",
        @"borderColor",
        @"shadowColor",
        @"shadowOpacity",
        @"shadowOffset",
        @"shadowRadius",
        @"shadowPath",
        @"mask",
        @"edgeAntialiasingMask",
        @"allowsEdgeAntialiasing",
        @"allowsGroupOpacity",
        @"shouldRasterize",
        @"rasterizationScale",
        @"needsDisplayOnBoundsChange",
        @"drawsAsynchronously",
        @"autoresizingMask",
        @"filters",
        @"backgroundFilters",
        @"compositingFilter",
        @"actions",
        @"style",
        @"name",
        @"delegate",
        @"layoutManager",
        @"sublayers",
        @"superlayer",
        @"constraints"
    ]];
    CALayer *layer = [CALayer layer];
    for (NSString *key in layer_keys) {
        probe_note("default", "class=CALayer key=%s value=%s class-default=%s", key.UTF8String,
                   qc_key(layer, key).UTF8String,
                   qc_describe([CALayer defaultValueForKey:key]).UTF8String);
    }
    probe_note("default", "class=CALayer key=unknownKeyOfTheProbe value=%s class-default=%s",
               qc_key(layer, @"unknownKeyOfTheProbe").UTF8String,
               qc_describe([CALayer defaultValueForKey:@"unknownKeyOfTheProbe"]).UTF8String);

    NSArray<NSString *> *animation_keys = [timing_keys()
        arrayByAddingObjectsFromArray:@[ @"timingFunction", @"removedOnCompletion", @"delegate" ]];
    NSArray<NSString *> *property_keys =
        @[ @"keyPath", @"additive", @"cumulative", @"valueFunction" ];
    NSDictionary<NSString *, NSArray<NSString *> *> *more = @{
        @"CAAnimation" : @[],
        @"CAPropertyAnimation" : property_keys,
        @"CABasicAnimation" :
            [property_keys arrayByAddingObjectsFromArray:@[ @"fromValue", @"toValue", @"byValue" ]],
        @"CAKeyframeAnimation" : [property_keys arrayByAddingObjectsFromArray:@[
            @"values", @"path", @"keyTimes", @"timingFunctions", @"calculationMode",
            @"tensionValues", @"continuityValues", @"biasValues", @"rotationMode"
        ]],
        @"CASpringAnimation" : [property_keys arrayByAddingObjectsFromArray:@[
            @"fromValue", @"toValue", @"byValue", @"mass", @"stiffness", @"damping",
            @"initialVelocity", @"settlingDuration"
        ]],
        @"CAAnimationGroup" : @[ @"animations" ],
        @"CATransition" : @[ @"type", @"subtype", @"startProgress", @"endProgress", @"filter" ],
    };
    for (NSString *name in [more.allKeys sortedArrayUsingSelector:@selector(compare:)]) {
        CAAnimation *a = [NSClassFromString(name) animation];
        for (NSString *key in [animation_keys arrayByAddingObjectsFromArray:more[name]]) {
            probe_note("default", "class=%s key=%s value=%s class-default=%s", name.UTF8String,
                       key.UTF8String, qc_key(a, key).UTF8String,
                       qc_describe([NSClassFromString(name) defaultValueForKey:key]).UTF8String);
        }
    }
    probe_note("default",
               "class=CATransaction animationDuration=%s disableActions=%d "
               "animationTimingFunction=%s completionBlock=%s",
               qc_number([CATransaction animationDuration]).UTF8String,
               [CATransaction disableActions],
               qc_describe([CATransaction animationTimingFunction]).UTF8String,
               [CATransaction completionBlock] ? "set" : "nil");
}

static void timing_functions(void)
{
    NSArray<NSString *> *names = @[
        kCAMediaTimingFunctionLinear, kCAMediaTimingFunctionEaseIn, kCAMediaTimingFunctionEaseOut,
        kCAMediaTimingFunctionEaseInEaseOut, kCAMediaTimingFunctionDefault
    ];
    for (NSString *name in names) {
        CAMediaTimingFunction *f = [CAMediaTimingFunction functionWithName:name];
        probe_note("timing-function", "name=%s points=%s same-object-twice=%d", name.UTF8String,
                   qc_function(f).UTF8String, f == [CAMediaTimingFunction functionWithName:name]);
    }
    CAMediaTimingFunction *wide = [CAMediaTimingFunction functionWithControlPoints:-
                                                                              0.5f:-
                                                                              2.0f:1.5f:3.0f];
    probe_note("timing-function", "name=outside-0-1 points=%s", qc_function(wide).UTF8String);
}

static void transform_line(const char *what, CATransform3D m)
{
    probe_note("transform", "case=%s value=%s identity=%d affine=%d", what,
               qc_transform(m).UTF8String, CATransform3DIsIdentity(m), CATransform3DIsAffine(m));
}

static CATransform3D sample_matrix(void)
{
    CATransform3D m = CATransform3DIdentity;
    m.m11 = 1.5;
    m.m12 = 0.25;
    m.m13 = -0.5;
    m.m21 = -0.75;
    m.m22 = 2;
    m.m23 = 0.125;
    m.m31 = 0.5;
    m.m32 = -0.25;
    m.m33 = 3;
    m.m34 = -0.002;
    m.m41 = 10;
    m.m42 = -20;
    m.m43 = 30;
    return m;
}

static void transforms(void)
{
    static const double angles[] = {0, 1, M_PI / 6, M_PI / 2, M_PI, -M_PI / 3, 2 * M_PI, 7};
    static const double axes[][3] = {{0, 0, 1},  {1, 0, 0}, {0, 1, 0}, {1, 1, 1},    {0, 0, 2},
                                     {0, 0, -1}, {3, 4, 0}, {0, 0, 0}, {1e-9, 0, 0}, {0.6, 0, 0.8}};
    char what[128];
    for (size_t i = 0; i < sizeof(angles) / sizeof(angles[0]); i++) {
        for (size_t j = 0; j < sizeof(axes) / sizeof(axes[0]); j++) {
            snprintf(what, sizeof(what), "make-rotation(%a;%g,%g,%g)", angles[i], axes[j][0],
                     axes[j][1], axes[j][2]);
            transform_line(
                what, CATransform3DMakeRotation(angles[i], axes[j][0], axes[j][1], axes[j][2]));
        }
    }
    transform_line("make-translation(1.5,-2.5,3.5)", CATransform3DMakeTranslation(1.5, -2.5, 3.5));
    transform_line("make-scale(2,-3,0.5)", CATransform3DMakeScale(2, -3, 0.5));
    CATransform3D s = sample_matrix();
    transform_line("sample", s);
    transform_line("translate(sample;7,11,13)", CATransform3DTranslate(s, 7, 11, 13));
    transform_line("scale(sample;2,3,5)", CATransform3DScale(s, 2, 3, 5));
    transform_line("rotate(sample;1;0,0,1)", CATransform3DRotate(s, 1, 0, 0, 1));
    transform_line("rotate(sample;1;1,2,3)", CATransform3DRotate(s, 1, 1, 2, 3));
    transform_line("rotate(sample;1;0,0,0)", CATransform3DRotate(s, 1, 0, 0, 0));
    CATransform3D r = CATransform3DMakeRotation(0.7, 1, 2, 3);
    transform_line("concat(sample,rotation)", CATransform3DConcat(s, r));
    transform_line("concat(rotation,sample)", CATransform3DConcat(r, s));
    transform_line("invert(sample)", CATransform3DInvert(s));
    transform_line("invert(rotation)", CATransform3DInvert(r));
    transform_line("concat(sample,invert(sample))", CATransform3DConcat(s, CATransform3DInvert(s)));
    transform_line("invert(scale(0,1,1))", CATransform3DInvert(CATransform3DMakeScale(0, 1, 1)));
    static const double small[] = {1e-3, 1e-6, 1e-9, 1e-12, 1e-15, 1e-18, 1e-40, 1e-300};
    for (size_t i = 0; i < sizeof(small) / sizeof(small[0]); i++) {
        snprintf(what, sizeof(what), "invert(scale(%g,1,1))", small[i]);
        transform_line(what, CATransform3DInvert(CATransform3DMakeScale(small[i], 1, 1)));
    }
    CATransform3D almost = CATransform3DIdentity;
    almost.m11 = nextafter(1.0, 2.0);
    transform_line("identity-one-bit-off", almost);
    almost = CATransform3DIdentity;
    almost.m34 = 1e-300;
    transform_line("m34=1e-300", almost);
    almost.m34 = 0;
    almost.m43 = 5;
    transform_line("m43=5", almost);
    almost = CATransform3DIdentity;
    almost.m33 = 2;
    transform_line("m33=2", almost);
    CATransform3D zero = CATransform3DIdentity;
    CATransform3D negative = CATransform3DIdentity;
    negative.m12 = -0.0;
    CATransform3D with_nan = CATransform3DIdentity;
    with_nan.m12 = NAN;
    probe_note("transform", "case=equal zero-and-minus-zero=%d nan-and-itself=%d identity=%d",
               CATransform3DEqualToTransform(zero, negative),
               CATransform3DEqualToTransform(with_nan, with_nan),
               CATransform3DEqualToTransform(zero, CATransform3DIdentity));
    CGAffineTransform a = CGAffineTransformMake(1.5, 0.25, -0.75, 2, 10, -20);
    CATransform3D from = CATransform3DMakeAffineTransform(a);
    transform_line("make-affine(1.5,0.25,-0.75,2,10,-20)", from);
    CGAffineTransform back = CATransform3DGetAffineTransform(from);
    probe_note("transform", "case=get-affine(make-affine) a=%g b=%g c=%g d=%g tx=%g ty=%g", back.a,
               back.b, back.c, back.d, back.tx, back.ty);
    back = CATransform3DGetAffineTransform(s);
    probe_note("transform", "case=get-affine(sample) a=%g b=%g c=%g d=%g tx=%g ty=%g", back.a,
               back.b, back.c, back.d, back.tx, back.ty);
    NSValue *boxed = [NSValue valueWithCATransform3D:s];
    probe_note("transform", "case=value encoding=%s equal=%d", boxed.objCType,
               CATransform3DEqualToTransform(boxed.CATransform3DValue, s));
}

static NSArray<NSString *> *transform_paths(void)
{
    return @[
        @"transform.rotation", @"transform.rotation.x", @"transform.rotation.y",
        @"transform.rotation.z", @"transform.scale", @"transform.scale.x", @"transform.scale.y",
        @"transform.scale.z", @"transform.translation", @"transform.translation.x",
        @"transform.translation.y", @"transform.translation.z"
    ];
}

static void set_path(const char *check, const char *what, CATransform3D start, NSString *path,
                     id value)
{
    CALayer *layer = [CALayer layer];
    layer.transform = start;
    NSString *result;
    @try {
        [layer setValue:value forKeyPath:path];
        result = qc_transform(layer.transform);
    }
    @catch (NSException *e) {
        result = [NSString stringWithFormat:@"raises-%@", e.name];
    }
    probe_note(check, "case=%s set=%s to=%s transform=%s", what, path.UTF8String,
               qc_describe(value).UTF8String, result.UTF8String);
}

static void key_paths(void)
{
    CALayer *layer = [CALayer layer];
    layer.bounds = CGRectMake(1, 2, 30, 40);
    layer.position = CGPointMake(5, 6);
    layer.anchorPoint = CGPointMake(0.25, 0.75);
    layer.shadowOffset = CGSizeMake(7, 8);
    NSArray<NSString *> *paths = @[
        @"position.x", @"position.y", @"bounds.origin", @"bounds.origin.x", @"bounds.origin.y",
        @"bounds.size", @"bounds.size.width", @"bounds.size.height", @"frame.origin.x",
        @"frame.size.width", @"anchorPoint.x", @"anchorPoint.y", @"shadowOffset.width",
        @"shadowOffset.height", @"contentsRect.size.width", @"position.z", @"bounds.width"
    ];
    qc_note("key-path", [@"case=read " stringByAppendingString:qc_keys(layer, paths)]);
    [layer setValue:@11 forKeyPath:@"position.x"];
    [layer setValue:@50 forKeyPath:@"bounds.size.width"];
    [layer setValue:[NSValue valueWithPoint:NSMakePoint(3, 4)] forKeyPath:@"bounds.origin"];
    [layer setValue:@9 forKeyPath:@"shadowOffset.height"];
    qc_note("key-path", [@"case=after-set " stringByAppendingString:qc_keys(layer, @[
                                                @"position", @"bounds", @"frame", @"shadowOffset"
                                            ])]);
    [layer setValue:@"kept" forKey:@"keyOfTheProbe"];
    [layer setValue:@12.5 forKey:@"numberOfTheProbe"];
    qc_note("key-path",
            [@"case=own-keys " stringByAppendingString:qc_keys(layer, @[
                                   @"keyOfTheProbe", @"numberOfTheProbe", @"neverSetByTheProbe"
                               ])]);
    CALayer *copy = [[CALayer alloc] initWithLayer:layer];
    qc_note(
        "key-path",
        [@"case=init-with-layer "
            stringByAppendingString:qc_keys(copy, @[ @"keyOfTheProbe", @"position", @"bounds" ])]);

    struct {
        const char *name;
        CATransform3D m;
    } cases[] = {
        {"identity", CATransform3DIdentity},
        {"rotate-z-30", CATransform3DMakeRotation(M_PI / 6, 0, 0, 1)},
        {"rotate-z-200", CATransform3DMakeRotation(200 * M_PI / 180, 0, 0, 1)},
        {"rotate-x-40", CATransform3DMakeRotation(40 * M_PI / 180, 1, 0, 0)},
        {"rotate-y-100", CATransform3DMakeRotation(100 * M_PI / 180, 0, 1, 0)},
        {"rotate-x-then-y", CATransform3DConcat(CATransform3DMakeRotation(0.5, 1, 0, 0),
                                                CATransform3DMakeRotation(0.7, 0, 1, 0))},
        {"rotate-111", CATransform3DMakeRotation(1, 1, 1, 1)},
        {"scale-2-3-4", CATransform3DMakeScale(2, 3, 4)},
        {"scale-then-rotate-z", CATransform3DConcat(CATransform3DMakeScale(2, 3, 4),
                                                    CATransform3DMakeRotation(0.5, 0, 0, 1))},
        {"rotate-z-then-scale", CATransform3DConcat(CATransform3DMakeRotation(0.5, 0, 0, 1),
                                                    CATransform3DMakeScale(2, 3, 4))},
        {"mirror-x", CATransform3DMakeScale(-1, 1, 1)},
        {"mirror-xy", CATransform3DMakeScale(-2, -3, 1)},
        {"shear", CATransform3DMakeAffineTransform(CGAffineTransformMake(1, 0, 0.5, 1, 0, 0))},
        {"translate", CATransform3DMakeTranslation(5, 6, 7)},
        {"sample", sample_matrix()},
    };
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        CALayer *l = [CALayer layer];
        l.transform = cases[i].m;
        probe_note("key-path-transform", "case=%s read %s", cases[i].name,
                   qc_keys(l, transform_paths()).UTF8String);
        set_path("key-path-transform", cases[i].name, cases[i].m, @"transform.rotation.z", @1);
        set_path("key-path-transform", cases[i].name, cases[i].m, @"transform.rotation.x", @1);
        set_path("key-path-transform", cases[i].name, cases[i].m, @"transform.rotation.y", @1);
        set_path("key-path-transform", cases[i].name, cases[i].m, @"transform.rotation", @1);
        set_path("key-path-transform", cases[i].name, cases[i].m, @"transform.scale", @2);
        set_path("key-path-transform", cases[i].name, cases[i].m, @"transform.scale.x", @5);
        set_path("key-path-transform", cases[i].name, cases[i].m, @"transform.scale.z", @5);
        set_path("key-path-transform", cases[i].name, cases[i].m, @"transform.translation.x", @9);
        set_path("key-path-transform", cases[i].name, cases[i].m, @"transform.translation.z", @9);
        set_path("key-path-transform", cases[i].name, cases[i].m, @"transform.translation",
                 [NSValue valueWithSize:NSMakeSize(8, 9)]);
    }
    // Two sets after each other: is the second applied to what the first left?
    CALayer *twice = [CALayer layer];
    [twice setValue:@0.5 forKeyPath:@"transform.rotation.z"];
    [twice setValue:@2 forKeyPath:@"transform.scale.x"];
    [twice setValue:@0.25 forKeyPath:@"transform.rotation.x"];
    probe_note("key-path-transform", "case=three-sets transform=%s read %s",
               qc_transform(twice.transform).UTF8String,
               qc_keys(twice, transform_paths()).UTF8String);
}

static void frames(void)
{
    CALayer *layer = [CALayer layer];
    layer.frame = CGRectMake(10, 20, 100, 50);
    qc_note("frame",
            [@"case=set-frame "
                stringByAppendingString:qc_keys(layer, @[ @"bounds", @"position", @"frame" ])]);
    layer.anchorPoint = CGPointMake(0, 0);
    qc_note("frame", [@"case=anchor-0-0 "
                         stringByAppendingString:qc_keys(layer, @[ @"position", @"frame" ])]);
    layer.transform = CATransform3DMakeRotation(M_PI / 2, 0, 0, 1);
    qc_note("frame",
            [@"case=rotated-quarter " stringByAppendingString:qc_keys(layer, @[ @"frame" ])]);
    layer.frame = CGRectMake(0, 0, 30, 80);
    qc_note("frame",
            [@"case=set-frame-while-rotated "
                stringByAppendingString:qc_keys(layer, @[ @"bounds", @"position", @"frame" ])]);
    layer.transform = CATransform3DMakeRotation(M_PI / 4, 0, 0, 1);
    qc_note("frame",
            [@"case=rotated-eighth " stringByAppendingString:qc_keys(layer, @[ @"frame" ])]);
    layer.transform = CATransform3DMakeRotation(M_PI / 4, 0, 1, 0);
    qc_note("frame",
            [@"case=rotated-about-y " stringByAppendingString:qc_keys(layer, @[ @"frame" ])]);
    CALayer *parent = [CALayer layer];
    parent.bounds = CGRectMake(5, 7, 200, 200);
    parent.sublayerTransform = CATransform3DMakeScale(2, 2, 1);
    CALayer *child = [CALayer layer];
    child.frame = CGRectMake(10, 10, 20, 20);
    [parent addSublayer:child];
    CGPoint p = [child convertPoint:CGPointMake(0, 0) toLayer:parent];
    CGPoint q = [parent convertPoint:CGPointMake(0, 0) toLayer:child];
    probe_note("frame",
               "case=convert child-origin-in-parent=%g,%g parent-origin-in-child=%g,%g "
               "child-frame=%s",
               p.x, p.y, q.x, q.y, qc_key(child, @"frame").UTF8String);
    parent.geometryFlipped = YES;
    p = [child convertPoint:CGPointMake(0, 0) toLayer:parent];
    probe_note("frame", "case=convert-flipped child-origin-in-parent=%g,%g contents-flipped=%d,%d",
               p.x, p.y, [parent contentsAreFlipped], [child contentsAreFlipped]);
}

static CALayer *named(NSString *name, CGRect frame)
{
    CALayer *layer = [CALayer layer];
    layer.name = name;
    layer.frame = frame;
    return layer;
}

static void hit(const char *what, CALayer *root, CGPoint p)
{
    CALayer *found = [root hitTest:p];
    probe_note("hit-test", "case=%s point=%g,%g hit=%s", what, p.x, p.y,
               found ? (found.name ? found.name.UTF8String : "unnamed") : "nil");
}

static void hit_tests(void)
{
    CALayer *root = named(@"root", CGRectMake(0, 0, 200, 200));
    CALayer *a = named(@"a", CGRectMake(20, 20, 100, 100));
    CALayer *b = named(@"b", CGRectMake(60, 60, 100, 100));
    CALayer *inner = named(@"inner", CGRectMake(80, 80, 100, 100));
    [root addSublayer:a];
    [root addSublayer:b];
    [a addSublayer:inner];
    hit("plain", root, CGPointMake(30, 30));
    hit("overlap-later-sibling", root, CGPointMake(70, 70));
    hit("child-outside-its-parent", root, CGPointMake(170, 170));
    hit("edge-low", root, CGPointMake(0, 0));
    hit("edge-high", root, CGPointMake(200, 200));
    hit("edge-just-inside", root, CGPointMake(199.5, 199.5));
    hit("outside", root, CGPointMake(250, 10));
    probe_note("hit-test", "case=contains low=%d high=%d", [root containsPoint:CGPointMake(0, 0)],
               [root containsPoint:CGPointMake(200, 200)]);
    root.position = CGPointMake(150, 150);
    hit("root-moved-point-in-superlayer-space", root, CGPointMake(60, 60));
    root.position = CGPointMake(100, 100);
    a.zPosition = 5;
    hit("z-position-earlier-sibling-higher", root, CGPointMake(70, 70));
    a.zPosition = 0;
    b.hidden = YES;
    hit("hidden", root, CGPointMake(70, 70));
    b.hidden = NO;
    b.opacity = 0;
    hit("opacity-0", root, CGPointMake(70, 70));
    b.opacity = 1;
    a.masksToBounds = YES;
    hit("masks-to-bounds-child-outside", root, CGPointMake(170, 170));
    hit("masks-to-bounds-child-inside", root, CGPointMake(110, 110));
    a.masksToBounds = NO;
    CALayer *mask = named(@"mask", CGRectMake(0, 0, 10, 10));
    mask.backgroundColor = CGColorGetConstantColor(kCGColorBlack);
    b.mask = mask;
    hit("mask-outside-it", root, CGPointMake(150, 150));
    hit("mask-inside-it", root, CGPointMake(65, 65));
    b.mask = nil;
    b.transform = CATransform3DMakeRotation(M_PI / 4, 0, 0, 1);
    hit("rotated-corner-of-frame", root, CGPointMake(62, 62));
    hit("rotated-centre", root, CGPointMake(110, 110));
    b.transform = CATransform3DIdentity;
    b.bounds = CGRectMake(0, 0, 0, 0);
    hit("empty-bounds", root, CGPointMake(110, 110));
}

int main(int argc, char **argv)
{
    probe_enter(argc, argv);
    alarm(60);
    @autoreleasepool {
        defaults();
        timing_functions();
        transforms();
        key_paths();
        frames();
        hit_tests();
    }
    return 0;
}
