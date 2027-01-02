// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// A pattern on its way to the pixels of a bitmap.

#ifndef API_TILES_H
#define API_TILES_H

#include "context.h"

// A pattern that is being drawn. A context has a list of them, from the innermost outwards, so
// that one whose cell is painted with itself comes to an end.
struct pattern_frame {
    const struct CGPattern *pattern;
    const struct pattern_frame *outer;
};

// What a pattern paints: pixels as the surface would hold them, with the colour and the alpha of
// the paint.
struct tiles {
    CGContextRef canvas; // whose pixels these are, or NULL
    uint8_t *made;       // or they are here
    uint8_t *alpha;      // of each pixel, for PIXEL_GRAY8, in rows of `width`; else NULL
    const uint8_t *pixels;
    size_t row, pixel;     // bytes from one row to the next, and of one pixel
    int32_t x0, y0;        // the pixel of the surface that shows the first one
    int32_t width, height; // of the part that is kept
    bool repeats;          // in both directions without end; else there is nothing beside it
    bool opaque;
};

// What `paint`, which has a pattern, shows inside `box`. Calls the program's code, which may do
// anything, also draw into `context` or give it back: the caller retains what it needs later, and
// has put context->raster and context->thin aside. NULL when there is nothing to paint.
struct tiles *tiles_create(CGContextRef context, const struct paint *paint, double alpha,
                           struct pixel_box box);
void tiles_destroy(struct tiles *tiles);

// `count` pixels of row y from x on. `alpha` gets theirs, for PIXEL_GRAY8 only.
void tiles_take(const struct tiles *tiles, int32_t y, int32_t x, int32_t count, uint8_t *pixels,
                uint8_t *alpha);

#endif
