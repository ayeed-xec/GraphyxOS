// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

#include "ws_region.h"

#include <stdlib.h>
#include <string.h>

void ws_region_free(struct ws_region *region)
{
    free(region->rects);
    memset(region, 0, sizeof(*region));
}

void ws_region_clear(struct ws_region *region)
{
    region->count = 0;
}

static enum ws_status reserve(struct ws_region *region, size_t need)
{
    if (need <= region->capacity)
        return WS_OK;
    size_t capacity = region->capacity ? region->capacity : 8;
    while (capacity < need) {
        if (capacity > SIZE_MAX / 2 / sizeof(struct ws_rect))
            return WS_ERR_NO_MEMORY;
        capacity *= 2;
    }
    struct ws_rect *rects = realloc(region->rects, capacity * sizeof(*rects));
    if (rects == NULL)
        return WS_ERR_NO_MEMORY;
    region->rects = rects;
    region->capacity = capacity;
    return WS_OK;
}

// Writes the parts of `from` outside `cut`, at most four, and returns how many.
static size_t outside(struct ws_rect from, struct ws_rect cut, struct ws_rect parts[4])
{
    struct ws_rect common = ws_rect_intersect(from, cut);
    if (ws_rect_empty(common)) {
        parts[0] = from;
        return 1;
    }
    size_t n = 0;
    int32_t from_right = from.x + from.width;
    int32_t from_bottom = from.y + from.height;
    int32_t right = common.x + common.width;
    int32_t bottom = common.y + common.height;
    if (common.y > from.y)
        parts[n++] = (struct ws_rect){from.x, from.y, from.width, common.y - from.y};
    if (bottom < from_bottom)
        parts[n++] = (struct ws_rect){from.x, bottom, from.width, from_bottom - bottom};
    if (common.x > from.x)
        parts[n++] = (struct ws_rect){from.x, common.y, common.x - from.x, common.height};
    if (right < from_right)
        parts[n++] = (struct ws_rect){right, common.y, from_right - right, common.height};
    return n;
}

// Room for the worst case is reserved first, so a failure changes nothing.
static enum ws_status cut_out(struct ws_region *region, struct ws_rect rect, size_t extra)
{
    size_t count = region->count;
    if (count > (SIZE_MAX - extra) / 4)
        return WS_ERR_NO_MEMORY;
    enum ws_status status = reserve(region, count * 4 + extra);
    if (status != WS_OK)
        return status;
    size_t kept = 0;
    size_t end = count;
    for (size_t i = 0; i < count; i++) {
        struct ws_rect parts[4];
        size_t n = outside(region->rects[i], rect, parts);
        if (n > 0)
            region->rects[kept++] = parts[0];
        for (size_t p = 1; p < n; p++)
            region->rects[end++] = parts[p];
    }
    memmove(region->rects + kept, region->rects + count, (end - count) * sizeof(*region->rects));
    region->count = kept + (end - count);
    return WS_OK;
}

enum ws_status ws_region_subtract(struct ws_region *region, struct ws_rect rect)
{
    if (ws_rect_empty(rect) || region->count == 0)
        return WS_OK;
    return cut_out(region, rect, 0);
}

// Rectangles never overlap, so the common areas add up to the covered part.
static bool rect_covered(const struct ws_region *region, struct ws_rect rect)
{
    uint64_t want = (uint64_t)rect.width * (uint64_t)rect.height;
    uint64_t have = 0;
    for (size_t i = 0; i < region->count; i++) {
        struct ws_rect common = ws_rect_intersect(region->rects[i], rect);
        if (!ws_rect_empty(common))
            have += (uint64_t)common.width * (uint64_t)common.height;
    }
    return have == want;
}

enum ws_status ws_region_add(struct ws_region *region, struct ws_rect rect)
{
    if (ws_rect_empty(rect) || rect_covered(region, rect))
        return WS_OK;
    enum ws_status status = cut_out(region, rect, 1);
    if (status != WS_OK)
        return status;
    region->rects[region->count++] = rect;
    return WS_OK;
}

enum ws_status ws_region_intersect(struct ws_region *region, struct ws_rect rect)
{
    size_t kept = 0;
    for (size_t i = 0; i < region->count; i++) {
        struct ws_rect common = ws_rect_intersect(region->rects[i], rect);
        if (!ws_rect_empty(common))
            region->rects[kept++] = common;
    }
    region->count = kept;
    return WS_OK;
}

enum ws_status ws_region_copy(struct ws_region *to, const struct ws_region *from)
{
    if (to == from)
        return WS_OK;
    enum ws_status status = reserve(to, from->count);
    if (status != WS_OK)
        return status;
    if (from->count > 0)
        memcpy(to->rects, from->rects, from->count * sizeof(*to->rects));
    to->count = from->count;
    return WS_OK;
}

bool ws_region_contains(const struct ws_region *region, int32_t x, int32_t y)
{
    for (size_t i = 0; i < region->count; i++) {
        if (ws_rect_contains(region->rects[i], x, y))
            return true;
    }
    return false;
}

uint64_t ws_region_area(const struct ws_region *region)
{
    uint64_t area = 0;
    for (size_t i = 0; i < region->count; i++)
        area += (uint64_t)region->rects[i].width * (uint64_t)region->rects[i].height;
    return area;
}

struct ws_rect ws_region_bounds(const struct ws_region *region)
{
    if (region->count == 0)
        return (struct ws_rect){0, 0, 0, 0};
    int32_t left = INT32_MAX;
    int32_t top = INT32_MAX;
    int32_t right = INT32_MIN;
    int32_t bottom = INT32_MIN;
    for (size_t i = 0; i < region->count; i++) {
        struct ws_rect r = region->rects[i];
        left = r.x < left ? r.x : left;
        top = r.y < top ? r.y : top;
        right = r.x + r.width > right ? r.x + r.width : right;
        bottom = r.y + r.height > bottom ? r.y + r.height : bottom;
    }
    return (struct ws_rect){left, top, right - left, bottom - top};
}

void ws_region_simplify(struct ws_region *region, size_t most)
{
    if (region->count <= most || region->count < 2)
        return;
    region->rects[0] = ws_region_bounds(region);
    region->count = 1;
}
