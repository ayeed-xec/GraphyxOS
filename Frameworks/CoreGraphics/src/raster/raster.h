// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// The rasteriser: lines in device space in, spans of coverage out (ADR-894).
//
// Device space here has y down: row 0 is the first row in memory. The caller's transform does
// the flip. One object serves one thread; it keeps its memory between uses, so that after the
// first few shapes nothing is allocated.

#ifndef RASTER_RASTER_H
#define RASTER_RASTER_H

#include <stddef.h>

#include "../geometry/affine.h"
#include "../path/path.h"

enum {
    RASTER_SUBPIXEL_BITS = 14, // of the grid that the ends of lines are put on
    RASTER_BAND_ROWS = 16,
    RASTER_MAX_SIZE = 1 << 20, // the largest |coordinate| of a clip box
    // Lines of one shape that are kept: those that touch the clip box's rows and are not to the
    // right of it. 512 MB. Of those to the right only the rows are kept, 128 MB for as many.
    RASTER_MAX_EDGES = 1 << 24,
};

// A pixel's coverage is the area of it that is inside under the rule, in 256ths, rounded down, and
// 255 for a full pixel: what macOS stores (coregraphics/fill). A rectangle with sides along the
// axes that is alone in its shape has its sides on a grid of 1/256 and 255ths of the area instead.
// Without anti-aliasing a pixel is full when any of its area is inside.
//
// What is spent on a pixel has a limit. A pixel that more than 32 edges pass, and every pixel in a
// row that more than 2048 edges of the shape pass, is looked at in 16 by 32 places when edges of
// different parts of the path meet in it, so its coverage is an estimate. Edges beside the clip box
// count as well: a pixel has the same coverage under every clip box that holds it.
enum fill_rule { FILL_WINDING, FILL_EVEN_ODD };

// Pixels x .. x + length - 1 of row y. `mask` is NULL for one coverage for all of them, which
// is never 0, or has one byte for each, valid only during the call. Spans come by rising y and
// then rising x and never overlap.
struct span {
    int32_t y, x, length;
    uint8_t coverage; // 255 when there is a mask
    const uint8_t *mask;
};
typedef void (*span_function)(void *context, const struct span *span);

struct raster;

struct raster *raster_create(void); // NULL without memory
void raster_destroy(struct raster *raster);

// Starts a shape: forgets the last one. Nothing outside `clip` will be reported. False when
// the box is beyond RASTER_MAX_SIZE.
bool raster_begin(struct raster *raster, struct pixel_box clip, bool antialias);
// Takes lines; its `cubic` is NULL. Open subpaths are closed. A subpath with a coordinate that
// is not finite is left out as a whole. Coordinates of any finite size are right.
struct path_sink raster_sink(struct raster *raster);
// Reports the shape. It may be called again, also with the other rule. False without memory or
// with more than RASTER_MAX_EDGES lines; then nothing was reported.
bool raster_sweep(struct raster *raster, enum fill_rule rule, span_function function,
                  void *context);

// The whole pixels that a rectangle paints without anti-aliasing. Empty when it has no area.
struct pixel_box raster_rect_pixels(struct box box);

// The same spans as a path of that rectangle alone gives, computed directly. Needs no object.
// Corners in any order; not finite: no spans. Infinite sides reach the clip's edge.
void raster_rect(struct box box, struct pixel_box clip, bool antialias, span_function function,
                 void *context);

#endif
