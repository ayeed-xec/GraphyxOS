// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// A set of points kept as rectangles that never overlap. Used for damage (what must be
// drawn again) and for visibility (what is not covered). A region that is all zero is
// empty and ready for use. Every rectangle given must pass ws_rect_valid. The rectangles in
// a region, and its bounds, need not: they can be larger or lie further out, but their edges
// always fit in 32 bits.

#ifndef WS_REGION_H
#define WS_REGION_H

#include "../shared/ws_types.h"

struct ws_region {
    struct ws_rect *rects;
    size_t count;
    size_t capacity;
};

void ws_region_free(struct ws_region *region); // leaves it empty and usable
void ws_region_clear(struct ws_region *region);

// These return WS_OK, or WS_ERR_NO_MEMORY with the region as it was. Taking away can need
// memory too, since one rectangle can become four.
enum ws_status ws_region_add(struct ws_region *region, struct ws_rect rect);
enum ws_status ws_region_subtract(struct ws_region *region, struct ws_rect rect);
enum ws_status ws_region_intersect(struct ws_region *region, struct ws_rect rect);
enum ws_status ws_region_copy(struct ws_region *to, const struct ws_region *from);

bool ws_region_contains(const struct ws_region *region, int32_t x, int32_t y);
uint64_t ws_region_area(const struct ws_region *region);
struct ws_rect ws_region_bounds(const struct ws_region *region); // all zero when empty

// Replaces the region by its bounds when it has more than `most` rectangles. The result
// covers at least what it covered before, so it is safe for damage and wrong for
// visibility.
void ws_region_simplify(struct ws_region *region, size_t most);

#endif
