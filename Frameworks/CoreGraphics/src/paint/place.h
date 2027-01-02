// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// Where a pixel lies along a gradient: 0 at its start, 1 at its end. Linear, between two circles
// (ISO 32000-1, 8.7.4.5.3 and 8.7.4.5.4) and around a point.
//
// The place is that of the pixel's middle, as on macOS (coregraphics/speed:gradient-radial). A
// pixel's place depends on its row and column alone, never on the span it is asked with, so that
// a clip or a part of a picture gives the same bytes as the whole.

#ifndef PAINT_PLACE_H
#define PAINT_PLACE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "../geometry/affine.h"

enum place_kind { PLACE_LINEAR, PLACE_CIRCLES, PLACE_AROUND };

struct place {
    enum place_kind kind;
    bool before, after; // whether the end colours go on outside
    double length;      // in pixels, which decides how many colours there are (ramp_size)
    // Linear: the place is ax x + ay y + a0 for the middle of column x and row y.
    // Around: the same in turns with the angle of (ax x + ay y + a0, bx x + by y + b0).
    // Circles: that vector goes from the middle of the first circle to the pixel. All lengths are
    // in a unit that makes the largest of them about 1.
    double ax, ay, a0, bx, by, b0;
    double dx, dy, r0, dr; // from the first circle to the second
    double per_dr;         // 1 / dr
    double square;         // dx^2 + dy^2 - dr^2
    double turn;           // where the first colour is, in turns
};

// Each returns false when there is nothing to paint: a number that is not finite or too large, a
// matrix without an inverse, or two circles that are one point. `matrix` takes the gradient's space
// to columns and rows, where the middle of the first pixel is (0.5, 0.5).
bool place_linear(struct place *place, const struct affine *matrix, struct point start,
                  struct point end, bool before, bool after);
bool place_circles(struct place *place, const struct affine *matrix, struct point start, double r0,
                   struct point end, double r1, bool before, bool after);
// `angle` is where the first colour starts, in radians from the x axis towards the y axis.
bool place_around(struct place *place, const struct affine *matrix, struct point center,
                  double angle);

// What place_row gives for a pixel beyond an end, when the end colours go on there.
#define PLACE_BEFORE (-1.0)
#define PLACE_AFTER 2.0

// The places of `count` pixels of row y from column x on: 0 to 1, one of the two above, or NaN
// for a pixel that has no colour.
void place_row(const struct place *place, int32_t y, int32_t x, size_t count, double *places);
// The same bytes without what only some processors have.
void place_row_plain(const struct place *place, int32_t y, int32_t x, size_t count, double *places);

// The colours of those pixels in a ramp of `size`: ramp_step of the place, the first one before the
// start and the last one after the end, or -1 for none.
void place_steps(const struct place *place, int32_t y, int32_t x, size_t count, size_t size,
                 int32_t *steps);
void place_steps_plain(const struct place *place, int32_t y, int32_t x, size_t count, size_t size,
                       int32_t *steps);

#endif
