// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// Strokes at most one pixel wide: centre lines in device space in, spans of coverage out.
//
// macOS does not fill the outline of such a stroke (coregraphics/stroke:line, diagonal-w1, and
// coregraphics/hairline). Each line is a parallelogram one pixel wide that is cut along the axis it
// runs less along, so joins have no part in it, and a narrower pen paints the same pixels more
// weakly. Device space here has y down, as in raster.h, and the rules for spans, for the clip box
// and for threads are the ones there.

#ifndef RASTER_THIN_H
#define RASTER_THIN_H

#include "raster.h"

enum {
    // Lines of one stroke that are kept: those that touch the clip box. 512 MB.
    THIN_MAX_LINES = 1 << 23,
};

// Coverage. A line that runs more along x has one piece for each column, the others one for each
// row; the same both ways in single precision counts as the others. What follows is for columns
// and in 256ths.
//   - The piece is the parallelogram's part in the whole column, also where the line starts or
//     ends inside of it. It has the height of the parallelogram without the fraction.
//   - How far the parallelogram's corners reach beyond the pixel of its middle is taken without the
//     fraction too. Pixels above and below that one have the area those corners give, rounded
//     down. The pixel of the middle has the rest of the height.
//   - All are multiplied by the part of the column that the line is in, in 256ths, rounded down,
//     and then by the pen's width, in 65536ths, rounded down.
//   - A line that goes on from the end of one that ran more along the other axis starts half a
//     pixel earlier, when neither is along an axis.
//   - Each line goes over what the ones before left: in its first and its last column the coverages
//     add up, to at most 255. Between them a pixel gets the larger of the two and a quarter of the
//     other. Subpaths make no difference.
//   - Nothing is painted half a pen or further outside the box of all the centre lines.
// A line shorter than 3/4 pixel paints more than that. How much is a fit to what was measured.
// A stroke that is one line along an axis is a rectangle instead, which round and square caps make
// longer by half the pen at both ends. One point with such caps is a square; points beside anything
// else paint nothing, which is not measured. Of each pixel a rectangle has (the upper edge in
// 256ths, rounded up) - 1 - (the lower edge, rounded down), in both directions, and their product
// over 255. Without anti-aliasing a line paints one pixel for each column that it touches, at the
// column's middle: the one that it is in there, and between two the one to the right or above.
struct thin;

struct thin *thin_create(void); // NULL without memory
void thin_destroy(struct thin *thin);

// True when a pen of `width`, mapped by `m`, is a circle at most one pixel wide. False for a width
// of 0, and for a matrix that makes the pen an ellipse: macOS fills the outline then, however
// narrow.
bool thin_applies(const struct affine *m, double width);

struct thin_pen {
    double width;
    double share; // of the line that paints, the rest is gaps too fine to see: path_stroke_share
    bool caps;    // round or square
};

// Starts a stroke, for which thin_applies: forgets the last one. Nothing outside `clip` will be
// reported. False when the box is beyond RASTER_MAX_SIZE.
bool thin_begin(struct thin *thin, const struct affine *m, const struct thin_pen *pen,
                struct pixel_box clip, bool antialias);
// Takes the centre lines, mapped by `m`; its `cubic` is NULL. A line with an end that is not
// finite is left out. A subpath of one point comes as a line to that point.
struct path_sink thin_sink(struct thin *thin);
// Reports the stroke; it may be called again. False without memory or with more than
// THIN_MAX_LINES lines; then nothing was reported.
bool thin_sweep(struct thin *thin, span_function function, void *context);

#endif
