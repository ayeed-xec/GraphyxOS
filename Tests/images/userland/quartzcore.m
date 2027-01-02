/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * QuartzCore.framework as a program uses it, without pixels: layers and their tree, values by key
 * path, transactions, actions, animations and the presentation layer, layout, and the run loop
 * that commits. The numbers under the classes are checked by Tests/host/quartzcore_*.
 */

#include <Foundation/Foundation.h>
#include <QuartzCore/QuartzCore.h>
#include <dispatch/dispatch.h>
#include <math.h>
#include <pthread.h>
#include <unistd.h>

#include "check.h"

static BOOL near(double a, double b)
{
    return fabs(a - b) < 1e-9;
}

/* The functions of CGGeometry.h come with CoreGraphics. */
static CGPoint point(CGFloat x, CGFloat y)
{
    return (CGPoint){x, y};
}

static CGRect rect(CGFloat x, CGFloat y, CGFloat width, CGFloat height)
{
    return (CGRect){{x, y}, {width, height}};
}

static BOOL same_point(CGPoint a, CGPoint b)
{
    return near(a.x, b.x) && near(a.y, b.y);
}

static BOOL same_rect(CGRect a, CGRect b)
{
    return same_point(a.origin, b.origin) && near(a.size.width, b.size.width) &&
           near(a.size.height, b.size.height);
}

/* Runs the main run loop until the flag is set, for five seconds at most. */
static BOOL wait_for(const BOOL *flag)
{
    CFAbsoluteTime const end = CFAbsoluteTimeGetCurrent() + 5;

    while (!*(const volatile BOOL *)flag && CFAbsoluteTimeGetCurrent() < end)
        CFRunLoopRunInMode(kCFRunLoopDefaultMode, 0.05, true);
    return *flag;
}

static int live;

/* What a window does for the layer it shows. */
@interface CALayer (Window)
- (void)setHosted:(BOOL)hosted;
@end

@interface ProbeLayer : CALayer
@property int laidOut;
@property int displayed;
@property CGFloat level;
@end

@implementation ProbeLayer

@dynamic level;

- (instancetype)init
{
    self = [super init];
    live += self != nil;
    return self;
}

- (instancetype)initWithLayer:(id)layer
{
    self = [super initWithLayer:layer];
    live += self != nil;
    return self;
}

- (void)dealloc
{
    live--;
    [super dealloc];
}

+ (BOOL)needsDisplayForKey:(NSString *)key
{
    return [key isEqualToString:@"level"] || [super needsDisplayForKey:key];
}

- (void)layoutSublayers
{
    self.laidOut++;
    [super layoutSublayers];
}

- (void)display
{
    self.displayed++;
    [super display];
}

@end

@interface ProbeDelegate : NSObject <CALayerDelegate, CAAnimationDelegate, CAAction> {
  @public
    int asked, ran;
    BOOL started, stopped, finished;
}
@end

@implementation ProbeDelegate

- (id<CAAction>)actionForLayer:(CALayer *)layer forKey:(NSString *)event
{
    (void)layer;
    asked++;
    if ([event isEqualToString:@"position"])
        return self;
    return [event isEqualToString:@"opacity"] ? (id<CAAction>)[NSNull null] : nil;
}

- (void)runActionForKey:(NSString *)event object:(id)object arguments:(NSDictionary *)arguments
{
    (void)arguments;
    /* The layer has the new value when its action runs. */
    if ([event isEqualToString:@"position"] && [(CALayer *)object position].x == 30)
        ran++;
}

- (void)animationDidStart:(CAAnimation *)animation
{
    (void)animation;
    started = YES;
}

- (void)animationDidStop:(CAAnimation *)animation finished:(BOOL)flag
{
    (void)animation;
    stopped = YES;
    finished = flag;
}

@end

static void check_values(void)
{
    CALayer *layer = [CALayer layer];
    CATransform3D turned;

    CHECK([layer isKindOfClass:[CALayer class]]);
    CHECK(near([layer opacity], 1));
    CHECK(same_point([layer anchorPoint], point(0.5, 0.5)));
    CHECK([[layer contentsGravity] isEqualToString:kCAGravityResize]);
    CHECK([layer superlayer] == nil && [layer sublayers] == nil);

    [layer setFrame:rect(10, 20, 100, 50)];
    CHECK(same_point([layer position], point(60, 45)));
    CHECK(same_rect([layer bounds], rect(0, 0, 100, 50)));
    CHECK(same_rect([layer frame], rect(10, 20, 100, 50)));

    [layer setValue:[NSNumber numberWithDouble:7] forKeyPath:@"position.x"];
    CHECK(near([layer position].x, 7) && near([layer position].y, 45));
    CHECK(near([[layer valueForKeyPath:@"bounds.size.width"] doubleValue], 100));
    [layer setValue:[NSNumber numberWithDouble:0.5] forKeyPath:@"transform.rotation.z"];
    turned = [layer transform];
    CHECK(near(turned.m11, cos(0.5)) && near(turned.m12, sin(0.5)));
    CHECK(near([[layer valueForKeyPath:@"transform.rotation.z"] doubleValue], 0.5));

    /* A layer keeps a value for any key. */
    [layer setValue:@"kept" forKey:@"mine"];
    CHECK([[layer valueForKey:@"mine"] isEqual:@"kept"]);
    [layer setValue:nil forKey:@"mine"];
    CHECK([layer valueForKey:@"mine"] == nil);
    [layer setName:@"first"];
    CHECK([[layer name] isEqualToString:@"first"]);

    /* Nil where the default is 0, and each number of its property's type. */
    CHECK(near([[CALayer defaultValueForKey:@"opacity"] doubleValue], 1));
    CHECK([CALayer defaultValueForKey:@"position"] == nil);
    CHECK([CALayer defaultValueForKey:@"zPosition"] == nil);
    CHECK([CALayer defaultValueForKey:@"transform"] == nil);
    CHECK([[CALayer defaultValueForKey:@"hidden"] isEqual:[NSNumber numberWithBool:NO]]);
    CHECK(strcmp([[layer valueForKey:@"opacity"] objCType], @encode(float)) == 0);
    CHECK(strcmp([[layer valueForKey:@"zPosition"] objCType], @encode(double)) == 0);
    CHECK(isinf([layer duration]));
    CHECK([CAAnimation defaultValueForKey:@"duration"] == nil);
    CHECK([CABasicAnimation defaultValueForKey:@"additive"] == nil);
    CHECK([[[CABasicAnimation animation] valueForKey:@"additive"]
        isEqual:[NSNumber numberWithBool:NO]]);
    CHECK([CAMediaTimingFunction functionWithName:kCAMediaTimingFunctionEaseIn] ==
          [CAMediaTimingFunction functionWithName:kCAMediaTimingFunctionEaseIn]);

    /* The frame of a layer that is turned about its corner puts the corner there. */
    layer = [CALayer layer];
    [layer setAnchorPoint:point(0, 0)];
    [layer setTransform:CATransform3DMakeRotation(M_PI / 2, 0, 0, 1)];
    [layer setFrame:rect(0, 0, 30, 80)];
    CHECK(same_rect([layer bounds], rect(0, 0, 80, 30)) &&
          same_point([layer position], point(0, 0)));
    CHECK(same_rect([layer frame], rect(-30, 0, 30, 80)));
}

static void check_tree(void)
{
    CALayer *root = [CALayer layer];
    CALayer *a = [CALayer layer];
    CALayer *b = [CALayer layer];
    CALayer *c = [CALayer layer];
    NSArray *order;

    [root setFrame:rect(0, 0, 100, 100)];
    [a setFrame:rect(10, 10, 50, 50)];
    [b setFrame:rect(30, 30, 50, 50)];
    [root addSublayer:a];
    [root addSublayer:b];
    [root insertSublayer:c below:b];
    order = [NSArray arrayWithObjects:a, c, b, nil];
    CHECK([[root sublayers] isEqual:order]);
    CHECK([c superlayer] == root);

    /* The bounds are empty, so c is not hit; b is above a. */
    CHECK([root hitTest:point(40, 40)] == b);
    CHECK([root hitTest:point(15, 15)] == a);
    CHECK([root hitTest:point(95, 5)] == root);
    CHECK([root hitTest:point(200, 5)] == nil);
    [a setZPosition:1];
    CHECK([root hitTest:point(40, 40)] == a);
    CHECK(same_point([a convertPoint:point(25, 25) toLayer:b], point(5, 5)));

    /* What lies outside is hit as well, unless the layer around it cuts it off; clear layers
       are not. */
    [c setFrame:rect(0, 0, 10, 10)];
    [b addSublayer:c];
    [c setPosition:point(65, 0)];
    CHECK([root hitTest:point(95, 30)] == c);
    [b setMasksToBounds:YES];
    CHECK([root hitTest:point(95, 30)] == root);
    [b setMasksToBounds:NO];
    [c setOpacity:0];
    CHECK([root hitTest:point(95, 30)] == root);
    [c setOpacity:1];

    [c removeFromSuperlayer];
    CHECK([c superlayer] == nil && [[root sublayers] count] == 2);
    CHECK([b sublayers] == nil);
    [root setMask:c];
    CHECK([root mask] == c && [c superlayer] == root && [[root sublayers] count] == 2);
    [root setSublayers:nil];
    CHECK([a superlayer] == nil && [root sublayers] == nil);
}

static void check_transactions(void)
{
    ProbeDelegate *delegate = [[[ProbeDelegate alloc] init] autorelease];
    CALayer *layer = [CALayer layer];
    CABasicAnimation *automatic;
    __block BOOL completed = NO;
    BOOL refused = NO;

    [layer setDelegate:delegate];
    [CATransaction begin];
    CHECK(near([CATransaction animationDuration], 0.25));
    [CATransaction setAnimationDuration:2];
    [CATransaction setValue:@"a" forKey:@"mine"];
    [CATransaction begin];
    CHECK(near([CATransaction animationDuration], 2));
    CHECK([[CATransaction valueForKey:@"mine"] isEqual:@"a"]);
    [CATransaction commit];
    [layer setPosition:point(30, 0)];
    [layer setOpacity:0.5f];
    [CATransaction commit];
    CHECK(delegate->asked == 2 && delegate->ran == 1);
    CHECK([layer animationKeys] == nil);

    /* Without actions nothing is asked; with them a change brings an animation. */
    [CATransaction begin];
    [CATransaction setDisableActions:YES];
    [layer setPosition:point(40, 0)];
    [CATransaction commit];
    CHECK(delegate->asked == 2 && near([layer position].x, 40));
    [layer setDelegate:nil];

    /* A layer that nothing shows changes at once and has no presentation layer. */
    [layer setPosition:point(45, 0)];
    [CATransaction flush];
    CHECK([layer animationKeys] == nil && [layer presentationLayer] == nil);
    [layer setHosted:YES];
    CHECK([layer presentationLayer] == nil);
    [CATransaction flush];
    CHECK([layer presentationLayer] != nil);
    CHECK([layer presentationLayer] == [layer presentationLayer]);
    CHECK([layer actionForKey:@"backgroundColor"] == nil && [layer actionForKey:@"name"] == nil);
    CHECK([(id)[layer actionForKey:@"hidden"] isKindOfClass:[CATransition class]]);
    automatic = (CABasicAnimation *)[layer actionForKey:@"position"];
    CHECK([automatic isKindOfClass:[CABasicAnimation class]] && near([automatic duration], 0));
    CHECK([[automatic fillMode] isEqualToString:kCAFillModeBackwards]);
    CHECK([automatic fromValue] != nil && [automatic toValue] == nil);
    [CATransaction begin];
    [CATransaction setAnimationDuration:3];
    [layer setPosition:point(50, 0)];
    [CATransaction commit];
    CHECK([[layer animationKeys] isEqual:[NSArray arrayWithObject:@"position"]]);
    CHECK(near([[layer animationForKey:@"position"] duration], 3));
    CHECK([(CALayer *)[layer presentationLayer] position].x < 50);

    /* The layer's animation stays as it was added. */
    @try {
        [[layer animationForKey:@"position"] setDuration:9];
    }
    @catch (NSException *exception) {
        refused = [[exception name] isEqualToString:@"CAAnimationImmutable"];
    }
    CHECK(refused && near([[layer animationForKey:@"position"] duration], 3));
    [layer removeAllAnimations];
    CHECK([layer animationKeys] == nil);
    [layer setHosted:NO];
    [CATransaction flush];
    CHECK([layer presentationLayer] == nil);

    [CATransaction begin];
    [CATransaction setCompletionBlock:^{
      completed = YES;
    }];
    [CATransaction commit];
    CHECK(wait_for(&completed));
}

static void check_animations(void)
{
    ProbeDelegate *delegate = [[[ProbeDelegate alloc] init] autorelease];
    CALayer *layer = [CALayer layer];
    CALayer *shown;
    CABasicAnimation *fade = [CABasicAnimation animationWithKeyPath:@"opacity"];
    CAKeyframeAnimation *frames = [CAKeyframeAnimation animationWithKeyPath:@"position.x"];

    /* A layer whose time stands still at 1, and animations that began at 0. */
    [layer setHosted:YES];
    [layer setSpeed:0];
    [layer setTimeOffset:1];
    [fade setFromValue:[NSNumber numberWithDouble:0]];
    [fade setToValue:[NSNumber numberWithDouble:1]];
    [fade setDuration:4];
    [fade setBeginTime:1e-12];
    [layer addAnimation:fade forKey:@"fade"];
    [frames setValues:[NSArray arrayWithObjects:[NSNumber numberWithDouble:0],
                                                [NSNumber numberWithDouble:10],
                                                [NSNumber numberWithDouble:50], nil]];
    [frames setDuration:1.6];
    [frames setBeginTime:1e-12];
    [layer addAnimation:frames forKey:@"frames"];
    [CATransaction flush];
    shown = [layer presentationLayer];
    CHECK(shown != nil && shown != layer && [shown modelLayer] == layer);
    CHECK(fabs([shown opacity] - 0.25) < 1e-6);
    CHECK(fabs([shown position].x - 20) < 1e-6);
    CHECK(near([layer opacity], 1) && near([layer position].x, 0));
    CHECK([layer animationForKey:@"fade"] != fade);

    layer = [CALayer layer];
    fade = [CABasicAnimation animationWithKeyPath:@"opacity"];
    [fade setFromValue:[NSNumber numberWithDouble:0]];
    [fade setDuration:0.1];
    [fade setDelegate:delegate];
    [layer addAnimation:fade forKey:@"fade"];
    CHECK(wait_for(&delegate->stopped));
    CHECK(delegate->started && delegate->finished);
    CHECK([layer animationKeys] == nil);
}

static void check_layout(void)
{
    ProbeLayer *layer = [ProbeLayer layer];
    CALayer *below = [CALayer layer];

    [layer setBounds:rect(0, 0, 100, 100)];
    [below setFrame:rect(10, 10, 80, 20)];
    [below setAutoresizingMask:kCALayerWidthSizable];
    [layer addSublayer:below];
    [layer setBounds:rect(0, 0, 150, 100)];
    CHECK(same_rect([below frame], rect(10, 10, 130, 20)));

    [CATransaction flush];
    [layer setLaidOut:0];
    [layer setDisplayed:0];
    [layer setNeedsLayout];
    [layer setNeedsLayout];
    CHECK([layer needsLayout]);
    [layer layoutIfNeeded];
    CHECK([layer laidOut] == 1 && ![layer needsLayout]);

    /* An accessor made for @dynamic, and a key that asks for display. */
    [layer setLevel:3];
    CHECK(near([layer level], 3) && near([[layer valueForKey:@"level"] doubleValue], 3));
    CHECK([layer needsDisplay]);
    [CATransaction flush];
    CHECK([layer displayed] == 1 && ![layer needsDisplay]);

    /* The run loop commits what no transaction was begun for. */
    [layer setNeedsLayout];
    CFRunLoopRunInMode(kCFRunLoopDefaultMode, 0.01, false);
    CHECK([layer laidOut] == 2);
}

static void check_refusals(void)
{
    CALayer *layer = [CALayer layer];
    BOOL raised = NO;

    @try {
        [layer setPosition:point(NAN, 0)];
    }
    @catch (NSException *exception) {
        raised = [[exception name] isEqualToString:@"CALayerInvalid"];
    }
    CHECK(raised && near([layer position].x, 0));
    raised = NO;
    @try {
        [layer addSublayer:layer];
    }
    @catch (NSException *exception) {
        raised = YES;
    }
    CHECK(raised && [layer sublayers] == nil);
}

static void *other_thread(void *layer)
{
    NSAutoreleasePool *pool = [[NSAutoreleasePool alloc] init];

    [(ProbeLayer *)layer setNeedsLayout];
    [pool drain];
    return NULL;
}

/* A thread that has no run loop commits as it ends. */
static void check_thread(void)
{
    ProbeLayer *layer = [ProbeLayer layer];
    pthread_t thread;

    [CATransaction flush];
    [layer setLaidOut:0];
    CHECK(pthread_create(&thread, NULL, other_thread, layer) == 0);
    CHECK(pthread_join(thread, NULL) == 0);
    CHECK([layer laidOut] == 1);
}

static void *touch_a_layer(void *done)
{
    NSAutoreleasePool *pool = [[NSAutoreleasePool alloc] init];

    [[CALayer layer] setPosition:point(1, 1)];
    dispatch_semaphore_signal(done);
    [pool drain];
    dispatch_release(done);
    return NULL;
}

/* Whether another thread can change a layer now. */
static BOOL others_go_on(void)
{
    dispatch_semaphore_t done = dispatch_semaphore_create(0);
    pthread_t thread;
    BOOL went_on;

    dispatch_retain(done);
    if (pthread_create(&thread, NULL, touch_a_layer, done) != 0)
        return NO;
    pthread_detach(thread);
    went_on = dispatch_semaphore_wait(done, dispatch_time(DISPATCH_TIME_NOW, NSEC_PER_SEC)) == 0;
    dispatch_release(done);
    return went_on;
}

static int calls_made, calls_waited_for;

/* A layer whose calls wait for another thread, or end in an exception. */
@interface BusyLayer : ProbeLayer {
  @public
    BOOL throws;
}
@end

@implementation BusyLayer

- (void)call
{
    calls_made++;
    if (throws) {
        throws = NO;
        [CATransaction begin];
        [NSException raise:@"Probe" format:@"from a layer"];
    }
    calls_waited_for += others_go_on();
}

- (id)initWithLayer:(id)layer
{
    self = [super initWithLayer:layer];
    [self call];
    return self;
}

- (void)layoutSublayers
{
    [self call];
}

- (void)display
{
    [self call];
}

@end

/* The program's code may wait for a thread that uses layers too. */
static void check_waiting(void)
{
    BusyLayer *layer = [BusyLayer layer];
    CALayer *below = [CALayer layer];

    [CATransaction flush];
    calls_made = calls_waited_for = 0;
    [layer setNeedsLayout];
    [layer setNeedsDisplay];
    [CATransaction flush];
    CHECK(calls_made == 2 && calls_waited_for == 2);
    [layer setNeedsLayout];
    [layer layoutIfNeeded];
    CHECK(calls_made == 3 && calls_waited_for == 3);
    [layer addSublayer:below];
    [layer setHosted:YES];
    [CATransaction flush];
    calls_made = calls_waited_for = 0;
    CHECK([[[below presentationLayer] superlayer] modelLayer] == layer);
    CHECK(calls_made == 1 && calls_waited_for == 1);
    [layer setHosted:NO];
}

static int ends_seen, ends_waited_for;

@interface LastOwner : NSObject {
  @public
    CALayer *layer;
}
@end

@implementation LastOwner

- (void)dealloc
{
    ends_seen++;
    ends_waited_for += others_go_on();
    [layer release];
    [super dealloc];
}

@end

/* A layer that goes away with what its animation keeps. */
static void check_last_owner(void)
{
    CFAbsoluteTime const end = CFAbsoluteTimeGetCurrent() + 5;
    int const before = live;

    @autoreleasepool {
        LastOwner *owner = [[LastOwner alloc] init];
        CABasicAnimation *fade = [CABasicAnimation animationWithKeyPath:@"opacity"];

        owner->layer = [[ProbeLayer alloc] init];
        [fade setDuration:0.05];
        [fade setValue:owner forKey:@"owner"];
        [owner->layer addAnimation:fade forKey:@"fade"];
        [CATransaction flush];
        [owner release];
    }
    CHECK(live == before + 1 && ends_seen == 0);
    while (ends_seen == 0 && CFAbsoluteTimeGetCurrent() < end)
        CFRunLoopRunInMode(kCFRunLoopDefaultMode, 0.05, true);
    CHECK(ends_seen == 1 && ends_waited_for == 1);
    CHECK(live == before);
}

static volatile BOOL leaving;
static int calls_too_late;

@interface LeavingLayer : CALayer
@end

@implementation LeavingLayer

- (void)dealloc
{
    leaving = YES;
    [super dealloc];
}

- (void)layoutSublayers
{
    calls_too_late += leaving;
}

- (void)display
{
    calls_too_late += leaving;
}

@end

static void *release_it(void *layer)
{
    [(CALayer *)layer release];
    return NULL;
}

/* A layer whose last owner lets it go on one thread while another commits. */
static void check_leaving(void)
{
    LeavingLayer *layer = [[LeavingLayer alloc] init];
    CALayer *below = [CALayer layer];
    CALayer *above;
    pthread_t thread;

    [layer addSublayer:below];
    [layer setNeedsLayout];
    [layer setNeedsDisplay];
    [below setNeedsLayout];
    [CATransaction lock];
    CHECK(pthread_create(&thread, NULL, release_it, layer) == 0);
    while (!leaving)
        usleep(1000);
    usleep(20000);
    above = [below superlayer];
    CHECK(above == nil);
    [below layoutIfNeeded];
    [CATransaction flush];
    [CATransaction unlock];
    CHECK(pthread_join(thread, NULL) == 0);
    CHECK(calls_too_late == 0);
    CHECK([below superlayer] == nil && ![below needsLayout]);
}

/* An exception from layout goes to whoever asked for it, and the next commit works. */
static void check_exceptions(void)
{
    BusyLayer *layer = [BusyLayer layer];
    ProbeLayer *other = [ProbeLayer layer];

    for (int way = 0; way < 4; way++) {
        BOOL caught = NO;

        [CATransaction flush];
        [other setLaidOut:0];
        calls_made = calls_waited_for = 0;
        layer->throws = YES;
        @try {
            if (way == 0)
                [CATransaction begin];
            [layer setNeedsLayout];
            [other setNeedsLayout];
            if (way == 0)
                [CATransaction commit];
            else if (way == 1)
                [CATransaction flush];
            else if (way == 2)
                [layer layoutIfNeeded];
            else
                CFRunLoopRunInMode(kCFRunLoopDefaultMode, 0.01, false);
        }
        @catch (NSException *exception) {
            caught = [[exception name] isEqualToString:@"Probe"];
        }
        /* Its own begin is open still when no commit was under way. */
        if (way == 2)
            [CATransaction commit];
        CHECK(caught && calls_made == 1);
        CHECK(others_go_on());
        CFRunLoopRunInMode(kCFRunLoopDefaultMode, 0.01, false);
        CHECK([other laidOut] == 1);
        [layer setNeedsLayout];
        [CATransaction flush];
        CHECK(calls_made == 2 && calls_waited_for == 1);
        /* And so does the one that the run loop makes by itself. */
        [layer setNeedsLayout];
        CFRunLoopRunInMode(kCFRunLoopDefaultMode, 0.01, false);
        CHECK(calls_made == 3 && calls_waited_for == 2);
    }
}

int main(void)
{
    void (*const parts[])(void) = {check_values,     check_tree,      check_transactions,
                                   check_animations, check_layout,    check_refusals,
                                   check_thread,     check_waiting,   check_last_owner,
                                   check_leaving,    check_exceptions};

    for (size_t i = 0; i < sizeof(parts) / sizeof(parts[0]); i++) {
        NSAutoreleasePool *pool = [[NSAutoreleasePool alloc] init];

        parts[i]();
        [CATransaction flush];
        [pool drain];
    }
    /* No cycle keeps a layer, and no animation or transaction. */
    CHECK(live == 0);
    return finish("quartzcore");
}
