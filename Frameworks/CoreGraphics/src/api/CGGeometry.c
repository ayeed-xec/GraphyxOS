// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// Points, sizes and rectangles. A rectangle may be given with a negative width or height; every
// function here works on the region it describes. Claims 17 to 26 of Docs/spec/CoreGraphics.md.

#include <CoreFoundation/CoreFoundation.h>
#include <CoreGraphics/CGGeometry.h>
#include <float.h>
#include <math.h>

const CGPoint CGPointZero = {0, 0};
const CGSize CGSizeZero = {0, 0};
const CGRect CGRectZero = {{0, 0}, {0, 0}};
// The documentation gives their meaning and not their fields: pending-probe
// coregraphics/types:constant.
const CGRect CGRectNull = {{INFINITY, INFINITY}, {0, 0}};
const CGRect CGRectInfinite = {{-DBL_MAX / 2, -DBL_MAX / 2}, {DBL_MAX, DBL_MAX}};

CGRect CGRectStandardize(CGRect rect)
{
    if (CGRectIsNull(rect))
        return CGRectNull;
    if (rect.size.width < 0) {
        rect.origin.x += rect.size.width;
        rect.size.width = -rect.size.width;
    }
    if (rect.size.height < 0) {
        rect.origin.y += rect.size.height;
        rect.size.height = -rect.size.height;
    }
    return rect;
}

CGFloat CGRectGetMinX(CGRect rect)
{
    return CGRectStandardize(rect).origin.x;
}

CGFloat CGRectGetMidX(CGRect rect)
{
    rect = CGRectStandardize(rect);
    return rect.origin.x + rect.size.width / 2;
}

CGFloat CGRectGetMaxX(CGRect rect)
{
    rect = CGRectStandardize(rect);
    return rect.origin.x + rect.size.width;
}

CGFloat CGRectGetMinY(CGRect rect)
{
    return CGRectStandardize(rect).origin.y;
}

CGFloat CGRectGetMidY(CGRect rect)
{
    rect = CGRectStandardize(rect);
    return rect.origin.y + rect.size.height / 2;
}

CGFloat CGRectGetMaxY(CGRect rect)
{
    rect = CGRectStandardize(rect);
    return rect.origin.y + rect.size.height;
}

CGFloat CGRectGetWidth(CGRect rect)
{
    return fabs(rect.size.width);
}

CGFloat CGRectGetHeight(CGRect rect)
{
    return fabs(rect.size.height);
}

bool CGPointEqualToPoint(CGPoint point1, CGPoint point2)
{
    return point1.x == point2.x && point1.y == point2.y;
}

bool CGSizeEqualToSize(CGSize size1, CGSize size2)
{
    return size1.width == size2.width && size1.height == size2.height;
}

bool CGRectEqualToRect(CGRect rect1, CGRect rect2)
{
    rect1 = CGRectStandardize(rect1);
    rect2 = CGRectStandardize(rect2);
    return CGPointEqualToPoint(rect1.origin, rect2.origin) &&
           CGSizeEqualToSize(rect1.size, rect2.size);
}

bool CGRectIsNull(CGRect rect)
{
    return rect.origin.x == INFINITY || rect.origin.y == INFINITY;
}

bool CGRectIsEmpty(CGRect rect)
{
    return CGRectIsNull(rect) || rect.size.width == 0 || rect.size.height == 0;
}

bool CGRectIsInfinite(CGRect rect)
{
    return CGPointEqualToPoint(rect.origin, CGRectInfinite.origin) &&
           CGSizeEqualToSize(rect.size, CGRectInfinite.size);
}

CGRect CGRectInset(CGRect rect, CGFloat dx, CGFloat dy)
{
    rect = CGRectStandardize(rect);
    if (CGRectIsNull(rect))
        return rect;
    rect.origin.x += dx;
    rect.origin.y += dy;
    rect.size.width -= 2 * dx;
    rect.size.height -= 2 * dy;
    return rect.size.width < 0 || rect.size.height < 0 ? CGRectNull : rect;
}

CGRect CGRectOffset(CGRect rect, CGFloat dx, CGFloat dy)
{
    rect = CGRectStandardize(rect);
    if (CGRectIsNull(rect))
        return rect;
    rect.origin.x += dx;
    rect.origin.y += dy;
    return rect;
}

CGRect CGRectIntegral(CGRect rect)
{
    CGFloat x, y;

    rect = CGRectStandardize(rect);
    if (CGRectIsNull(rect) || CGRectIsInfinite(rect))
        return rect;
    x = floor(rect.origin.x);
    y = floor(rect.origin.y);
    return CGRectMake(x, y, ceil(rect.origin.x + rect.size.width) - x,
                      ceil(rect.origin.y + rect.size.height) - y);
}

CGRect CGRectUnion(CGRect r1, CGRect r2)
{
    CGFloat x, y;

    r1 = CGRectStandardize(r1);
    r2 = CGRectStandardize(r2);
    if (CGRectIsNull(r1))
        return r2;
    if (CGRectIsNull(r2))
        return r1;
    if (CGRectIsInfinite(r1) || CGRectIsInfinite(r2))
        return CGRectInfinite;
    x = fmin(r1.origin.x, r2.origin.x);
    y = fmin(r1.origin.y, r2.origin.y);
    return CGRectMake(x, y, fmax(CGRectGetMaxX(r1), CGRectGetMaxX(r2)) - x,
                      fmax(CGRectGetMaxY(r1), CGRectGetMaxY(r2)) - y);
}

// Rectangles that only touch share no point of their regions (claim 21), so they do not
// intersect. Ours: pending-probe coregraphics/geometry:rect-intersects.
CGRect CGRectIntersection(CGRect r1, CGRect r2)
{
    CGFloat x0, y0, x1, y1;

    r1 = CGRectStandardize(r1);
    r2 = CGRectStandardize(r2);
    if (CGRectIsNull(r1) || CGRectIsNull(r2))
        return CGRectNull;
    if (CGRectIsInfinite(r1))
        return r2;
    if (CGRectIsInfinite(r2))
        return r1;
    x0 = fmax(r1.origin.x, r2.origin.x);
    y0 = fmax(r1.origin.y, r2.origin.y);
    x1 = fmin(CGRectGetMaxX(r1), CGRectGetMaxX(r2));
    y1 = fmin(CGRectGetMaxY(r1), CGRectGetMaxY(r2));
    return x0 < x1 && y0 < y1 ? CGRectMake(x0, y0, x1 - x0, y1 - y0) : CGRectNull;
}

bool CGRectIntersectsRect(CGRect rect1, CGRect rect2)
{
    return !CGRectIsNull(CGRectIntersection(rect1, rect2));
}

bool CGRectContainsPoint(CGRect rect, CGPoint point)
{
    rect = CGRectStandardize(rect);
    return !CGRectIsEmpty(rect) && point.x >= rect.origin.x && point.y >= rect.origin.y &&
           point.x < rect.origin.x + rect.size.width && point.y < rect.origin.y + rect.size.height;
}

// As documented: when the union of the two is the first. Compared edge by edge, because the
// union's width is rounded.
bool CGRectContainsRect(CGRect rect1, CGRect rect2)
{
    if (CGRectIsNull(rect2) || CGRectIsInfinite(rect1))
        return true;
    return !CGRectIsNull(rect1) && CGRectGetMinX(rect2) >= CGRectGetMinX(rect1) &&
           CGRectGetMinY(rect2) >= CGRectGetMinY(rect1) &&
           CGRectGetMaxX(rect2) <= CGRectGetMaxX(rect1) &&
           CGRectGetMaxY(rect2) <= CGRectGetMaxY(rect1);
}

void CGRectDivide(CGRect rect, CGRect *slice, CGRect *remainder, CGFloat amount, CGRectEdge edge)
{
    bool across = edge == CGRectMinXEdge || edge == CGRectMaxXEdge;
    bool from_max = edge == CGRectMaxXEdge || edge == CGRectMaxYEdge;
    CGRect cut, rest;
    CGFloat size;

    rect = CGRectStandardize(rect);
    cut = rest = rect;
    if (!CGRectIsNull(rect)) {
        size = across ? rect.size.width : rect.size.height;
        amount = fmax(0, fmin(amount, size));
        if (across) {
            cut.size.width = amount;
            rest.size.width = size - amount;
            if (from_max)
                cut.origin.x = rect.origin.x + (size - amount);
            else
                rest.origin.x = rect.origin.x + amount;
        }
        else {
            cut.size.height = amount;
            rest.size.height = size - amount;
            if (from_max)
                cut.origin.y = rect.origin.y + (size - amount);
            else
                rest.origin.y = rect.origin.y + amount;
        }
    }
    if (slice != NULL)
        *slice = cut;
    if (remainder != NULL)
        *remainder = rest;
}

// ---- as dictionaries ----

static CFDictionaryRef dictionary_of(const CFStringRef *names, const CGFloat *values, CFIndex count)
{
    CFNumberRef numbers[4] = {NULL};
    CFDictionaryRef dictionary = NULL;
    CFIndex made = 0;

    while (made < count) {
        numbers[made] = CFNumberCreate(NULL, kCFNumberCGFloatType, &values[made]);
        if (numbers[made] == NULL)
            break;
        made++;
    }
    if (made == count)
        dictionary =
            CFDictionaryCreate(NULL, (const void **)names, (const void **)numbers, count,
                               &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks);
    while (made > 0)
        CFRelease(numbers[--made]);
    return dictionary;
}

// False, and `values` untouched, unless each name has a number.
static bool dictionary_read(CFDictionaryRef dictionary, const CFStringRef *names, CGFloat *values,
                            CFIndex count)
{
    CGFloat read[4];

    if (dictionary == NULL || CFGetTypeID(dictionary) != CFDictionaryGetTypeID())
        return false;
    for (CFIndex i = 0; i < count; i++) {
        CFTypeRef number = CFDictionaryGetValue(dictionary, names[i]);

        if (number == NULL || CFGetTypeID(number) != CFNumberGetTypeID())
            return false;
        // The result of GetValue says whether the conversion was exact; a wide integer that was
        // rounded is still the nearest CGFloat.
        CFNumberGetValue(number, kCFNumberCGFloatType, &read[i]);
    }
    for (CFIndex i = 0; i < count; i++)
        values[i] = read[i];
    return true;
}

CFDictionaryRef CGPointCreateDictionaryRepresentation(CGPoint point)
{
    const CFStringRef names[] = {CFSTR("X"), CFSTR("Y")};
    const CGFloat values[] = {point.x, point.y};

    return dictionary_of(names, values, 2);
}

CFDictionaryRef CGSizeCreateDictionaryRepresentation(CGSize size)
{
    const CFStringRef names[] = {CFSTR("Width"), CFSTR("Height")};
    const CGFloat values[] = {size.width, size.height};

    return dictionary_of(names, values, 2);
}

CFDictionaryRef CGRectCreateDictionaryRepresentation(CGRect rect)
{
    const CFStringRef names[] = {CFSTR("X"), CFSTR("Y"), CFSTR("Width"), CFSTR("Height")};
    const CGFloat values[] = {rect.origin.x, rect.origin.y, rect.size.width, rect.size.height};

    return dictionary_of(names, values, 4);
}

bool CGPointMakeWithDictionaryRepresentation(CFDictionaryRef dict, CGPoint *point)
{
    const CFStringRef names[] = {CFSTR("X"), CFSTR("Y")};
    CGFloat values[2];

    if (point == NULL || !dictionary_read(dict, names, values, 2))
        return false;
    *point = CGPointMake(values[0], values[1]);
    return true;
}

bool CGSizeMakeWithDictionaryRepresentation(CFDictionaryRef dict, CGSize *size)
{
    const CFStringRef names[] = {CFSTR("Width"), CFSTR("Height")};
    CGFloat values[2];

    if (size == NULL || !dictionary_read(dict, names, values, 2))
        return false;
    *size = CGSizeMake(values[0], values[1]);
    return true;
}

bool CGRectMakeWithDictionaryRepresentation(CFDictionaryRef dict, CGRect *rect)
{
    const CFStringRef names[] = {CFSTR("X"), CFSTR("Y"), CFSTR("Width"), CFSTR("Height")};
    CGFloat values[4];

    if (rect == NULL || !dictionary_read(dict, names, values, 4))
        return false;
    *rect = CGRectMake(values[0], values[1], values[2], values[3]);
    return true;
}
