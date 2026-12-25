/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#include <CoreGraphics/CoreGraphics.h>

#include <System/surface.h>

CGPoint CGPointMake(CGFloat x, CGFloat y)
{
    CGPoint p = {x, y};
    return p;
}

CGSize CGSizeMake(CGFloat width, CGFloat height)
{
    CGSize s = {width, height};
    return s;
}

CGRect CGRectMake(CGFloat x, CGFloat y, CGFloat width, CGFloat height)
{
    CGRect r = {{x, y}, {width, height}};
    return r;
}

CGFloat CGRectGetMinX(CGRect r)
{
    return r.size.width < 0 ? r.origin.x + r.size.width : r.origin.x;
}
CGFloat CGRectGetMinY(CGRect r)
{
    return r.size.height < 0 ? r.origin.y + r.size.height : r.origin.y;
}
CGFloat CGRectGetMaxX(CGRect r)
{
    return r.size.width < 0 ? r.origin.x : r.origin.x + r.size.width;
}
CGFloat CGRectGetMaxY(CGRect r)
{
    return r.size.height < 0 ? r.origin.y : r.origin.y + r.size.height;
}
CGFloat CGRectGetWidth(CGRect r)
{
    return r.size.width < 0 ? -r.size.width : r.size.width;
}
CGFloat CGRectGetHeight(CGRect r)
{
    return r.size.height < 0 ? -r.size.height : r.size.height;
}
CGFloat CGRectGetMidX(CGRect r)
{
    return (CGRectGetMinX(r) + CGRectGetMaxX(r)) / 2;
}
CGFloat CGRectGetMidY(CGRect r)
{
    return (CGRectGetMinY(r) + CGRectGetMaxY(r)) / 2;
}

CGRect CGRectStandardize(CGRect r)
{
    if (r.size.width < 0) {
        r.origin.x += r.size.width;
        r.size.width = -r.size.width;
    }
    if (r.size.height < 0) {
        r.origin.y += r.size.height;
        r.size.height = -r.size.height;
    }
    return r;
}

CGRect CGRectIntersection(CGRect a, CGRect b)
{
    CGRect s = CGRectStandardize(a);
    CGRect t = CGRectStandardize(b);
    CGFloat minx = s.origin.x > t.origin.x ? s.origin.x : t.origin.x;
    CGFloat miny = s.origin.y > t.origin.y ? s.origin.y : t.origin.y;
    CGFloat maxx = CGRectGetMaxX(s) < CGRectGetMaxX(t) ? CGRectGetMaxX(s) : CGRectGetMaxX(t);
    CGFloat maxy = CGRectGetMaxY(s) < CGRectGetMaxY(t) ? CGRectGetMaxY(s) : CGRectGetMaxY(t);
    if (maxx <= minx || maxy <= miny)
        return CGRectMake(0, 0, 0, 0);
    return CGRectMake(minx, miny, maxx - minx, maxy - miny);
}

CGRect CGRectUnion(CGRect a, CGRect b)
{
    CGRect s = CGRectStandardize(a);
    CGRect t = CGRectStandardize(b);
    if (CGRectIsEmpty(s))
        return t;
    if (CGRectIsEmpty(t))
        return s;
    CGFloat minx = s.origin.x < t.origin.x ? s.origin.x : t.origin.x;
    CGFloat miny = s.origin.y < t.origin.y ? s.origin.y : t.origin.y;
    CGFloat maxx = CGRectGetMaxX(s) > CGRectGetMaxX(t) ? CGRectGetMaxX(s) : CGRectGetMaxX(t);
    CGFloat maxy = CGRectGetMaxY(s) > CGRectGetMaxY(t) ? CGRectGetMaxY(s) : CGRectGetMaxY(t);
    return CGRectMake(minx, miny, maxx - minx, maxy - miny);
}

CGRect CGRectInset(CGRect r, CGFloat dx, CGFloat dy)
{
    CGRect s = CGRectStandardize(r);
    s.origin.x += dx;
    s.origin.y += dy;
    s.size.width -= 2 * dx;
    s.size.height -= 2 * dy;
    if (s.size.width < 0)
        s.size.width = 0;
    if (s.size.height < 0)
        s.size.height = 0;
    return s;
}

CGRect CGRectOffset(CGRect r, CGFloat dx, CGFloat dy)
{
    r.origin.x += dx;
    r.origin.y += dy;
    return r;
}

bool CGRectContainsPoint(CGRect r, CGPoint p)
{
    CGRect s = CGRectStandardize(r);
    return p.x >= s.origin.x && p.x < CGRectGetMaxX(s) && p.y >= s.origin.y &&
           p.y < CGRectGetMaxY(s);
}

bool CGRectContainsRect(CGRect outer, CGRect inner)
{
    CGRect o = CGRectStandardize(outer);
    CGRect i = CGRectStandardize(inner);
    return i.origin.x >= o.origin.x && i.origin.y >= o.origin.y &&
           CGRectGetMaxX(i) <= CGRectGetMaxX(o) && CGRectGetMaxY(i) <= CGRectGetMaxY(o);
}

bool CGRectIntersectsRect(CGRect a, CGRect b)
{
    return !CGRectIsEmpty(CGRectIntersection(a, b));
}

bool CGRectIsEmpty(CGRect r)
{
    return r.size.width <= 0 || r.size.height <= 0;
}

bool CGRectEqualToRect(CGRect a, CGRect b)
{
    return a.origin.x == b.origin.x && a.origin.y == b.origin.y && a.size.width == b.size.width &&
           a.size.height == b.size.height;
}

bool CGPointEqualToPoint(CGPoint a, CGPoint b)
{
    return a.x == b.x && a.y == b.y;
}

bool CGSizeEqualToSize(CGSize a, CGSize b)
{
    return a.width == b.width && a.height == b.height;
}

CGRect CGRectIntegral(CGRect r)
{
    CGRect s = CGRectStandardize(r);
    CGFloat minx = (CGFloat)(long)s.origin.x;
    CGFloat miny = (CGFloat)(long)s.origin.y;
    CGFloat maxx = (CGFloat)(long)(CGRectGetMaxX(s) + 0.999999);
    CGFloat maxy = (CGFloat)(long)(CGRectGetMaxY(s) + 0.999999);
    return CGRectMake(minx, miny, maxx - minx, maxy - miny);
}

CGAffineTransform CGAffineTransformIdentity(void)
{
    CGAffineTransform t = {1, 0, 0, 1, 0, 0};
    return t;
}

CGAffineTransform CGAffineTransformMakeTranslation(CGFloat tx, CGFloat ty)
{
    CGAffineTransform t = {1, 0, 0, 1, tx, ty};
    return t;
}

CGAffineTransform CGAffineTransformMakeScale(CGFloat sx, CGFloat sy)
{
    CGAffineTransform t = {sx, 0, 0, sy, 0, 0};
    return t;
}

CGAffineTransform CGAffineTransformConcat(CGAffineTransform a, CGAffineTransform b)
{
    /* b is applied first: p' = a(b(p)). */
    CGAffineTransform t;
    t.a = a.a * b.a + a.c * b.b;
    t.b = a.b * b.a + a.d * b.b;
    t.c = a.a * b.c + a.c * b.d;
    t.d = a.b * b.c + a.d * b.d;
    t.tx = a.a * b.tx + a.c * b.ty + a.tx;
    t.ty = a.b * b.tx + a.d * b.ty + a.ty;
    return t;
}

CGPoint CGPointApplyAffineTransform(CGPoint p, CGAffineTransform t)
{
    CGPoint q;
    q.x = t.a * p.x + t.c * p.y + t.tx;
    q.y = t.b * p.x + t.d * p.y + t.ty;
    return q;
}
