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
// The documentation gives their meaning and not their fields; the fields are measured
// (coregraphics/types:constant).
const CGRect CGRectNull = {{INFINITY, INFINITY}, {0, 0}};
const CGRect CGRectInfinite = {{-DBL_MAX / 2, -DBL_MAX / 2}, {DBL_MAX, DBL_MAX}};

// -0 is turned around as well.
static bool is_negative(CGFloat size)
{
    return signbit(size) && !isnan(size);
}

CGRect CGRectStandardize(CGRect rect)
{
    if (CGRectIsNull(rect))
        return CGRectNull;
    if (is_negative(rect.size.width)) {
        rect.origin.x += rect.size.width;
        rect.size.width = -rect.size.width;
    }
    if (is_negative(rect.size.height)) {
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

// A null rectangle comes back from these three with the fields it had.

CGRect CGRectInset(CGRect rect, CGFloat dx, CGFloat dy)
{
    if (CGRectIsNull(rect))
        return rect;
    rect = CGRectStandardize(rect);
    rect.origin.x += dx;
    rect.origin.y += dy;
    rect.size.width -= 2 * dx;
    rect.size.height -= 2 * dy;
    return rect.size.width < 0 || rect.size.height < 0 ? CGRectNull : rect;
}

CGRect CGRectOffset(CGRect rect, CGFloat dx, CGFloat dy)
{
    if (CGRectIsNull(rect))
        return rect;
    rect = CGRectStandardize(rect);
    rect.origin.x += dx;
    rect.origin.y += dy;
    return rect;
}

CGRect CGRectIntegral(CGRect rect)
{
    CGFloat x, y;

    if (CGRectIsNull(rect) || CGRectIsInfinite(rect))
        return rect;
    rect = CGRectStandardize(rect);
    x = floor(rect.origin.x);
    y = floor(rect.origin.y);
    return CGRectMake(x, y, ceil(rect.origin.x + rect.size.width) - x,
                      ceil(rect.origin.y + rect.size.height) - y);
}

// With a null rectangle the other one comes back with the fields it had.
CGRect CGRectUnion(CGRect r1, CGRect r2)
{
    CGFloat x, y;

    if (CGRectIsNull(r1))
        return r2;
    if (CGRectIsNull(r2))
        return r1;
    r1 = CGRectStandardize(r1);
    r2 = CGRectStandardize(r2);
    if (CGRectIsInfinite(r1) || CGRectIsInfinite(r2))
        return CGRectInfinite;
    x = fmin(r1.origin.x, r2.origin.x);
    y = fmin(r1.origin.y, r2.origin.y);
    return CGRectMake(x, y, fmax(CGRectGetMaxX(r1), CGRectGetMaxX(r2)) - x,
                      fmax(CGRectGetMaxY(r1), CGRectGetMaxY(r2)) - y);
}

// Rectangles that only touch have an intersection without width or height; it is not null.
CGRect CGRectIntersection(CGRect r1, CGRect r2)
{
    CGFloat x0, y0, x1, y1;

    if (CGRectIsNull(r1) || CGRectIsNull(r2))
        return CGRectNull;
    r1 = CGRectStandardize(r1);
    r2 = CGRectStandardize(r2);
    x0 = fmax(r1.origin.x, r2.origin.x);
    y0 = fmax(r1.origin.y, r2.origin.y);
    x1 = fmin(CGRectGetMaxX(r1), CGRectGetMaxX(r2));
    y1 = fmin(CGRectGetMaxY(r1), CGRectGetMaxY(r2));
    return x0 <= x1 && y0 <= y1 ? CGRectMake(x0, y0, x1 - x0, y1 - y0) : CGRectNull;
}

// Whether `second` begins where `first` ends or after it. A range without length is a point: it
// lies in a range that begins with it.
static bool is_after(CGFloat first, CGFloat first_end, CGFloat second)
{
    return second >= first_end && second > first;
}

// Not the same question as a null intersection: here rectangles that only touch do not meet.
bool CGRectIntersectsRect(CGRect rect1, CGRect rect2)
{
    CGFloat x1, y1, x2, y2;

    if (CGRectIsNull(rect1) || CGRectIsNull(rect2))
        return false;
    rect1 = CGRectStandardize(rect1);
    rect2 = CGRectStandardize(rect2);
    x1 = rect1.origin.x;
    y1 = rect1.origin.y;
    x2 = rect2.origin.x;
    y2 = rect2.origin.y;
    return !is_after(x1, CGRectGetMaxX(rect1), x2) && !is_after(x2, CGRectGetMaxX(rect2), x1) &&
           !is_after(y1, CGRectGetMaxY(rect1), y2) && !is_after(y2, CGRectGetMaxY(rect2), y1);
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
    if (CGRectIsNull(rect2))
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
        // An amount that is not a number stays one.
        amount = amount < 0 ? 0 : amount > size ? size : amount;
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

// Each number is stored as soon as it is read, so that those before a missing name are there when
// this is false. A value that is not a number ends a program on macOS; here it is false, and
// nothing is stored.
static bool dictionary_read(CFDictionaryRef dictionary, const CFStringRef *names,
                            CGFloat *const *values, CFIndex count)
{
    CFTypeRef numbers[4];

    if (dictionary == NULL || CFGetTypeID(dictionary) != CFDictionaryGetTypeID())
        return false;
    for (CFIndex i = 0; i < count; i++) {
        numbers[i] = CFDictionaryGetValue(dictionary, names[i]);
        if (numbers[i] != NULL && CFGetTypeID(numbers[i]) != CFNumberGetTypeID())
            return false;
    }
    for (CFIndex i = 0; i < count; i++) {
        if (numbers[i] == NULL)
            return false;
        // The result of GetValue says whether the conversion was exact; a wide integer that was
        // rounded is still the nearest CGFloat.
        CFNumberGetValue(numbers[i], kCFNumberCGFloatType, values[i]);
    }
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

    return point != NULL &&
           dictionary_read(dict, names, (CGFloat *const[]){&point->x, &point->y}, 2);
}

bool CGSizeMakeWithDictionaryRepresentation(CFDictionaryRef dict, CGSize *size)
{
    const CFStringRef names[] = {CFSTR("Width"), CFSTR("Height")};

    return size != NULL &&
           dictionary_read(dict, names, (CGFloat *const[]){&size->width, &size->height}, 2);
}

bool CGRectMakeWithDictionaryRepresentation(CFDictionaryRef dict, CGRect *rect)
{
    const CFStringRef names[] = {CFSTR("X"), CFSTR("Y"), CFSTR("Width"), CFSTR("Height")};

    return rect != NULL &&
           dictionary_read(dict, names,
                           (CGFloat *const[]){&rect->origin.x, &rect->origin.y, &rect->size.width,
                                              &rect->size.height},
                           4);
}
