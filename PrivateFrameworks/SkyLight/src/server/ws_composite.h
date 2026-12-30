// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// The software compositor: puts window pictures together into one display's buffer. It
// needs no GPU and is the reference for every later backend.

#ifndef WS_COMPOSITE_H
#define WS_COMPOSITE_H

#include "ws_region.h"

// Pixels are 32 bits, 0xAARRGGBB in a little-endian word ("BGRA"), colour already
// multiplied by alpha. Rows are row_bytes apart: at least width * 4 and a multiple of 4.
// `pixels` is a multiple of 4 too.
struct ws_image {
    void *pixels;
    uint32_t width;
    uint32_t height;
    size_t row_bytes;
};

struct ws_layer {
    struct ws_rect bounds; // global points
    struct ws_image image; // read only; pixels NULL draws nothing
    float alpha;           // 0..1
    bool opaque;           // the image's own alpha is ignored and taken as full
};

struct ws_composite_stats {
    uint64_t pixels_written; // target pixels stored, each counted once per store
    uint64_t pixels_blended; // of those, the ones that had to read the target
};

// Draws the damaged part of one display. `display` is its place in global points and
// target is exactly display size times `scale` (1..4) pixels. Pixels outside the damage
// are not touched. Under all layers is `background`, an opaque 0xAARRGGBB. Layers are
// given front to back. An image that is not exactly bounds times scale is stretched by
// taking the nearest pixel: source x = floor((2 * dx + 1) * image width /
// (2 * drawn width)), and the same for y.
//
// Blending, per channel, in the stored (not linear) values, with a = layer alpha as a
// whole number 0..255 rounded to nearest: s' = round(s * a / 255),
// out = s' + round(d * (255 - s'.alpha) / 255), limited to 255. A pixel hidden under a
// fully opaque layer is never read or written for the layers below: its final value is
// stored without drawing what is under it. In a picture cut into more than 1024 uncovered
// pieces, or planned into more than 2048 pieces for one damage rectangle, this saving
// stops and every layer is painted once over the whole rectangle, so that no arrangement
// of windows makes the work explode; the result is the same.
//
// WS_ERR_INVALID, with the target untouched, when a size, row length, scale or alpha is
// out of range. WS_ERR_NO_MEMORY leaves the target untouched too. `stats` may be NULL.
enum ws_status ws_composite(const struct ws_image *target, struct ws_rect display, uint32_t scale,
                            const struct ws_layer *layers, size_t count,
                            const struct ws_region *damage, uint32_t background,
                            struct ws_composite_stats *stats);

#endif
