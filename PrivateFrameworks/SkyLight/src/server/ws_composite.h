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

// Called in the middle of a long drawing, so that its caller can do something short in between: a
// frame can take many times what an input may wait. Nothing that ws_composite was given may change.
struct ws_composite_pause {
    void (*call)(void *context);
    void *context;
};

// Whether the layer draws anything anywhere.
bool ws_layer_draws(const struct ws_layer *layer);

// About what it takes to blend the layer's part on the display, in pixels blended from an image
// of just that size. Not only the pixels count: a narrow part of a large image takes its time
// in the memory it reads. With W by H the part's pixels:
//     H * (32 + P * W) + R * (224 + 16 * L)
// P is 2 when the image is stretched across, else 1. R is how many rows of the image are read,
// at most H: H * image height / drawn height, rounded up. L is how many cache lines of 16 pixels
// are read in each, at most W: 1 + (W * image width / drawn width, rounded up) / 16, rounded down.
// 0 for a layer that draws nothing there.
uint64_t ws_layer_cost(const struct ws_layer *layer, struct ws_rect display, uint32_t scale);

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
// stored without drawing what is under it. When the layers cut each other into too many pieces
// (more than 1024 uncovered, 2048 planned for one damage rectangle, or 2^20 comparisons) the
// picture is made by rows instead (ws_cover.h). The result is the same. A pixel is then still
// stored for one covering layer only, but a see-through layer is painted over its whole part of
// the damage, also where it is hidden. So the pixels stored are never more than the damage and
// what the see-through layers have of it.
//
// `pause`, when not NULL, is called every few ms, also while the drawing is planned.
//
// WS_ERR_INVALID, with the target untouched, when a size, row length, scale or alpha is
// out of range. WS_ERR_NO_MEMORY leaves the target untouched too. `stats` may be NULL.
enum ws_status ws_composite(const struct ws_image *target, struct ws_rect display, uint32_t scale,
                            const struct ws_layer *layers, size_t count,
                            const struct ws_region *damage, uint32_t background,
                            struct ws_composite_stats *stats,
                            const struct ws_composite_pause *pause);

#endif
