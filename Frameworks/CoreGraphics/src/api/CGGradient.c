// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// Gradients: colours of one space at places, never changed after they are made.

#include <math.h>
#include <string.h>

#include "objects.h"

static void gradient_finalize(CFTypeRef cf)
{
    struct CGGradient *gradient = (struct CGGradient *)cf;

    ramp_store_empty(&gradient->ramps);
    CGColorSpaceRelease(gradient->space);
}

static const CFRuntimeClass gradient_class = {
    .className = "CGGradient",
    .finalize = gradient_finalize,
};

static CFTypeID gradient_type;
static pthread_once_t gradient_once = PTHREAD_ONCE_INIT;

static void gradient_register(void)
{
    gradient_type = _CFRuntimeRegisterClass(&gradient_class);
}

CFTypeID CGGradientGetTypeID(void)
{
    pthread_once(&gradient_once, gradient_register);
    return gradient_type;
}

CGGradientRef CGGradientRetain(CGGradientRef gradient)
{
    if (gradient != NULL)
        CFRetain(gradient);
    return gradient;
}

void CGGradientRelease(CGGradientRef gradient)
{
    if (gradient != NULL)
        CFRelease(gradient);
}

bool headroom_is_valid(float headroom)
{
    return headroom == 0 || (headroom >= 1 && isfinite(headroom));
}

// With the places and room for the colours, which the caller fills in. Without places the colours
// have the same distance from each other, and one alone is refused, as is a place outside 0 to 1.
// One that is not a number is kept, and such a gradient paints nothing
// (coregraphics/gradient:stops, wrong).
static struct CGGradient *gradient_create(float headroom, CGColorSpaceRef space,
                                          const CGFloat *places, size_t count)
{
    size_t parts = CGColorSpaceGetNumberOfComponents(space) + 1;
    struct CGGradient *gradient;

    if (color_space_is_pattern(space) || count == 0 || !headroom_is_valid(headroom) ||
        count > (SIZE_MAX / 2 - sizeof(*gradient)) / ((parts + 1) * sizeof(CGFloat)))
        return NULL;
    if (places == NULL && count == 1)
        return NULL;
    for (size_t i = 0; places != NULL && i < count; i++)
        if (places[i] < 0 || places[i] > 1)
            return NULL;
    gradient = object_create(CGGradientGetTypeID(),
                             sizeof(*gradient) + count * (parts + 1) * sizeof(CGFloat));
    if (gradient == NULL)
        return NULL;
    gradient->space = CGColorSpaceRetain(space);
    ramp_store_init(&gradient->ramps);
    gradient->headroom = headroom;
    gradient->count = count;
    gradient->parts = parts;
    for (size_t i = 0; i < count; i++)
        gradient->values[i] = places != NULL ? places[i] : (CGFloat)i / (CGFloat)(count - 1);
    return gradient;
}

static CGFloat limit_to_unit(CGFloat x)
{
    return x > 0 ? x < 1 ? x : 1 : 0; // NaN too is 0
}

// A colour beyond its space is limited before it is mixed (coregraphics/gradient:alpha, beyond1).
static void gradient_limit_colors(struct CGGradient *gradient)
{
    bool extended = gradient->space->space->extended;
    CGFloat *color = gradient->values + gradient->count;

    for (size_t i = 0; i < gradient->count; i++, color += gradient->parts)
        for (size_t part = 0; part < gradient->parts; part++)
            if (!extended || part == gradient->parts - 1)
                color[part] = limit_to_unit(color[part]);
}

CGGradientRef CGGradientCreateWithContentHeadroom(float headroom, CGColorSpaceRef space,
                                                  const CGFloat *components,
                                                  const CGFloat *locations, size_t count)
{
    struct CGGradient *gradient;

    if (components == NULL)
        return NULL;
    gradient = gradient_create(headroom, space, locations, count);
    if (gradient != NULL) {
        memcpy(gradient->values + count, components, count * gradient->parts * sizeof(CGFloat));
        gradient_limit_colors(gradient);
    }
    return gradient;
}

CGGradientRef CGGradientCreateWithColorComponents(CGColorSpaceRef space, const CGFloat *components,
                                                  const CGFloat *locations, size_t count)
{
    return CGGradientCreateWithContentHeadroom(DEFAULT_HEADROOM, space, components, locations,
                                               count);
}

CGGradientRef CGGradientCreateWithColors(CGColorSpaceRef space, CFArrayRef colors,
                                         const CGFloat *locations)
{
    CFIndex count = colors != NULL ? CFArrayGetCount(colors) : 0;
    struct CGGradient *gradient;

    if (count <= 0)
        return NULL;
    // D1 says a generic RGB space. Which one that is on macOS is not measured (R319, `colors`).
    if (space == NULL)
        space = color_space_shared(COLOR_SRGB);
    gradient = gradient_create(DEFAULT_HEADROOM, space, locations, (size_t)count);
    for (CFIndex i = 0; gradient != NULL && i < count; i++) {
        CFTypeRef item = CFArrayGetValueAtIndex(colors, i);
        CGColorRef color = NULL;

        if (item != NULL && CFGetTypeID(item) == CGColorGetTypeID())
            color = CGColorCreateCopyByMatchingToColorSpace(space, kCGRenderingIntentDefault,
                                                            (CGColorRef)item, NULL);
        if (color == NULL) {
            CFRelease(gradient);
            return NULL;
        }
        memcpy(gradient->values + (size_t)count + (size_t)i * gradient->parts, color->components,
               gradient->parts * sizeof(CGFloat));
        CGColorRelease(color);
    }
    if (gradient != NULL)
        gradient_limit_colors(gradient);
    return gradient;
}

float CGGradientGetContentHeadroom(CGGradientRef gradient)
{
    return gradient != NULL ? gradient->headroom : 0;
}
