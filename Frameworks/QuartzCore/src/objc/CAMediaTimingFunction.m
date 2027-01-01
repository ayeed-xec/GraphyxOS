/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#include "QuartzCorePrivate.h"

@implementation CAMediaTimingFunction

+ (instancetype)functionWithName:(CAMediaTimingFunctionName)name
{
    struct ca_curve c;

    if ([name isEqualToString:kCAMediaTimingFunctionLinear])
        c = CA_CURVE_LINEAR;
    else if ([name isEqualToString:kCAMediaTimingFunctionEaseIn])
        c = CA_CURVE_EASE_IN;
    else if ([name isEqualToString:kCAMediaTimingFunctionEaseOut])
        c = CA_CURVE_EASE_OUT;
    else if ([name isEqualToString:kCAMediaTimingFunctionEaseInEaseOut])
        c = CA_CURVE_EASE_IN_OUT;
    else if ([name isEqualToString:kCAMediaTimingFunctionDefault])
        c = CA_CURVE_DEFAULT;
    else
        [NSException raise:NSInvalidArgumentException format:@"unknown timing function %@", name];
    return [[[self alloc] initWithControlPoints:c.x1:c.y1:c.x2:c.y2] autorelease];
}

+ (instancetype)functionWithControlPoints:(float)c1x:(float)c1y:(float)c2x:(float)c2y
{
    return [[[self alloc] initWithControlPoints:c1x:c1y:c2x:c2y] autorelease];
}

- (instancetype)initWithControlPoints:(float)c1x:(float)c1y:(float)c2x:(float)c2y
{
    self = [super init];
    if (self != nil) {
        _points[0] = c1x;
        _points[1] = c1y;
        _points[2] = c2x;
        _points[3] = c2y;
    }
    return self;
}

- (void)getControlPointAtIndex:(size_t)idx values:(float[2])ptr
{
    if (idx > 3)
        [NSException raise:NSRangeException format:@"a timing function has points 0 to 3"];
    ptr[0] = idx == 0 ? 0 : idx == 3 ? 1 : _points[2 * idx - 2];
    ptr[1] = idx == 0 ? 0 : idx == 3 ? 1 : _points[2 * idx - 1];
}

- (struct ca_curve)curve
{
    return (struct ca_curve){_points[0], _points[1], _points[2], _points[3]};
}

- (BOOL)isEqual:(id)other
{
    return self == other ||
           ([other isKindOfClass:[CAMediaTimingFunction class]] &&
            memcmp(_points, ((CAMediaTimingFunction *)other)->_points, sizeof(_points)) == 0);
}

- (NSUInteger)hash
{
    NSUInteger h = 0;
    for (int i = 0; i < 4; i++)
        h = h * 31 + (NSUInteger)(NSInteger)(_points[i] * 1000);
    return h;
}

- (NSString *)description
{
    return [NSString stringWithFormat:@"(%g, %g, %g, %g)", (double)_points[0], (double)_points[1],
                                      (double)_points[2], (double)_points[3]];
}

@end
