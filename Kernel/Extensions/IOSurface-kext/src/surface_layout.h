// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// Where the pixels of a surface are (Docs/design/IOSURFACE.md): from what was asked for to rows,
// planes and a size. The same file in the kernel and in the test on a host.

#ifndef SURFACE_LAYOUT_H
#define SURFACE_LAYOUT_H

#include <stdbool.h>
#include <stdint.h>

#define SURFACE_SIDE_MAX 16384u
#define SURFACE_ROW_MAX 32768u
#define SURFACE_ELEMENT_MAX 256u // sides in pixels, and bytes
#define SURFACE_PLANES_MAX 4u
#define SURFACE_ROW_ALIGN 128u // of a row length that we choose, and of where a plane begins
#define SURFACE_PAGE 16384u    // the memory comes in these, on every architecture
#define SURFACE_BYTES_MAX (UINT64_C(1) << 32)

// 0 in a field that was not asked for. An element is what cannot be cut: a pixel, or the block of
// pixels of a format that packs several.
struct surface_plane {
    uint64_t width, height; // pixels
    uint64_t element_width, element_height;
    uint64_t element_bytes;
    uint64_t row_bytes;
    uint64_t offset;
    uint64_t size;
};

struct surface_request {
    struct surface_plane whole;
    uint64_t bytes;       // of the memory
    uint32_t plane_count; // 0: the whole is one picture
    bool offsets_given;   // each plane's `offset` was asked for, 0 as well
    struct surface_plane planes[SURFACE_PLANES_MAX];
};

struct surface_layout {
    struct surface_plane whole; // with planes, it has the first one's rows
    uint64_t bytes;             // whole pages
    uint32_t plane_count;
    struct surface_plane planes[SURFACE_PLANES_MAX];
};

// Nothing that is asked for is changed: false when it cannot be, with `out` untouched. Every
// element of every plane is inside `bytes`. Planes may lie over each other if they were asked to.
bool surface_layout_make(const struct surface_request *request, struct surface_layout *out);

#endif
