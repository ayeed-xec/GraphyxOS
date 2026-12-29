// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// Window shadows, as small pictures the compositor stretches. A shadow lies outside its
// window's bounds and is drawn just behind it, so the window's owner never sees it.

#ifndef WS_SHADOW_H
#define WS_SHADOW_H

#include "ws_composite.h"

// Four corner pictures and four edge pictures for one display scale. They depend on
// nothing but the scale, so one set serves every window.
#define WS_SHADOW_LAYERS 8u
struct ws_shadow {
    uint32_t scale;
    struct ws_image tiles[WS_SHADOW_LAYERS];
    void *memory;
};

// scale is 1..4, else WS_ERR_INVALID; after a failure ws_shadow_free is harmless. The shadow
// is black and the same on all sides. From the window outward it never gets stronger; at the
// window it is not clear, and in the outermost pixel, WS_SHADOW_MARGIN points out, it is. An
// edge is one pixel along its side, so the shadow keeps its strength up to the corner.
enum ws_status ws_shadow_init(struct ws_shadow *shadow, uint32_t scale);
void ws_shadow_free(struct ws_shadow *shadow);

// Writes the layers for a window, all of them outside its bounds, and returns how many:
// WS_SHADOW_LAYERS, or 0 for a window with a side shorter than 2 * WS_SHADOW_MARGIN or when
// a layer's bounds would fail ws_rect_valid. `alpha` is the window's. The layers may be given
// to the compositor in any order, directly after the window's own. No pixel lies in two.
size_t ws_shadow_layers(const struct ws_shadow *shadow, struct ws_rect bounds, float alpha,
                        struct ws_layer out[WS_SHADOW_LAYERS]);

#endif
