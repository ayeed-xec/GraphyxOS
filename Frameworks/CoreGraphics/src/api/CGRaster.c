// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// The rasteriser as QuartzCore uses it (ADR-906).

#include <CoreGraphics/private/CGRasterPrivate.h>

#include "../raster/raster.h"
#include "objects.h"

// A CGRasterRef is the engine's own object.
static struct raster *engine(CGRasterRef raster)
{
    return (struct raster *)raster;
}

CGRasterRef CGRasterCreate(void)
{
    return (CGRasterRef)raster_create();
}

void CGRasterDestroy(CGRasterRef raster)
{
    raster_destroy(engine(raster));
}

struct receiver {
    CGRasterSpanFunction function;
    void *info;
};

static void receive(void *context, const struct span *span)
{
    const struct receiver *receiver = context;
    CGRasterSpan copy = {span->y, span->x, span->length, span->coverage, span->mask};

    receiver->function(receiver->info, &copy);
}

static bool begin(CGRasterRef raster, CGRasterBox clip, bool antialias)
{
    return raster_begin(engine(raster), (struct pixel_box){clip.x0, clip.y0, clip.x1, clip.y1},
                        antialias);
}

bool CGRasterFillPath(CGRasterRef raster, CGPathRef path, const CGAffineTransform *transform,
                      bool evenOdd, CGRasterBox clip, bool antialias, CGRasterSpanFunction function,
                      void *info)
{
    struct affine m = transform != NULL ? affine_from(*transform) : affine_identity;
    struct path_sink sink = raster_sink(engine(raster));
    struct receiver receiver = {function, info};

    return begin(raster, clip, antialias) && path_flatten(&path->path, &m, DRAW_TOLERANCE, &sink) &&
           raster_sweep(engine(raster), evenOdd ? FILL_EVEN_ODD : FILL_WINDING, receive, &receiver);
}

bool CGRasterStrokePath(CGRasterRef raster, CGPathRef path, const CGAffineTransform *transform,
                        const CGRasterStroke *stroke, CGRasterBox clip, bool antialias,
                        CGRasterSpanFunction function, void *info)
{
    struct affine m = transform != NULL ? affine_from(*transform) : affine_identity;
    struct path_sink sink = raster_sink(engine(raster));
    struct receiver receiver = {function, info};
    struct stroke_style style = {
        .width = stroke->width,
        .cap = stroke_cap_from(stroke->cap),
        .join = stroke_join_from(stroke->join),
        .miter_limit = stroke->miterLimit,
        .dash = stroke->dashLengths,
        .dash_count = stroke->dashLengths != NULL ? stroke->dashCount : 0,
        .dash_phase = stroke->dashPhase,
    };

    return begin(raster, clip, antialias) &&
           path_stroke(&path->path, &style, &m, DRAW_TOLERANCE, &sink) &&
           raster_sweep(engine(raster), FILL_WINDING, receive, &receiver);
}
