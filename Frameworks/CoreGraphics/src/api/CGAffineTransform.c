// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// Affine transforms. A point is a row vector: x' = a x + c y + tx, y' = b x + d y + ty. Claims 27
// to 32 of Docs/spec/CoreGraphics.md. The order of the operations is the measured one
// (coregraphics/geometry:transform-*), so that the last bit is the same too.

#include <CoreGraphics/CGAffineTransform.h>
#include <math.h>

#include "objects.h"

// a b + c. arm64 multiplies and adds with one rounding, x86_64 with two, and the two kinds of Mac
// give different last bits for it. Only the public functions here follow the processor: what is
// drawn goes through affine.h and is the same on both. AFFINE_FUSED is for the host test.
static double multiply_add(double a, double b, double c)
{
#if defined(__aarch64__) || defined(AFFINE_FUSED)
    return fma(a, b, c);
#else
    return a * b + c;
#endif
}

const CGAffineTransform CGAffineTransformIdentity = {1, 0, 0, 1, 0, 0};

CGAffineTransform CGAffineTransformMake(CGFloat a, CGFloat b, CGFloat c, CGFloat d, CGFloat tx,
                                        CGFloat ty)
{
    return (CGAffineTransform){a, b, c, d, tx, ty};
}

CGAffineTransform CGAffineTransformMakeTranslation(CGFloat tx, CGFloat ty)
{
    return (CGAffineTransform){1, 0, 0, 1, tx, ty};
}

CGAffineTransform CGAffineTransformMakeScale(CGFloat sx, CGFloat sy)
{
    return (CGAffineTransform){sx, 0, 0, sy, 0, 0};
}

CGAffineTransform CGAffineTransformMakeRotation(CGFloat angle)
{
    CGFloat sine = sin(angle), cosine = cos(angle);

    return (CGAffineTransform){cosine, sine, -sine, cosine, 0, 0};
}

bool CGAffineTransformIsIdentity(CGAffineTransform t)
{
    return CGAffineTransformEqualToTransform(t, CGAffineTransformIdentity);
}

bool CGAffineTransformEqualToTransform(CGAffineTransform t1, CGAffineTransform t2)
{
    return t1.a == t2.a && t1.b == t2.b && t1.c == t2.c && t1.d == t2.d && t1.tx == t2.tx &&
           t1.ty == t2.ty;
}

CGAffineTransform CGAffineTransformTranslate(CGAffineTransform t, CGFloat tx, CGFloat ty)
{
    t.tx = multiply_add(t.c, ty, multiply_add(t.a, tx, t.tx));
    t.ty = multiply_add(t.d, ty, multiply_add(t.b, tx, t.ty));
    return t;
}

CGAffineTransform CGAffineTransformScale(CGAffineTransform t, CGFloat sx, CGFloat sy)
{
    return (CGAffineTransform){t.a * sx, t.b * sx, t.c * sy, t.d * sy, t.tx, t.ty};
}

CGAffineTransform CGAffineTransformRotate(CGAffineTransform t, CGFloat angle)
{
    return CGAffineTransformConcat(CGAffineTransformMakeRotation(angle), t);
}

CGAffineTransform CGAffineTransformConcat(CGAffineTransform t1, CGAffineTransform t2)
{
    return (CGAffineTransform){
        multiply_add(t1.a, t2.a, t1.b * t2.c),
        multiply_add(t1.a, t2.b, t1.b * t2.d),
        multiply_add(t1.c, t2.a, t1.d * t2.c),
        multiply_add(t1.c, t2.b, t1.d * t2.d),
        multiply_add(t1.tx, t2.a, t1.ty * t2.c) + t2.tx,
        multiply_add(t1.tx, t2.b, t1.ty * t2.d) + t2.ty,
    };
}

// For the engine, which needs an inverse that it can use: false unless every number is finite.
bool affine_invert(struct affine m, struct affine *inverse)
{
    double factor = 1 / (m.a * m.d - m.b * m.c);
    struct affine r = {m.d * factor, -m.b * factor, -m.c * factor, m.a * factor, 0, 0};

    r.tx = -m.tx * r.a - m.ty * r.c;
    r.ty = -m.tx * r.b - m.ty * r.d;
    if (!isfinite(factor) || !isfinite(r.a) || !isfinite(r.b) || !isfinite(r.c) || !isfinite(r.d) ||
        !isfinite(r.tx) || !isfinite(r.ty))
        return false;
    *inverse = r;
    return true;
}

// Only a determinant of exactly 0 gives the transform back; one so small that its inverse is
// infinite gives infinities.
CGAffineTransform CGAffineTransformInvert(CGAffineTransform t)
{
    CGFloat determinant = multiply_add(t.a, t.d, -(t.b * t.c));
    CGAffineTransform r = CGAffineTransformIdentity;
    CGFloat factor = 1 / determinant;

    if (determinant == 0)
        return t;
    r.a = t.d * factor;
    r.b = -t.b * factor;
    r.c = -t.c * factor;
    r.d = t.a * factor;
    r.tx = multiply_add(-t.ty, r.c, -t.tx * r.a);
    r.ty = multiply_add(-t.tx, r.b, -t.ty * r.d);
    return r;
}

CGPoint CGPointApplyAffineTransform(CGPoint point, CGAffineTransform t)
{
    return CGPointMake(multiply_add(t.a, point.x, t.c * point.y) + t.tx,
                       multiply_add(t.b, point.x, t.d * point.y) + t.ty);
}

CGSize CGSizeApplyAffineTransform(CGSize size, CGAffineTransform t)
{
    return CGSizeMake(multiply_add(t.a, size.width, t.c * size.height),
                      multiply_add(t.b, size.width, t.d * size.height));
}

// The first when either is not a number, unlike fmin and fmax.
static CGFloat least(CGFloat first, CGFloat second)
{
    return second < first ? second : first;
}

static CGFloat greatest(CGFloat first, CGFloat second)
{
    return second > first ? second : first;
}

CGRect CGRectApplyAffineTransform(CGRect rect, CGAffineTransform t)
{
    CGPoint corners[4];
    CGFloat x0, y0, x1, y1;

    if (CGRectIsNull(rect) || CGRectIsInfinite(rect))
        return rect;
    rect = CGRectStandardize(rect);
    x0 = rect.origin.x;
    y0 = rect.origin.y;
    x1 = x0 + rect.size.width;
    y1 = y0 + rect.size.height;
    corners[0] = CGPointApplyAffineTransform(CGPointMake(x0, y0), t);
    corners[1] = CGPointApplyAffineTransform(CGPointMake(x1, y0), t);
    corners[2] = CGPointApplyAffineTransform(CGPointMake(x0, y1), t);
    corners[3] = CGPointApplyAffineTransform(CGPointMake(x1, y1), t);
    // The pairs are the measured ones; they matter when a corner is not a number.
    x0 = least(least(corners[0].x, corners[1].x), least(corners[2].x, corners[3].x));
    y0 = least(least(corners[0].y, corners[1].y), least(corners[3].y, corners[2].y));
    x1 = greatest(greatest(corners[0].x, corners[1].x), greatest(corners[2].x, corners[3].x));
    y1 = greatest(greatest(corners[0].y, corners[1].y), greatest(corners[3].y, corners[2].y));
    return CGRectMake(x0, y0, x1 - x0, y1 - y0);
}

// The components are applied to a point in the order scale, shear, rotation, translation, so
//   a = sx cos,  b = sx sin,  c = sy (shear cos - sin),  d = sy (shear sin + cos).
// The rotation is the angle of (a, b). A reflection is a negative width and a rotation by half a
// turn more, never a negative height.
CGAffineTransformComponents CGAffineTransformDecompose(CGAffineTransform t)
{
    CGAffineTransformComponents parts = {.translation = {t.tx, t.ty}};
    CGFloat angle = atan2(t.b, t.a), sine = sin(angle), cosine = cos(angle);
    // By the larger of the two, which is never 0.
    CGFloat sx = fabs(sine) >= fabs(cosine) ? t.b / sine : t.a / cosine;
    CGFloat sy = multiply_add(t.d, cosine, -(t.c * sine));

    // With no height the shear is lost when the transform is made again.
    if (sy < 0 || sy > 0)
        parts.horizontalShear = multiply_add(t.c, cosine, t.d * sine) / sy;
    if (sy < 0) {
        sx = -sx;
        sy = -sy;
        angle = angle < 0 ? angle + M_PI : angle - M_PI;
    }
    parts.scale = CGSizeMake(sx, sy);
    parts.rotation = angle;
    return parts;
}

CGAffineTransform CGAffineTransformMakeWithComponents(CGAffineTransformComponents components)
{
    CGFloat sine = sin(components.rotation), cosine = cos(components.rotation);
    CGFloat sx = components.scale.width, sy = components.scale.height;
    CGFloat shear = sy * components.horizontalShear;

    return (CGAffineTransform){sx * cosine,
                               sx * sine,
                               multiply_add(shear, cosine, -(sy * sine)),
                               multiply_add(shear, sine, sy * cosine),
                               components.translation.dx,
                               components.translation.dy};
}
