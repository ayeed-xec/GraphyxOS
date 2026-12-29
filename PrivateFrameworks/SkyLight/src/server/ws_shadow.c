// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

#include "ws_shadow.h"

#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

enum {
    TILE_TOP_LEFT,
    TILE_TOP_RIGHT,
    TILE_BOTTOM_LEFT,
    TILE_BOTTOM_RIGHT,
    TILE_TOP,
    TILE_BOTTOM,
    TILE_LEFT,
    TILE_RIGHT,
};

// All pictures live in one allocation, so freeing the shadow frees every tile.
static uint32_t *set_tile(struct ws_image *image, uint32_t *at, uint32_t width, uint32_t height)
{
    image->pixels = at;
    image->width = width;
    image->height = height;
    image->row_bytes = (size_t)width * sizeof(uint32_t);
    return at + (size_t)width * height;
}

// Fixed-iteration square root keeps the shadow free of the maths library and of any
// rounding that depends on the processor's square root instruction.
static double root(double value)
{
    if (value <= 0.0)
        return 0.0;
    double x = value < 1.0 ? 1.0 : value;
    for (int i = 0; i < 16; i++)
        x = 0.5 * (x + value / x);
    return x;
}

// A black pixel's alpha, stronger near the window and clear at the margin.
static uint32_t alpha_at(double d)
{
    if (d >= (double)WS_SHADOW_MARGIN)
        return 0;
    double t = 1.0 - d / (double)WS_SHADOW_MARGIN;
    return (uint32_t)(90.0 * t * t + 0.5);
}

static void fill_edge(uint32_t *pixels, uint32_t length, uint32_t scale, bool inner_first)
{
    double step = 1.0 / (double)scale;
    for (uint32_t i = 0; i < length; i++) {
        double offset =
            inner_first ? (double)i + 0.5 : (double)(length - 1u - i) + 0.5;
        uint32_t alpha = alpha_at(offset * step);
        pixels[i] = alpha << 24;
    }
}

static void fill_corner(uint32_t *pixels, uint32_t side, uint32_t scale, bool inner_left,
                        bool inner_top)
{
    double step = 1.0 / (double)scale;
    for (uint32_t y = 0; y < side; y++) {
        double dy = inner_top ? (double)y + 0.5 : (double)(side - 1u - y) + 0.5;
        dy *= step;
        for (uint32_t x = 0; x < side; x++) {
            double dx = inner_left ? (double)x + 0.5 : (double)(side - 1u - x) + 0.5;
            dx *= step;
            uint32_t alpha = alpha_at(root(dx * dx + dy * dy));
            pixels[(size_t)y * side + x] = alpha << 24;
        }
    }
}

enum ws_status ws_shadow_init(struct ws_shadow *shadow, uint32_t scale)
{
    memset(shadow, 0, sizeof(*shadow));
    if (scale < 1u || scale > 4u)
        return WS_ERR_INVALID;
    uint32_t margin = (uint32_t)WS_SHADOW_MARGIN * scale;
    size_t corner_pixels = (size_t)margin * margin;
    size_t edge_pixels = margin;
    size_t total = 4u * corner_pixels + 4u * edge_pixels;
    if (total > SIZE_MAX / sizeof(uint32_t))
        return WS_ERR_NO_MEMORY;
    uint32_t *pixels = malloc(total * sizeof(*pixels));
    if (pixels == NULL)
        return WS_ERR_NO_MEMORY;
    shadow->memory = pixels;
    shadow->scale = scale;
    uint32_t *at = pixels;
    at = set_tile(&shadow->tiles[TILE_TOP_LEFT], at, margin, margin);
    at = set_tile(&shadow->tiles[TILE_TOP_RIGHT], at, margin, margin);
    at = set_tile(&shadow->tiles[TILE_BOTTOM_LEFT], at, margin, margin);
    at = set_tile(&shadow->tiles[TILE_BOTTOM_RIGHT], at, margin, margin);
    at = set_tile(&shadow->tiles[TILE_TOP], at, 1u, margin);
    at = set_tile(&shadow->tiles[TILE_BOTTOM], at, 1u, margin);
    at = set_tile(&shadow->tiles[TILE_LEFT], at, margin, 1u);
    at = set_tile(&shadow->tiles[TILE_RIGHT], at, margin, 1u);
    (void)at;
    fill_corner(shadow->tiles[TILE_TOP_LEFT].pixels, margin, scale, false, false);
    fill_corner(shadow->tiles[TILE_TOP_RIGHT].pixels, margin, scale, true, false);
    fill_corner(shadow->tiles[TILE_BOTTOM_LEFT].pixels, margin, scale, false, true);
    fill_corner(shadow->tiles[TILE_BOTTOM_RIGHT].pixels, margin, scale, true, true);
    fill_edge(shadow->tiles[TILE_TOP].pixels, margin, scale, false);
    fill_edge(shadow->tiles[TILE_BOTTOM].pixels, margin, scale, true);
    fill_edge(shadow->tiles[TILE_LEFT].pixels, margin, scale, false);
    fill_edge(shadow->tiles[TILE_RIGHT].pixels, margin, scale, true);
    return WS_OK;
}

void ws_shadow_free(struct ws_shadow *shadow)
{
    free(shadow->memory);
    memset(shadow, 0, sizeof(*shadow));
}

static bool make_rect(int64_t x, int64_t y, int64_t width, int64_t height, struct ws_rect *out)
{
    if (x < -WS_COORD_MAX || x > WS_COORD_MAX || y < -WS_COORD_MAX || y > WS_COORD_MAX ||
        width < 0 || width > WS_SIZE_MAX || height < 0 || height > WS_SIZE_MAX)
        return false;
    *out = (struct ws_rect){(int32_t)x, (int32_t)y, (int32_t)width, (int32_t)height};
    return true;
}

size_t ws_shadow_layers(const struct ws_shadow *shadow, struct ws_rect bounds, float alpha,
                        struct ws_layer out[WS_SHADOW_LAYERS])
{
    if (shadow == NULL || shadow->memory == NULL)
        return 0;
    int64_t margin = WS_SHADOW_MARGIN;
    if ((int64_t)bounds.width < 2 * margin || (int64_t)bounds.height < 2 * margin)
        return 0;
    int64_t left = (int64_t)bounds.x - margin;
    int64_t top = (int64_t)bounds.y - margin;
    int64_t right = (int64_t)bounds.x + bounds.width;
    int64_t bottom = (int64_t)bounds.y + bounds.height;
    struct ws_rect rects[WS_SHADOW_LAYERS];
    bool ok = make_rect(left, top, margin, margin, &rects[TILE_TOP_LEFT]) &&
              make_rect(right, top, margin, margin, &rects[TILE_TOP_RIGHT]) &&
              make_rect(left, bottom, margin, margin, &rects[TILE_BOTTOM_LEFT]) &&
              make_rect(right, bottom, margin, margin, &rects[TILE_BOTTOM_RIGHT]) &&
              make_rect(bounds.x, top, bounds.width, margin, &rects[TILE_TOP]) &&
              make_rect(bounds.x, bottom, bounds.width, margin, &rects[TILE_BOTTOM]) &&
              make_rect(left, bounds.y, margin, bounds.height, &rects[TILE_LEFT]) &&
              make_rect(right, bounds.y, margin, bounds.height, &rects[TILE_RIGHT]);
    if (!ok)
        return 0;
    for (size_t i = 0; i < WS_SHADOW_LAYERS; i++) {
        out[i].bounds = rects[i];
        out[i].image = shadow->tiles[i];
        out[i].alpha = alpha;
        out[i].opaque = false;
    }
    return WS_SHADOW_LAYERS;
}
