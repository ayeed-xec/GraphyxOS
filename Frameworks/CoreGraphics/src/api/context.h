// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// The drawing context. The front end, CGContext.c, keeps the graphics states and the current
// path; a table of functions for each kind of context does the drawing. Phase 1 has one kind,
// the bitmap.

#ifndef API_CONTEXT_H
#define API_CONTEXT_H

#include "../blend/blend.h"
#include "../paint/place.h"
#include "../raster/clip.h"
#include "../raster/raster.h"
#include "../raster/thin.h"
#include "objects.h"

// A colour as a state holds it: the space and its values, so that setting one from numbers
// makes no object.
struct paint {
    CGColorSpaceRef space; // retained
    CGPatternRef pattern;  // retained; NULL in a pattern space: nothing is painted
    CGFloat components[COLOR_MAX_COMPONENTS + 1];
};

// Dash lengths, never changed once made, shared by the states that were saved with them.
struct dash {
    atomic_uint references;
    size_t count;
    double lengths[];
};

// What CGContextSaveGState saves (claim 55).
struct state {
    struct state *next; // the one saved before, or the next free one
    struct affine ctm;  // user space to device space; device space has y up
    struct clip *clip;  // in rows, which count down from the top
    struct paint fill, stroke;
    double line_width, miter_limit, flatness, alpha, dash_phase;
    struct dash *dash; // NULL: a solid line
    CGLineCap cap;
    CGLineJoin join;
    CGBlendMode blend_mode;
    CGInterpolationQuality interpolation;
    CGColorRenderingIntent intent;
    bool should_antialias;
    CGSize pattern_phase; // in device space
};

struct pattern_frame;

// A colour for each place along a gradient.
struct shader {
    struct place place;    // of rows and columns
    CGColorSpaceRef space; // of the colours
    // Gives the components and the alpha at a place. It may run a program's code, which may do
    // anything, also draw into the same context.
    ramp_color color;
    void *info;
    struct ramp_store *store; // where its colours are kept; NULL: nowhere
};

// How a kind of context draws, with the state on top of the stack.
struct context_ops {
    // The shape that was given to context->raster, in `paint`.
    void (*paint_raster)(CGContextRef context, enum fill_rule rule, const struct paint *paint);
    // The stroke that was given to context->thin.
    void (*paint_thin)(CGContextRef context, const struct paint *paint);
    // A rectangle of device rows and columns; `clear`: to transparent black instead.
    void (*paint_box)(CGContextRef context, struct box box, const struct paint *paint, bool clear);
    void (*clear_raster)(CGContextRef context);
    // All of the clip where the shader has a place.
    void (*paint_shading)(CGContextRef context, const struct shader *shader);
    void (*destroy)(CGContextRef context);
    CFStringRef (*describe)(CGContextRef context);
};

struct CGContext {
    CFRuntimeBase base;
    const struct context_ops *ops;
    void *kind; // what the kind needs
    struct state *state, *free_states;
    struct path path;    // the current path, in device space (claim 59)
    bool has_empty_path; // there is a path although it has no elements
    struct raster *raster;
    struct thin *thin;       // NULL until there is a thin stroke
    struct pixel_box bounds; // the whole context
    bool allows_antialiasing;
    struct affine pattern_space;          // from the space that patterns lie in to device space
    const struct pattern_frame *patterns; // that are being drawn into it, or for it
};

// A context of a kind with its first state: the default values of claim 58. Takes over `kind`,
// which ops->destroy frees, also when this fails.
CGContextRef context_create(const struct context_ops *ops, void *kind, int32_t width,
                            int32_t height);

// Forgets the path and all states but one, which gets the default values and `m` as its matrix and
// as the space of patterns.
void context_restart(CGContextRef context, struct affine m);

// What ops->... need to ask.
static inline bool context_antialiases(CGContextRef context)
{
    return context->allows_antialiasing && context->state->should_antialias;
}

// From device space to rows, which count from the top.
static inline struct affine context_rows(CGContextRef context)
{
    return (struct affine){1, 0, 0, -1, 0, context->bounds.y1};
}

// The bitmap behind a context, or NULL when it is of another kind.
struct bitmap;
struct bitmap *context_bitmap(CGContextRef context);

// An empty bitmap of the same colours that always keeps an alpha, or for a stencil one of alpha
// alone. NULL without memory.
CGContextRef bitmap_canvas(CGContextRef like, bool stencil, int32_t width, int32_t height);
// Its pixels, to write to. NULL for NULL and without memory.
const struct surface *bitmap_surface(CGContextRef context);
// The colour of a paint and its alpha times `alpha`, for the context's pixels.
struct blend_source bitmap_source(CGContextRef context, const struct paint *paint, double alpha);

#endif
