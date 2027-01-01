// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// Affine transforms. A point is a row vector: x' = a x + c y + tx, y' = b x + d y + ty. Claims 27
// to 32 of Docs/spec/CoreGraphics.md.

#include <CoreGraphics/CGAffineTransform.h>
#include <math.h>

#include "objects.h"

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
    t.tx = t.a * tx + t.c * ty + t.tx;
    t.ty = t.b * tx + t.d * ty + t.ty;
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
    struct affine first = affine_from(t1), second = affine_from(t2);

    return transform_from(affine_concat(&first, &second));
}

bool affine_invert(struct affine m, struct affine *inverse)
{
    double determinant = m.a * m.d - m.b * m.c;
    struct affine r;

    if (determinant == 0 || !isfinite(determinant))
        return false;
    r.a = m.d / determinant;
    r.b = -m.b / determinant;
    r.c = -m.c / determinant;
    r.d = m.a / determinant;
    r.tx = (m.c * m.ty - m.d * m.tx) / determinant;
    r.ty = (m.b * m.tx - m.a * m.ty) / determinant;
    if (!isfinite(r.a) || !isfinite(r.b) || !isfinite(r.c) || !isfinite(r.d) || !isfinite(r.tx) ||
        !isfinite(r.ty))
        return false;
    *inverse = r;
    return true;
}

CGAffineTransform CGAffineTransformInvert(CGAffineTransform t)
{
    struct affine inverse;

    return affine_invert(affine_from(t), &inverse) ? transform_from(inverse) : t;
}

CGPoint CGPointApplyAffineTransform(CGPoint point, CGAffineTransform t)
{
    return CGPointMake(t.a * point.x + t.c * point.y + t.tx, t.b * point.x + t.d * point.y + t.ty);
}

CGSize CGSizeApplyAffineTransform(CGSize size, CGAffineTransform t)
{
    return CGSizeMake(t.a * size.width + t.c * size.height, t.b * size.width + t.d * size.height);
}

CGRect CGRectApplyAffineTransform(CGRect rect, CGAffineTransform t)
{
    CGPoint corners[4];
    CGFloat x0, y0, x1, y1;

    rect = CGRectStandardize(rect);
    if (CGRectIsNull(rect) || CGRectIsInfinite(rect) || CGAffineTransformIsIdentity(t))
        return rect;
    x0 = rect.origin.x;
    y0 = rect.origin.y;
    x1 = x0 + rect.size.width;
    y1 = y0 + rect.size.height;
    corners[0] = CGPointApplyAffineTransform(CGPointMake(x0, y0), t);
    corners[1] = CGPointApplyAffineTransform(CGPointMake(x1, y0), t);
    corners[2] = CGPointApplyAffineTransform(CGPointMake(x0, y1), t);
    corners[3] = CGPointApplyAffineTransform(CGPointMake(x1, y1), t);
    x0 = x1 = corners[0].x;
    y0 = y1 = corners[0].y;
    for (int i = 1; i < 4; i++) {
        x0 = fmin(x0, corners[i].x);
        x1 = fmax(x1, corners[i].x);
        y0 = fmin(y0, corners[i].y);
        y1 = fmax(y1, corners[i].y);
    }
    return CGRectMake(x0, y0, x1 - x0, y1 - y0);
}

// The components are applied to a point in the order scale, shear, rotation, translation, so
//   a = sx cos,  b = sx sin,  c = sy (shear cos - sin),  d = sy (shear sin + cos).
// A reflection shows as a negative height scale. Ours: pending-probe
// coregraphics/geometry:transform-decompose.
CGAffineTransformComponents CGAffineTransformDecompose(CGAffineTransform t)
{
    CGAffineTransformComponents parts = {.translation = {t.tx, t.ty}};
    CGFloat sine, cosine;

    parts.scale.width = hypot(t.a, t.b);
    if (parts.scale.width == 0) {
        parts.scale.height = hypot(t.c, t.d);
        parts.rotation = parts.scale.height == 0 ? 0 : atan2(-t.c, t.d);
        return parts;
    }
    parts.rotation = atan2(t.b, t.a);
    cosine = t.a / parts.scale.width;
    sine = t.b / parts.scale.width;
    parts.scale.height = t.d * cosine - t.c * sine;
    // With no height the shear is lost when the transform is made again.
    if (parts.scale.height != 0)
        parts.horizontalShear = (t.c * cosine + t.d * sine) / parts.scale.height;
    return parts;
}

CGAffineTransform CGAffineTransformMakeWithComponents(CGAffineTransformComponents components)
{
    CGFloat sine = sin(components.rotation), cosine = cos(components.rotation);
    CGFloat sx = components.scale.width, sy = components.scale.height;
    CGFloat shear = components.horizontalShear;

    return (CGAffineTransform){sx * cosine,
                               sx * sine,
                               sy * (shear * cosine - sine),
                               sy * (shear * sine + cosine),
                               components.translation.dx,
                               components.translation.dy};
}
