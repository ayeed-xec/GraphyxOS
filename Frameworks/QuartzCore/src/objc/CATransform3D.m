/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#include "QuartzCorePrivate.h"

const CATransform3D CATransform3DIdentity = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};

_Static_assert(sizeof(CATransform3D) == sizeof(struct ca_transform), "the same sixteen numbers");

static struct ca_transform in(CATransform3D t)
{
    struct ca_transform r;
    memcpy(&r, &t, sizeof(r));
    return r;
}

static CATransform3D out(struct ca_transform t)
{
    CATransform3D r;
    memcpy(&r, &t, sizeof(r));
    return r;
}

static CATransform3D before(struct ca_transform first, CATransform3D t)
{
    struct ca_transform second = in(t);
    return out(ca_transform_concat(&first, &second));
}

bool CATransform3DIsIdentity(CATransform3D t)
{
    struct ca_transform r = in(t);
    return ca_transform_is_identity(&r);
}

bool CATransform3DEqualToTransform(CATransform3D a, CATransform3D b)
{
    struct ca_transform x = in(a);
    struct ca_transform y = in(b);
    return ca_transform_equal(&x, &y);
}

CATransform3D CATransform3DMakeTranslation(CGFloat tx, CGFloat ty, CGFloat tz)
{
    return out(ca_transform_translation(tx, ty, tz));
}

CATransform3D CATransform3DMakeScale(CGFloat sx, CGFloat sy, CGFloat sz)
{
    return out(ca_transform_scaling(sx, sy, sz));
}

CATransform3D CATransform3DMakeRotation(CGFloat angle, CGFloat x, CGFloat y, CGFloat z)
{
    return out(ca_transform_rotation(angle, x, y, z));
}

CATransform3D CATransform3DTranslate(CATransform3D t, CGFloat tx, CGFloat ty, CGFloat tz)
{
    return before(ca_transform_translation(tx, ty, tz), t);
}

CATransform3D CATransform3DScale(CATransform3D t, CGFloat sx, CGFloat sy, CGFloat sz)
{
    return before(ca_transform_scaling(sx, sy, sz), t);
}

CATransform3D CATransform3DRotate(CATransform3D t, CGFloat angle, CGFloat x, CGFloat y, CGFloat z)
{
    return before(ca_transform_rotation(angle, x, y, z), t);
}

CATransform3D CATransform3DConcat(CATransform3D a, CATransform3D b)
{
    return before(in(a), b);
}

CATransform3D CATransform3DInvert(CATransform3D t)
{
    struct ca_transform r = in(t);
    struct ca_transform back;
    ca_transform_invert(&r, &back);
    return out(back);
}

bool CATransform3DIsAffine(CATransform3D t)
{
    struct ca_transform r = in(t);
    return ca_transform_is_affine(&r);
}

@implementation NSValue (CATransform3DAdditions)

+ (NSValue *)valueWithCATransform3D:(CATransform3D)t
{
    return [NSValue valueWithBytes:&t objCType:@encode(CATransform3D)];
}

- (CATransform3D)CATransform3DValue
{
    CATransform3D t;
    [self getValue:&t size:sizeof(t)];
    return t;
}

@end
