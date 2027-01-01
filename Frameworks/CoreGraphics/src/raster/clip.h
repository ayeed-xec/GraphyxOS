// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// A clip: a box of pixels and, when its edge is not on pixel boundaries or not straight, rows
// of (length, coverage) runs (ADR-896). It never changes once made and is counted, so that a
// saved state shares it. The count is atomic.

#ifndef RASTER_CLIP_H
#define RASTER_CLIP_H

#include "raster.h"

struct clip;

struct clip *clip_create(struct pixel_box box); // NULL without memory
struct clip *clip_retain(struct clip *clip);
void clip_release(struct clip *clip);               // NULL is allowed
struct pixel_box clip_box(const struct clip *clip); // the smallest box of what is left
bool clip_is_box(const struct clip *clip);          // full coverage all over clip_box

// The clip times the shape that `raster` holds, or times a rectangle. Coverages multiply, to
// the nearest 1/255. The result is a new clip, NULL without memory. The raster must have been
// begun with clip_box(clip).
struct clip *clip_intersect_raster(const struct clip *clip, struct raster *raster,
                                   enum fill_rule rule);
struct clip *clip_intersect_rect(const struct clip *clip, struct box box, bool antialias);
// Times the union of rectangles: inside one pixel the coverages of several rectangles add, up
// to 1.
struct clip *clip_intersect_rects(const struct clip *clip, const struct box *boxes, size_t count,
                                  bool antialias);

// Sends `span` times the clip, cut into spans, to `function`. `scratch` has room for
// span->length bytes. The span lies inside clip_box(clip).
void clip_span(const struct clip *clip, const struct span *span, uint8_t *scratch,
               span_function function, void *context);

#endif
