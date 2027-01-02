// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// The rasteriser of CoreGraphics for QuartzCore (ADR-906): a path and a transform in, spans of
// coverage out. There is no context, no colour and no pixel memory here, so that layers and
// contexts have the same edges. Private: programs do not see this header.

#ifndef COREGRAPHICS_CGRASTERPRIVATE_H_
#define COREGRAPHICS_CGRASTERPRIVATE_H_

#include <CoreGraphics/CGAffineTransform.h>
#include <CoreGraphics/CGPath.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

CF_EXTERN_C_BEGIN

// An object that keeps its memory between shapes: after the first few nothing is allocated. It
// serves one thread at a time; use one for each thread. Not a Core Foundation object.
typedef struct CGRaster *CGRasterRef;

// Pixels x0 <= x < x1 of rows y0 <= y < y1. Rows count down: y grows towards the bottom, and the
// transform given with a path must do any flip. No coordinate is beyond 2^20.
typedef struct CGRasterBox {
    int32_t x0, y0, x1, y1;
} CGRasterBox;

// The pixels x to x + length - 1 of row y. With `mask` NULL all have `coverage`, which is not 0;
// otherwise `mask` has a byte for each and is valid during the call only. 255 is full coverage.
typedef struct CGRasterSpan {
    int32_t y, x, length;
    uint8_t coverage;
    const uint8_t *mask;
} CGRasterSpan;

// Spans come by rising y and then rising x, never overlap, and lie inside the clip box.
typedef void (*CGRasterSpanFunction)(void *info, const CGRasterSpan *span);

typedef struct CGRasterStroke {
    CGFloat width;
    CGLineCap cap;
    CGLineJoin join;
    CGFloat miterLimit;
    const CGFloat *dashLengths; // NULL for a solid line
    size_t dashCount;
    CGFloat dashPhase;
} CGRasterStroke;

CG_EXTERN CGRasterRef CGRasterCreate(void); // NULL without memory
CG_EXTERN void CGRasterDestroy(CGRasterRef raster);

// These return false, and have called `function` not once, when memory is missing, the box is out
// of range, or the shape has more than 2^24 lines in the box's rows. Lines far outside are cut, and
// a subpath with a number that is not finite is left out; neither is an error. To do a long shape
// in parts, give a box of a few rows at a time: the parts are exactly the whole. `transform` may be
// NULL. The stroke is made in the path's space, so an uneven transform gives an uneven pen, as in a
// context.
CG_EXTERN bool CGRasterFillPath(CGRasterRef raster, CGPathRef path,
                                const CGAffineTransform *transform, bool evenOdd, CGRasterBox clip,
                                bool antialias, CGRasterSpanFunction function, void *info);
CG_EXTERN bool CGRasterStrokePath(CGRasterRef raster, CGPathRef path,
                                  const CGAffineTransform *transform, const CGRasterStroke *stroke,
                                  CGRasterBox clip, bool antialias, CGRasterSpanFunction function,
                                  void *info);

CF_EXTERN_C_END

#endif
