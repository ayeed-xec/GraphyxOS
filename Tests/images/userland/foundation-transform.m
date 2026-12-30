/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#include "foundation.h"

#include <float.h>
#include <math.h>

@interface PlainTransform : NSAffineTransform
@end
@implementation PlainTransform
@end

@interface FixedTransform : NSAffineTransform
@end
@implementation FixedTransform
- (NSAffineTransformStruct)transformStruct
{
    return (NSAffineTransformStruct){2, 0, 0, 2, 5, 5};
}
@end

static int sets, scales;

@interface WatchedTransform : NSAffineTransform
@end
@implementation WatchedTransform
- (void)setTransformStruct:(NSAffineTransformStruct)transformStruct
{
    sets++;
    [super setTransformStruct:transformStruct];
}
- (void)scaleXBy:(CGFloat)scaleX yBy:(CGFloat)scaleY
{
    scales++;
    [super scaleXBy:scaleX yBy:scaleY];
}
@end

static NSAffineTransformStruct const ordinary = {2, 3, 5, 7, 11, 13};

static NSAffineTransform *with(NSAffineTransformStruct numbers)
{
    NSAffineTransform *const transform = [NSAffineTransform transform];

    [transform setTransformStruct:numbers];
    return transform;
}

static BOOL is(NSAffineTransform *transform, CGFloat m11, CGFloat m12, CGFloat m21, CGFloat m22,
               CGFloat tX, CGFloat tY)
{
    NSAffineTransformStruct const got = [transform transformStruct];

    return got.m11 == m11 && got.m12 == m12 && got.m21 == m21 && got.m22 == m22 && got.tX == tX &&
           got.tY == tY;
}

static BOOL near(CGFloat left, CGFloat right)
{
    return fabs(left - right) <= 4 * DBL_EPSILON * (1 + fabs(right));
}

static void making(void)
{
    NSAffineTransform *const source = with(ordinary);
    NSAffineTransform *const made =
        [[[NSAffineTransform alloc] initWithTransform:source] autorelease];
    NSAffineTransform *const copy = [[source copy] autorelease];
    NSAffineTransform *const empty =
        [[[NSAffineTransform alloc] initWithTransform:(NSAffineTransform *)nil] autorelease];

    CHECK(is([NSAffineTransform transform], 1, 0, 0, 1, 0, 0));
    CHECK(is([[[NSAffineTransform alloc] init] autorelease], 1, 0, 0, 1, 0, 0));
    CHECK(strcmp(@encode(NSAffineTransformStruct), "{?=dddddd}") == 0);
    CHECK([source conformsToProtocol:@protocol(NSCopying)] && copy != source);
    [source scaleBy:2];
    CHECK(is(made, 2, 3, 5, 7, 11, 13) && is(copy, 2, 3, 5, 7, 11, 13));
    CHECK(is(empty, 0, 0, 0, 0, 0, 0));
}

static void changing(void)
{
    NSAffineTransform *transform = with(ordinary);

    [transform translateXBy:10 yBy:20];
    CHECK(is(transform, 2, 3, 5, 7, 131, 183));
    transform = with(ordinary);
    [transform scaleXBy:2 yBy:3];
    CHECK(is(transform, 4, 6, 15, 21, 11, 13));
    transform = with(ordinary);
    [transform scaleBy:-1];
    CHECK(is(transform, -2, -3, -5, -7, 11, 13));

    transform = [NSAffineTransform transform];
    [transform rotateByDegrees:90];
    CHECK([transform transformStruct].m11 == cos(M_PI_2));
    CHECK([transform transformStruct].m12 == 1 && [transform transformStruct].m21 == -1);
    transform = [NSAffineTransform transform];
    [transform rotateByRadians:0.5];
    CHECK([transform transformStruct].m11 == cos(0.5) &&
          [transform transformStruct].m12 == sin(0.5));
    CHECK([transform transformStruct].m21 == -sin(0.5));
    transform = with(ordinary);
    [transform rotateByRadians:0];
    CHECK(is(transform, 2, 3, 5, 7, 11, 13));

    transform = with(ordinary);
    [transform appendTransform:with((NSAffineTransformStruct){1, 2, 3, 4, 5, 6})];
    CHECK(is(transform, 11, 16, 26, 38, 55, 80));
    transform = with(ordinary);
    [transform prependTransform:with((NSAffineTransformStruct){1, 2, 3, 4, 5, 6})];
    CHECK(is(transform, 12, 17, 26, 37, 51, 70));
    transform = with(ordinary);
    [transform appendTransform:transform];
    CHECK(is(transform, 19, 27, 45, 64, 98, 137));
    transform = with(ordinary);
    [transform appendTransform:(NSAffineTransform *)nil];
    CHECK(is(transform, 0, 0, 0, 0, 0, 0));
    transform = with(ordinary);
    [transform prependTransform:(NSAffineTransform *)nil];
    CHECK(is(transform, 0, 0, 0, 0, 11, 13));
}

static void products(void)
{
    CGFloat const tiny = 0x1p-28;
    NSAffineTransform *const transform =
        with((NSAffineTransformStruct){1 + tiny, 0, -(1 + 2 * tiny), 0, 0, 0});
    CGFloat const exact = [transform transformPoint:NSMakePoint(1 + tiny, 1)].x;

#if defined(__aarch64__)
    CHECK(exact == tiny * tiny);
#else
    CHECK(exact == 0);
#endif
}

static void inverting(void)
{
    NSAffineTransform *transform = with(ordinary);
    NSAffineTransformStruct numbers;

    [transform invert];
    CHECK(is(transform, -7, 3, 5, -2, 12, -7));
    transform = [NSAffineTransform transform];
    [transform invert];
    numbers = [transform transformStruct];
    CHECK(is(transform, 1, 0, 0, 1, 0, 0) && signbit(numbers.m12) && signbit(numbers.m21));

    transform = with((NSAffineTransformStruct){1, 0, 0, nextafter(DBL_EPSILON, 1), 0, 0});
    [transform invert];
    CHECK([transform transformStruct].m11 == 1);
    for (int i = 0; i < 3; i++) {
        CGFloat const flat[] = {0, DBL_EPSILON, -DBL_EPSILON};
        NSAffineTransform *const singular = with((NSAffineTransformStruct){1, 0, 0, flat[i], 4, 5});
        BOOL raised = NO;

        @try {
            [singular invert];
        }
        @catch (NSException *exception) {
            raised =
                [[exception name] isEqualToString:NSGenericException] &&
                [[exception reason] isEqualToString:@"NSAffineTransform: Transform has no inverse"];
        }
        CHECK(raised && is(singular, 1, 0, 0, flat[i], 4, 5));
    }
    transform = with((NSAffineTransformStruct){NAN, 0, 0, 1, 0, 0});
    [transform invert];
    CHECK(isnan([transform transformStruct].m11));

    transform = with((NSAffineTransformStruct){0.3, -1.7, 2.9, 0.1, 1e3, -7});
    numbers = [transform transformStruct];
    {
        NSAffineTransform *const back = [[transform copy] autorelease];
        NSPoint const there = [transform transformPoint:NSMakePoint(3, 4)];
        NSPoint home;

        [back invert];
        home = [back transformPoint:there];
        CHECK(near(home.x, 3) || fabs(home.x - 3) < 1e-12);
        CHECK(near(home.y, 4) || fabs(home.y - 4) < 1e-12);
    }
}

static void applying(void)
{
    NSAffineTransform *const transform = with(ordinary);
    NSPoint const point = [transform transformPoint:NSMakePoint(1, 1)];
    NSSize const size = [transform transformSize:NSMakeSize(1, 1)];

    CHECK(point.x == 18 && point.y == 23);
    CHECK(size.width == 7 && size.height == 10);
    CHECK(isnan([transform transformPoint:NSMakePoint(NAN, 1)].x));
    CHECK(isinf([transform transformPoint:NSMakePoint(1e308, 1e308)].x));
}

static void comparing(void)
{
    NSAffineTransform *const one = with(ordinary), *const other = with(ordinary);
    NSAffineTransform *const broken = with((NSAffineTransformStruct){NAN, 0, 0, 1, 0, 0});
    NSAffineTransform *const huge = with((NSAffineTransformStruct){1, 0, 0, 1, 1e30, 0});
    NSAffineTransform *const below = with((NSAffineTransformStruct){1, 0, 0, 1, -1e30, 0});

    CHECK([one isEqual:other] && [one hash] == 41 && [other hash] == 41);
    CHECK([with((NSAffineTransformStruct){.5, .5, .5, .5, .5, .5}) hash] == 3);
    CHECK([huge hash] == NSUIntegerMax && [below hash] == 0 && [broken hash] == 0);
    CHECK([broken isEqual:broken] && ![broken isEqual:[[broken copy] autorelease]]);
    CHECK([with((NSAffineTransformStruct){1, -0.0, 0, 1, 0, 0})
        isEqual:[NSAffineTransform transform]]);
    CHECK(![one isEqual:nil] && ![one isEqual:@"x"] && ![one isEqual:huge]);
    CHECK([[one description] hasPrefix:@"<NSAffineTransform: 0x"]);
    CHECK([[one debugDescription] hasSuffix:@"> {m11:2 m12:3 m21:5 m22:7 tX:11 tY:13)\n"]);
}

static void subclasses(void)
{
    FixedTransform *const fixed = [[[FixedTransform alloc] init] autorelease];
    NSAffineTransform *transform = [NSAffineTransform transform];

    CHECK(object_getClass([PlainTransform transform]) == [PlainTransform class]);
    CHECK(object_getClass([[[PlainTransform transform] copy] autorelease]) ==
          [PlainTransform class]);
    CHECK([[PlainTransform transform] isEqual:transform]);
    [transform appendTransform:fixed];
    CHECK(is(transform, 2, 0, 0, 2, 5, 5));
    CHECK([transform isEqual:fixed]);
    CHECK([fixed transformPoint:NSMakePoint(1, 1)].x == 1);
}

static void messages(void)
{
    NSAffineTransform *const watched = [WatchedTransform transform];

    CHECK(sets == 0);
    [watched scaleBy:2];
    [watched rotateByDegrees:90];
    [watched translateXBy:1 yBy:1];
    CHECK(sets == 0 && scales == 0);
    [watched appendTransform:watched];
    CHECK(sets == 1);
    [watched prependTransform:watched];
    CHECK(sets == 2);
    [watched invert];
    CHECK(sets == 3);
    [[watched copy] release];
    CHECK(sets == 4);
}

struct tally transform_checks(void)
{
    NSAutoreleasePool *pool = [[NSAutoreleasePool alloc] init];

    making();
    changing();
    products();
    inverting();
    applying();
    comparing();
    subclasses();
    messages();
    [pool drain];
    return (struct tally){checks, failures};
}
