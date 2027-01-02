// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// The calls that paint a gradient or a shading over the clip.

#include <stdlib.h>

#include "../paint/ramp.h"
#include "context.h"

// From user space to rows and columns.
static struct affine user_rows(CGContextRef c)
{
    struct affine rows = context_rows(c);

    return affine_concat(&c->state->ctm, &rows);
}

struct gradient_info {
    const struct CGGradient *gradient;
    struct ramp_stop *stops;
    size_t next;
};

static void gradient_color(void *info, double place, CGFloat *components)
{
    struct gradient_info *from = info;
    const struct CGGradient *gradient = from->gradient;

    ramp_mix(from->stops, gradient->count, gradient->values + gradient->count, gradient->parts,
             place, &from->next, components);
}

static void paint_gradient(CGContextRef c, const struct CGGradient *gradient,
                           const struct place *place)
{
    struct gradient_info info = {gradient, NULL, 0};
    struct shader shader = {*place, gradient->space, gradient_color, &info};

    info.stops = malloc(gradient->count * sizeof(*info.stops));
    if (info.stops == NULL) {
        REPORT_MISUSE("no memory for the gradient");
        return;
    }
    ramp_sort(gradient->values, gradient->count, info.stops);
    c->ops->paint_shading(c, &shader);
    free(info.stops);
}

// A missing gradient or shading paints nothing. A choice: not measured.
static bool can_draw(CGContextRef c, const void *what)
{
    if (c == NULL)
        REPORT_MISUSE("the context is NULL");
    return c != NULL && what != NULL;
}

void CGContextDrawLinearGradient(CGContextRef c, CGGradientRef gradient, CGPoint startPoint,
                                 CGPoint endPoint, CGGradientDrawingOptions options)
{
    struct affine rows;
    struct place place;

    if (!can_draw(c, gradient))
        return;
    rows = user_rows(c);
    if (place_linear(&place, &rows, (struct point){startPoint.x, startPoint.y},
                     (struct point){endPoint.x, endPoint.y},
                     (options & kCGGradientDrawsBeforeStartLocation) != 0,
                     (options & kCGGradientDrawsAfterEndLocation) != 0))
        paint_gradient(c, gradient, &place);
}

void CGContextDrawRadialGradient(CGContextRef c, CGGradientRef gradient, CGPoint startCenter,
                                 CGFloat startRadius, CGPoint endCenter, CGFloat endRadius,
                                 CGGradientDrawingOptions options)
{
    struct affine rows;
    struct place place;

    if (!can_draw(c, gradient))
        return;
    rows = user_rows(c);
    if (place_circles(&place, &rows, (struct point){startCenter.x, startCenter.y}, startRadius,
                      (struct point){endCenter.x, endCenter.y}, endRadius,
                      (options & kCGGradientDrawsBeforeStartLocation) != 0,
                      (options & kCGGradientDrawsAfterEndLocation) != 0))
        paint_gradient(c, gradient, &place);
}

void CGContextDrawConicGradient(CGContextRef c, CGGradientRef gradient, CGPoint center,
                                CGFloat angle)
{
    struct affine rows;
    struct place place;

    if (!can_draw(c, gradient))
        return;
    rows = user_rows(c);
    if (place_around(&place, &rows, (struct point){center.x, center.y}, angle))
        paint_gradient(c, gradient, &place);
}

static void shading_color(void *info, double place, CGFloat *components)
{
    function_evaluate(info, place, components);
}

void CGContextDrawShading(CGContextRef c, CGShadingRef shading)
{
    struct affine rows;
    struct shader shader;
    bool there;

    if (!can_draw(c, shading))
        return;
    rows = user_rows(c);
    there = shading->radial
                ? place_circles(&shader.place, &rows, shading->start, shading->start_radius,
                                shading->end, shading->end_radius, shading->before, shading->after)
                : place_linear(&shader.place, &rows, shading->start, shading->end, shading->before,
                               shading->after);
    if (!there)
        return;
    shader.space = shading->space;
    shader.color = shading_color;
    shader.info = shading->function;
    // The function may give back what the caller holds of both.
    CFRetain(c);
    CFRetain(shading);
    c->ops->paint_shading(c, &shader);
    CFRelease(shading);
    CFRelease(c);
}
