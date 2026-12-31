/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#include "FoundationPrivate.h"

#include <float.h>
#include <math.h>

#pragma clang fp contract(off)

static const NSAffineTransformStruct unit = {1, 0, 0, 1, 0, 0};

static CGFloat SumOfProducts(CGFloat a, CGFloat b, CGFloat c, CGFloat d)
{
#if defined(__aarch64__)
    return fma(a, b, c * d);
#else
    return a * b + c * d;
#endif
}

static NSAffineTransformStruct Join(NSAffineTransformStruct first, NSAffineTransformStruct second)
{
    NSAffineTransformStruct result;

    result.m11 = SumOfProducts(first.m11, second.m11, first.m12, second.m21);
    result.m12 = SumOfProducts(first.m11, second.m12, first.m12, second.m22);
    result.m21 = SumOfProducts(first.m21, second.m11, first.m22, second.m21);
    result.m22 = SumOfProducts(first.m21, second.m12, first.m22, second.m22);
    result.tX = SumOfProducts(first.tX, second.m11, first.tY, second.m21) + second.tX;
    result.tY = SumOfProducts(first.tX, second.m12, first.tY, second.m22) + second.tY;
    return result;
}

static NSAffineTransformStruct Rotated(NSAffineTransformStruct by, CGFloat angle)
{
    CGFloat const sine = sin(angle), cosine = cos(angle);

    return Join((NSAffineTransformStruct){cosine, sine, -sine, cosine, 0, 0}, by);
}

static NSAffineTransformStruct Scaled(NSAffineTransformStruct by, CGFloat x, CGFloat y)
{
    return (NSAffineTransformStruct){by.m11 * x, by.m12 * x, by.m21 * y, by.m22 * y, by.tX, by.tY};
}

static NSAffineTransformStruct StructOf(NSAffineTransform *transform)
{
    return transform != nil ? [transform transformStruct] : (NSAffineTransformStruct){0};
}

@implementation NSAffineTransform

+ (id)allocWithZone:(nullable NSZone *)zone
{
    (void)zone;
    return _NSCreateInstance(self, _cmd);
}

+ (NSAffineTransform *)transform
{
    NSAffineTransform *transform;

    if (self != [NSAffineTransform class])
        return [[[self alloc] init] autorelease];
    transform = _NSCreateInstance(self, _cmd);
    transform->_transformStruct = unit;
    return [transform autorelease];
}

- (instancetype)init
{
    self = [super init];
    if (self != nil)
        _transformStruct = unit;
    return self;
}

- (instancetype)initWithTransform:(NSAffineTransform *)transform
{
    self = [self init];
    if (self != nil)
        [self setTransformStruct:StructOf(transform)];
    return self;
}

- (NSAffineTransformStruct)transformStruct
{
    return _transformStruct;
}

- (void)setTransformStruct:(NSAffineTransformStruct)transformStruct
{
    _transformStruct = transformStruct;
}

- (void)translateXBy:(CGFloat)deltaX yBy:(CGFloat)deltaY
{
    _transformStruct.tX +=
        SumOfProducts(deltaX, _transformStruct.m11, deltaY, _transformStruct.m21);
    _transformStruct.tY +=
        SumOfProducts(deltaX, _transformStruct.m12, deltaY, _transformStruct.m22);
}

- (void)rotateByDegrees:(CGFloat)angle
{
    _transformStruct = Rotated(_transformStruct, angle * M_PI / 180);
}

- (void)rotateByRadians:(CGFloat)angle
{
    _transformStruct = Rotated(_transformStruct, angle);
}

- (void)scaleBy:(CGFloat)scale
{
    _transformStruct = Scaled(_transformStruct, scale, scale);
}

- (void)scaleXBy:(CGFloat)scaleX yBy:(CGFloat)scaleY
{
    _transformStruct = Scaled(_transformStruct, scaleX, scaleY);
}

- (void)invert
{
    NSAffineTransformStruct const old = _transformStruct;
    NSAffineTransformStruct inverse;
    CGFloat const determinant = SumOfProducts(old.m11, old.m22, -old.m12, old.m21);

    if (fabs(determinant) <= DBL_EPSILON)
        _NSRaise(NSGenericException, @"NSAffineTransform: Transform has no inverse");
    inverse.m11 = old.m22 / determinant;
    inverse.m12 = -old.m12 / determinant;
    inverse.m21 = -old.m21 / determinant;
    inverse.m22 = old.m11 / determinant;
    inverse.tX = SumOfProducts(old.m21, old.tY, -old.m22, old.tX) / determinant;
    inverse.tY = SumOfProducts(old.m12, old.tX, -old.m11, old.tY) / determinant;
    [self setTransformStruct:inverse];
}

- (void)appendTransform:(NSAffineTransform *)transform
{
    [self setTransformStruct:Join(_transformStruct, StructOf(transform))];
}

- (void)prependTransform:(NSAffineTransform *)transform
{
    [self setTransformStruct:Join(StructOf(transform), _transformStruct)];
}

- (NSPoint)transformPoint:(NSPoint)aPoint
{
    NSAffineTransformStruct const by = _transformStruct;

    return NSMakePoint(SumOfProducts(aPoint.x, by.m11, aPoint.y, by.m21) + by.tX,
                       SumOfProducts(aPoint.x, by.m12, aPoint.y, by.m22) + by.tY);
}

- (NSSize)transformSize:(NSSize)aSize
{
    NSAffineTransformStruct const by = _transformStruct;

    return NSMakeSize(SumOfProducts(aSize.width, by.m11, aSize.height, by.m21),
                      SumOfProducts(aSize.width, by.m12, aSize.height, by.m22));
}

- (BOOL)isEqual:(nullable id)object
{
    NSAffineTransformStruct mine, theirs;

    if (object == self)
        return YES;
    if (![object isKindOfClass:[NSAffineTransform class]])
        return NO;
    mine = _transformStruct;
    theirs = [(NSAffineTransform *)object transformStruct];
    return mine.m11 == theirs.m11 && mine.m12 == theirs.m12 && mine.m21 == theirs.m21 &&
           mine.m22 == theirs.m22 && mine.tX == theirs.tX && mine.tY == theirs.tY;
}

- (NSUInteger)hash
{
    NSAffineTransformStruct const by = _transformStruct;
    CGFloat const sum = by.m11 + by.m12 + by.m21 + by.m22 + by.tX + by.tY;

    if (!(sum > 0))
        return 0;
    return sum >= 0x1p64 ? NSUIntegerMax : (NSUInteger)sum;
}

- (NSString *)debugDescription
{
    NSAffineTransformStruct const by = _transformStruct;

    return [NSString stringWithFormat:@"%@ {m11:%g m12:%g m21:%g m22:%g tX:%g tY:%g)\n", self,
                                      by.m11, by.m12, by.m21, by.m22, by.tX, by.tY];
}

- (id)copyWithZone:(nullable NSZone *)zone
{
    return [[[self class] allocWithZone:zone] initWithTransform:self];
}

@end
