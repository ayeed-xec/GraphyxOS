// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// Colours: a colour space and its components, never changed after they are made.

#include <float.h>
#include <math.h>
#include <string.h>

#include "objects.h"

const CFStringRef kCGColorWhite = CFSTR("kCGColorWhite");
const CFStringRef kCGColorBlack = CFSTR("kCGColorBlack");
const CFStringRef kCGColorClear = CFSTR("kCGColorClear");

static void color_finalize(CFTypeRef cf)
{
    const struct CGColor *color = cf;

    CGPatternRelease(color->pattern);
    CGColorSpaceRelease(color->space);
}

static Boolean color_equal(CFTypeRef cf1, CFTypeRef cf2)
{
    const struct CGColor *a = cf1, *b = cf2;

    if (!color_space_equal(a->space, b->space) || a->pattern != b->pattern || a->count != b->count)
        return false;
    for (size_t i = 0; i < a->count; i++)
        if (a->components[i] != b->components[i])
            return false;
    return true;
}

static CFHashCode color_hash(CFTypeRef cf)
{
    const struct CGColor *color = cf;
    CFHashCode hash = CFHash(color->space);

    for (size_t i = 0; i < color->count; i++)
        hash = hash_double(hash, color->components[i]);
    return hash;
}

static CFStringRef color_describe(CFTypeRef cf)
{
    const struct CGColor *color = cf;
    CFMutableStringRef text = CFStringCreateMutable(NULL, 0);
    CFStringRef space = CFCopyDescription(color->space);

    if (text != NULL && space != NULL) {
        CFStringAppendFormat(text, NULL, CFSTR("<CGColor %p> [%@] headroom = 1.000000 ("), cf,
                             space);
        for (size_t i = 0; i < color->count; i++)
            CFStringAppendFormat(text, NULL, CFSTR(" %g"), color->components[i]);
        CFStringAppend(text, CFSTR(" )"));
    }
    if (space != NULL)
        CFRelease(space);
    return text;
}

static const CFRuntimeClass color_class = {
    .className = "CGColor",
    .finalize = color_finalize,
    .equal = color_equal,
    .hash = color_hash,
    .copyDebugDesc = color_describe,
};

static CFTypeID color_type;
static pthread_once_t color_once = PTHREAD_ONCE_INIT;

static void color_register(void)
{
    color_type = _CFRuntimeRegisterClass(&color_class);
}

CFTypeID CGColorGetTypeID(void)
{
    pthread_once(&color_once, color_register);
    return color_type;
}

CGColorRef CGColorRetain(CGColorRef color)
{
    if (color != NULL)
        CFRetain(color);
    return color;
}

void CGColorRelease(CGColorRef color)
{
    if (color != NULL)
        CFRelease(color);
}

static CGColorRef color_create(CGColorSpaceRef space, CGPatternRef pattern,
                               const CGFloat *components)
{
    size_t count = CGColorSpaceGetNumberOfComponents(space) + 1;
    CGColorRef color;

    color = object_create(CGColorGetTypeID(), sizeof(*color) + count * sizeof(CGFloat));
    if (color == NULL)
        return NULL;
    color->space = CGColorSpaceRetain(space);
    color->pattern = CGPatternRetain(pattern);
    color->count = count;
    memcpy(color->components, components, count * sizeof(CGFloat));
    return color;
}

// What is not a number stays as it is.
static CGFloat limit_to_one(CGFloat value)
{
    return value < 0 ? 0 : value > 1 ? 1 : value;
}

// Components are limited to 0 to 1 unless the space is extended; the alpha always is.
static CGColorRef color_create_limited(CGColorSpaceRef space, CGPatternRef pattern,
                                       const CGFloat *components)
{
    CGFloat limited[COLOR_MAX_COMPONENTS + 1];
    size_t alpha = CGColorSpaceGetNumberOfComponents(space);

    memcpy(limited, components, (alpha + 1) * sizeof(CGFloat));
    for (size_t i = 0; i <= alpha; i++)
        if (i == alpha || !CGColorSpaceUsesExtendedRange(space))
            limited[i] = limit_to_one(limited[i]);
    return color_create(space, pattern, limited);
}

// A pattern space needs its pattern.
CGColorRef CGColorCreate(CGColorSpaceRef space, const CGFloat *components)
{
    if (color_space_is_pattern(space) || components == NULL)
        return NULL;
    return color_create_limited(space, NULL, components);
}

CGColorRef CGColorCreateWithPattern(CGColorSpaceRef space, CGPatternRef pattern,
                                    const CGFloat *components)
{
    if (!pattern_fits(pattern, space) || components == NULL)
        return NULL;
    return color_create_limited(space, pattern, components);
}

CGColorRef CGColorCreateGenericGrayGamma2_2(CGFloat gray, CGFloat alpha)
{
    return CGColorCreate(color_space_shared(COLOR_GRAY_GAMMA_2_2), (CGFloat[]){gray, alpha});
}

CGColorRef CGColorCreateSRGB(CGFloat red, CGFloat green, CGFloat blue, CGFloat alpha)
{
    return CGColorCreate(color_space_shared(COLOR_SRGB), (CGFloat[]){red, green, blue, alpha});
}

CGColorRef CGColorGetConstantColor(CFStringRef colorName)
{
    static const struct {
        const CFStringRef *name;
        CGFloat gray, alpha;
    } constants[] = {{&kCGColorWhite, 1, 1}, {&kCGColorBlack, 0, 1}, {&kCGColorClear, 0, 0}};
    static _Atomic(CGColorRef) shared[3];

    if (colorName == NULL)
        return NULL;
    for (size_t i = 0; i < 3; i++) {
        CGColorRef color, other = NULL;

        if (!CFEqual(colorName, *constants[i].name))
            continue;
        color = atomic_load_explicit(&shared[i], memory_order_acquire);
        if (color != NULL)
            return color;
        color = CGColorCreateGenericGrayGamma2_2(constants[i].gray, constants[i].alpha);
        if (color == NULL ||
            atomic_compare_exchange_strong_explicit(&shared[i], &other, color, memory_order_acq_rel,
                                                    memory_order_acquire))
            return color;
        CFRelease(color); // another thread was first
        return other;
    }
    return NULL;
}

// A colour cannot change, so a copy is the colour itself.
CGColorRef CGColorCreateCopy(CGColorRef color)
{
    return CGColorRetain(color);
}

// Here the alpha is not limited.
CGColorRef CGColorCreateCopyWithAlpha(CGColorRef color, CGFloat alpha)
{
    CGFloat components[COLOR_MAX_COMPONENTS + 1];

    if (color == NULL)
        return NULL;
    if (alpha == CGColorGetAlpha(color))
        return CGColorRetain(color);
    memcpy(components, color->components, color->count * sizeof(CGFloat));
    components[color->count - 1] = alpha;
    return color_create(color->space, color->pattern, components);
}

// Without profiles that have a table for each rendering intent, all intents are one conversion
// (S2). A converted component has the precision of a float, as on macOS; one that means the same in
// both spaces is copied.
CGColorRef CGColorCreateCopyByMatchingToColorSpace(CGColorSpaceRef space,
                                                   CGColorRenderingIntent intent, CGColorRef color,
                                                   CFDictionaryRef options)
{
    CGFloat components[COLOR_MAX_COMPONENTS + 1];
    size_t count = CGColorSpaceGetNumberOfComponents(space);

    (void)intent;
    (void)options;
    if (space == NULL || color == NULL)
        return NULL;
    if (color_space_equal(space, color->space))
        return CGColorRetain(color);
    if (color_space_is_pattern(space) || color_space_is_pattern(color->space))
        return NULL;
    color_convert(color->space->space, color->components, space->space, components);
    if (!color_space_numbers_same(color->space->space, space->space))
        for (size_t i = 0; i < count; i++)
            components[i] = (float)fmax(-FLT_MAX, fmin(components[i], FLT_MAX));
    components[count] = CGColorGetAlpha(color);
    return CGColorCreate(space, components);
}

bool CGColorEqualToColor(CGColorRef color1, CGColorRef color2)
{
    return color1 == color2 || (color1 != NULL && color2 != NULL && CFEqual(color1, color2));
}

size_t CGColorGetNumberOfComponents(CGColorRef color)
{
    return color != NULL ? color->count : 0;
}

const CGFloat *CGColorGetComponents(CGColorRef color)
{
    return color != NULL ? color->components : NULL;
}

CGFloat CGColorGetAlpha(CGColorRef color)
{
    return color != NULL ? color->components[color->count - 1] : 0;
}

CGColorSpaceRef CGColorGetColorSpace(CGColorRef color)
{
    return color != NULL ? color->space : NULL;
}

CGPatternRef CGColorGetPattern(CGColorRef color)
{
    return color != NULL ? color->pattern : NULL;
}
