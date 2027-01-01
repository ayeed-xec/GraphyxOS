// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// Strokes at most one pixel wide: centre lines in device space in, spans of coverage out.
//
// macOS does not fill the outline of such a stroke (coregraphics/stroke:line, diagonal-w1). Each
// line is a parallelogram one pixel wide that is cut along the axis it runs less along, so caps
// and joins have no part in it, and a narrower pen paints the same pixels more weakly
// (coregraphics/stroke:replace, diagonal-w0.5). Device space here has y down, as in raster.h, and
// the rules for spans, for the clip box and for threads are the ones there.

#ifndef RASTER_THIN_H
#define RASTER_THIN_H

#include "raster.h"

enum {
    // Lines of one stroke that are kept: those that touch the clip box. 512 MB.
    THIN_MAX_LINES = 1 << 23,
};

// Coverage. A line that runs more along x has one piece for each column, the others one for each
// row. What follows is for columns and in 256ths.
//   - The piece is the parallelogram's part in the whole column, also where the line starts or
//     ends inside of it. It has the height of the parallelogram without the fraction.
//   - How far the parallelogram's corners reach beyond the pixel of its middle is taken without the
//     fraction too. Pixels above and below that one have the area those corners give, rounded
//     down. The pixel of the middle has the rest of the height.
//   - All are multiplied by the part of the column that the line is in, in 256ths, rounded down.
//     Where the pen is narrower than a pixel at right angles to the line, they are multiplied by
//     its width in 255ths, to the nearest and down from a half, and divided by 256.
//   - Lines of one subpath add up, to at most 255. Subpaths are united as independent coverages:
//     a + b - a b / 255.
// A stroke that is one line along an axis and one pixel wide is a rectangle as raster_rect paints
// it instead.
// Without anti-aliasing a line paints one pixel for each column whose middle it passes: the one
// that it is in there, and between two the one to the right or above.
struct thin;

struct thin *thin_create(void); // NULL without memory
void thin_destroy(struct thin *thin);

// True when a pen of `width`, mapped by `m`, is at most one pixel wide in every direction. False
// for a width of 0 and for a matrix without an inverse.
bool thin_applies(const struct affine *m, double width);

// Starts a stroke, for which thin_applies: forgets the last one. Nothing outside `clip` will be
// reported. False when the box is beyond RASTER_MAX_SIZE.
bool thin_begin(struct thin *thin, const struct affine *m, double width, struct pixel_box clip,
                bool antialias);
// Takes the centre lines, mapped by `m`; its `cubic` is NULL. A line with an end that is not
// finite is left out.
struct path_sink thin_sink(struct thin *thin);
// Reports the stroke; it may be called again. False without memory or with more than
// THIN_MAX_LINES lines; then nothing was reported.
bool thin_sweep(struct thin *thin, span_function function, void *context);

#endif
