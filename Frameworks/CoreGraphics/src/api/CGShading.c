// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// Shadings: the geometry of a gradient with a function that gives its colours.

#include "objects.h"

static void shading_finalize(CFTypeRef cf)
{
    const struct CGShading *shading = cf;

    ramp_store_empty(&((struct CGShading *)cf)->ramps);
    CGFunctionRelease(shading->function);
    CGColorSpaceRelease(shading->space);
}

static const CFRuntimeClass shading_class = {
    .className = "CGShading",
    .finalize = shading_finalize,
};

static CFTypeID shading_type;
static pthread_once_t shading_once = PTHREAD_ONCE_INIT;

static void shading_register(void)
{
    shading_type = _CFRuntimeRegisterClass(&shading_class);
}

CFTypeID CGShadingGetTypeID(void)
{
    pthread_once(&shading_once, shading_register);
    return shading_type;
}

CGShadingRef CGShadingRetain(CGShadingRef shading)
{
    if (shading != NULL)
        CFRetain(shading);
    return shading;
}

void CGShadingRelease(CGShadingRef shading)
{
    if (shading != NULL)
        CFRelease(shading);
}

// The function takes the place and gives the components, and the alpha or not
// (coregraphics/gradient:function, outputs).
static struct CGShading *shading_create(float headroom, CGColorSpaceRef space,
                                        CGFunctionRef function, bool before, bool after)
{
    struct CGShading *shading;

    if (color_space_is_pattern(space) || function == NULL || !headroom_is_valid(headroom) ||
        (!function_maps(function, 1, CGColorSpaceGetNumberOfComponents(space) + 1) &&
         !function_maps(function, 1, CGColorSpaceGetNumberOfComponents(space))))
        return NULL;
    shading = object_create(CGShadingGetTypeID(), sizeof(*shading));
    if (shading == NULL)
        return NULL;
    shading->space = CGColorSpaceRetain(space);
    shading->function = CGFunctionRetain(function);
    ramp_store_init(&shading->ramps);
    shading->headroom = headroom;
    shading->before = before;
    shading->after = after;
    return shading;
}

CGShadingRef CGShadingCreateAxialWithContentHeadroom(float headroom, CGColorSpaceRef space,
                                                     CGPoint start, CGPoint end,
                                                     CGFunctionRef function, bool extendStart,
                                                     bool extendEnd)
{
    struct CGShading *shading = shading_create(headroom, space, function, extendStart, extendEnd);

    if (shading != NULL) {
        shading->start = (struct point){start.x, start.y};
        shading->end = (struct point){end.x, end.y};
    }
    return shading;
}

CGShadingRef CGShadingCreateAxial(CGColorSpaceRef space, CGPoint start, CGPoint end,
                                  CGFunctionRef function, bool extendStart, bool extendEnd)
{
    return CGShadingCreateAxialWithContentHeadroom(DEFAULT_HEADROOM, space, start, end, function,
                                                   extendStart, extendEnd);
}

CGShadingRef CGShadingCreateRadialWithContentHeadroom(float headroom, CGColorSpaceRef space,
                                                      CGPoint start, CGFloat startRadius,
                                                      CGPoint end, CGFloat endRadius,
                                                      CGFunctionRef function, bool extendStart,
                                                      bool extendEnd)
{
    struct CGShading *shading = shading_create(headroom, space, function, extendStart, extendEnd);

    if (shading != NULL) {
        shading->radial = true;
        shading->start = (struct point){start.x, start.y};
        shading->end = (struct point){end.x, end.y};
        shading->start_radius = startRadius;
        shading->end_radius = endRadius;
    }
    return shading;
}

CGShadingRef CGShadingCreateRadial(CGColorSpaceRef space, CGPoint start, CGFloat startRadius,
                                   CGPoint end, CGFloat endRadius, CGFunctionRef function,
                                   bool extendStart, bool extendEnd)
{
    return CGShadingCreateRadialWithContentHeadroom(DEFAULT_HEADROOM, space, start, startRadius,
                                                    end, endRadius, function, extendStart,
                                                    extendEnd);
}

float CGShadingGetContentHeadroom(CGShadingRef shading)
{
    return shading != NULL ? shading->headroom : 0;
}
