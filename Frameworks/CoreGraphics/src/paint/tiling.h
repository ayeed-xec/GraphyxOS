// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// Where the cells of a pattern lie on the pixels. Rows count down, as in raster.h.
//
// None of this is measured yet (Docs/spec/CoreGraphics.md, patterns); the choices are
//   - Cells whose sides run along the rows and columns begin on a whole pixel: the left and lower
//     side of the first one goes to the nearest. So two cells that touch leave no seam.
//   - With constant spacing the step becomes the nearest whole number of pixels, at least one, and
//     the cell is stretched by as much. Without distortion the cell keeps its size, and each one
//     goes to the nearest pixel, so that the space between them differs by one pixel.
//   - Turned cells are neither moved nor stretched, whatever the tiling.
//   - Of turned cells less than a pixel apart only every n-th is drawn, n times as large.

#ifndef PAINT_TILING_H
#define PAINT_TILING_H

#include "../geometry/affine.h"

struct tiling {
    struct affine cell;      // from the cell's space to rows and columns, for the cell 0, 0
    struct box bounds;       // of that cell, in rows and columns
    bool straight;           // every cell is that one moved by whole pixels
    bool constant;           // straight, and all steps are `across.x` and `up.y`, which are whole
    struct point across, up; // the steps; when straight, along x and along y, and positive
};

// `m` goes from the cell's space to rows and columns. False when there is nothing to paint: a
// number that is not finite or beyond 1e12 pixels, a step of 0, a matrix without an inverse, or a
// cell without an area.
bool tiling_make(struct tiling *tiling, const struct affine *m, struct box bounds, double x_step,
                 double y_step, bool distort);

// How far the cell i, j is from the cell 0, 0.
struct point tiling_offset(const struct tiling *tiling, int64_t i, int64_t j);

// i0 <= i < i1, j0 <= j < j1.
struct tile_range {
    int64_t i0, j0, i1, j1;
};
// Cells that can touch `box`; all that do are among them. False when there are more than `most`.
bool tiling_range(const struct tiling *tiling, struct pixel_box box, int64_t most,
                  struct tile_range *range);

#endif
