// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

#include "surface_layout.h"

static uint64_t round_up(uint64_t value, uint64_t to)
{
    return (value + to - 1) / to * to;
}

static bool element_make(uint64_t *value)
{
    *value = *value == 0 ? 1 : *value;
    return *value <= SURFACE_ELEMENT_MAX;
}

// Everything but where it is. Nothing here comes near the end of a uint64_t: the limits are checked
// before anything is multiplied.
static bool plane_make(struct surface_plane *plane)
{
    if (plane->width == 0 || plane->width > SURFACE_SIDE_MAX || plane->height == 0 ||
        plane->height > SURFACE_SIDE_MAX || !element_make(&plane->element_width) ||
        !element_make(&plane->element_height) || !element_make(&plane->element_bytes))
        return false;
    const uint64_t across = round_up(plane->width, plane->element_width) / plane->element_width;
    const uint64_t down = round_up(plane->height, plane->element_height) / plane->element_height;
    const uint64_t tight = across * plane->element_bytes;
    if (plane->row_bytes == 0)
        plane->row_bytes = round_up(tight, SURFACE_ROW_ALIGN);
    if (plane->row_bytes < tight || plane->row_bytes > SURFACE_ROW_MAX)
        return false;
    const uint64_t size = plane->row_bytes * down;
    if (plane->size == 0)
        plane->size = size;
    return plane->size >= size && plane->size <= SURFACE_BYTES_MAX;
}

bool surface_layout_make(const struct surface_request *request, struct surface_layout *out)
{
    struct surface_layout layout = {.whole = request->whole, .plane_count = request->plane_count};
    uint64_t end = 0;

    if (request->plane_count > SURFACE_PLANES_MAX)
        return false;
    for (uint32_t i = 0; i < request->plane_count; i++) {
        struct surface_plane *plane = &layout.planes[i];
        *plane = request->planes[i];
        if (!plane_make(plane))
            return false;
        if (!request->offsets_given)
            plane->offset = round_up(end, SURFACE_ROW_ALIGN);
        if (plane->offset > SURFACE_BYTES_MAX - plane->size)
            return false;
        end = plane->offset + plane->size > end ? plane->offset + plane->size : end;
    }
    if (request->plane_count > 0) {
        struct surface_plane *whole = &layout.whole;
        if (whole->width == 0 || whole->width > SURFACE_SIDE_MAX || whole->height == 0 ||
            whole->height > SURFACE_SIDE_MAX)
            return false;
        const struct surface_plane sides = *whole;
        *whole = layout.planes[0];
        whole->width = sides.width;
        whole->height = sides.height;
    }
    else {
        if (!plane_make(&layout.whole) ||
            layout.whole.offset > SURFACE_BYTES_MAX - layout.whole.size)
            return false;
        end = layout.whole.offset + layout.whole.size;
    }
    if (request->bytes != 0 && (request->bytes < end || request->bytes > SURFACE_BYTES_MAX))
        return false;
    layout.bytes = round_up(request->bytes != 0 ? request->bytes : end, SURFACE_PAGE);
    if (layout.bytes > SURFACE_BYTES_MAX)
        return false;
    *out = layout;
    return true;
}
