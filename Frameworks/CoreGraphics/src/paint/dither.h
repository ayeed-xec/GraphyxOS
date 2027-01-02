// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// From 16 bits a channel to 8, with a threshold that differs from pixel to pixel, so that a long
// gradient shows no bands. macOS does that for gradients along a line and between circles with a
// pattern of 16 by 16 pixels that stands still on the surface, one threshold for all channels of
// a pixel (coregraphics/gradient). The numbers here are our own, so a byte can be one step from
// macOS's.

#ifndef PAINT_DITHER_H
#define PAINT_DITHER_H

#include <stddef.h>
#include <stdint.h>

enum {
    DITHER_SIDE = 16,
    DITHER_ONE = 255 * 256, // what becomes 255 with every threshold; 0 becomes 0
    DITHER_NEAREST = 128,   // the threshold that rounds to the nearest
};

extern const uint8_t dither_matrix[DITHER_SIDE][DITHER_SIDE];
extern const uint8_t dither_none[DITHER_SIDE]; // DITHER_NEAREST in every column

// `value` is at most DITHER_ONE.
static inline uint8_t dither_byte(uint16_t value, uint8_t threshold)
{
    return (uint8_t)((value + threshold) >> 8);
}

// The same for `count` pixels of four channels, the first in column x of a row that has these
// DITHER_SIDE thresholds.
void dither_pixels(const uint16_t *values, const uint8_t *thresholds, int32_t x, size_t count,
                   uint8_t *pixels);
// The same bytes without what only some processors have.
void dither_pixels_plain(const uint16_t *values, const uint8_t *thresholds, int32_t x, size_t count,
                         uint8_t *pixels);

#endif
