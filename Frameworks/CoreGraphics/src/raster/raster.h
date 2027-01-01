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
    RASTER_SUBPIXEL_BITS = 8, // ours until coregraphics/fill:sweep-fine is measured
    RASTER_BAND_ROWS = 16,
    RASTER_MAX_SIZE = 1 << 20, // the largest |coordinate| of a clip box
    // Lines of one shape that are kept: those that touch the clip box's rows and are not to the
    // right of it. 320 MB.
    RASTER_MAX_EDGES = 1 << 24,
};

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

// The same spans as a path of that rectangle gives, computed directly. Needs no object.
// Corners in any order; not finite: no spans. Infinite sides reach the clip's edge.
void raster_rect(struct box box, struct pixel_box clip, bool antialias, span_function function,
                 void *context);

#endif
