// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

#include "ws_scene.h"

#include <float.h>
#include <stdlib.h>
#include <string.h>

#define WS_WINDOW_NUMBER_MAX 0xffffffu
#define WS_COVER_LIMIT 1024u
#define WS_DAMAGE_LIMIT 64u

struct scene_window {
    struct ws_window window;
    bool reported;
};

struct release_report {
    ws_client_id client;
    uint32_t surface;
};

struct candidate {
    ws_client_id client;
    uint32_t surface;
};

struct ws_scene {
    uint32_t epoch;
    uint32_t next_count; // low part of the next number this epoch gives out
    struct scene_window *windows;
    size_t window_count;
    size_t window_capacity;
    ws_window_id *order; // remembered places, front to back
    size_t order_count;
    size_t order_capacity;
    ws_window_id *shown; // `order` sorted by level, highest first
    size_t shown_capacity;
    struct ws_rect displays[WS_DISPLAYS_MAX];
    size_t display_count;
    struct ws_region damage;
    bool damage_all; // all of every display is dirty; needs no region memory
    struct release_report *released;
    size_t release_count;
    size_t release_capacity;
};

static size_t find_index(const struct ws_scene *scene, ws_window_id id)
{
    for (size_t i = 0; i < scene->window_count; i++) {
        if (scene->windows[i].window.id == id)
            return i;
    }
    return SIZE_MAX;
}

static void scene_free_arrays(struct ws_scene *scene)
{
    free(scene->windows);
    free(scene->order);
    free(scene->shown);
    ws_region_free(&scene->damage);
    free(scene->released);
    memset(scene, 0, sizeof(*scene));
}

static void scene_take(struct ws_scene *scene, struct ws_scene *from)
{
    free(scene->windows);
    free(scene->order);
    free(scene->shown);
    ws_region_free(&scene->damage);
    free(scene->released);
    *scene = *from;
}

static bool scene_clone(const struct ws_scene *src, struct ws_scene *dst)
{
    memset(dst, 0, sizeof(*dst));
    dst->epoch = src->epoch;
    dst->next_count = src->next_count;
    memcpy(dst->displays, src->displays, sizeof(dst->displays));
    dst->display_count = src->display_count;
    dst->damage_all = src->damage_all;
    if (src->window_count > 0) {
        size_t bytes = src->window_count * sizeof(*dst->windows);
        dst->windows = malloc(bytes);
        if (dst->windows == NULL)
            goto fail;
        memcpy(dst->windows, src->windows, bytes);
        dst->window_count = src->window_count;
        dst->window_capacity = src->window_count;
    }
    if (src->order_count > 0) {
        size_t bytes = src->order_count * sizeof(*dst->order);
        dst->order = malloc(bytes);
        if (dst->order == NULL)
            goto fail;
        memcpy(dst->order, src->order, bytes);
        dst->order_count = src->order_count;
        dst->order_capacity = src->order_count;
        dst->shown = malloc(src->order_count * sizeof(*dst->shown));
        if (dst->shown == NULL)
            goto fail;
        memcpy(dst->shown, src->shown, bytes);
        dst->shown_capacity = src->order_count;
    }
    if (ws_region_copy(&dst->damage, &src->damage) != WS_OK)
        goto fail;
    if (src->release_capacity > 0) {
        size_t bytes = src->release_capacity * sizeof(*dst->released);
        dst->released = malloc(bytes);
        if (dst->released == NULL)
            goto fail;
        dst->release_capacity = src->release_capacity;
        dst->release_count = src->release_count;
        if (src->release_count > 0) {
            memcpy(dst->released, src->released,
                   src->release_count * sizeof(*dst->released));
        }
    }
    return true;
fail:
    scene_free_arrays(dst);
    return false;
}

static bool reserve_windows(struct ws_scene *scene, size_t need)
{
    if (need <= scene->window_capacity)
        return true;
    size_t capacity = scene->window_capacity ? scene->window_capacity : 8;
    while (capacity < need) {
        if (capacity > SIZE_MAX / 2 / sizeof(*scene->windows))
            return false;
        capacity *= 2;
    }
    struct scene_window *windows = realloc(scene->windows,
                                           capacity * sizeof(*scene->windows));
    if (windows == NULL)
        return false;
    scene->windows = windows;
    scene->window_capacity = capacity;
    return true;
}

static bool reserve_order(struct ws_scene *scene, size_t need)
{
    if (need <= scene->order_capacity)
        return true;
    size_t capacity = scene->order_capacity ? scene->order_capacity : 8;
    while (capacity < need) {
        if (capacity > SIZE_MAX / 2 / sizeof(*scene->order))
            return false;
        capacity *= 2;
    }
    ws_window_id *order = realloc(scene->order, capacity * sizeof(*scene->order));
    if (order == NULL)
        return false;
    scene->order = order;
    scene->order_capacity = capacity;
    return true;
}

static bool reserve_shown(struct ws_scene *scene, size_t need)
{
    if (need <= scene->shown_capacity)
        return true;
    size_t capacity = scene->shown_capacity ? scene->shown_capacity : 8;
    while (capacity < need) {
        if (capacity > SIZE_MAX / 2 / sizeof(*scene->shown))
            return false;
        capacity *= 2;
    }
    ws_window_id *shown = realloc(scene->shown, capacity * sizeof(*scene->shown));
    if (shown == NULL)
        return false;
    scene->shown = shown;
    scene->shown_capacity = capacity;
    return true;
}

static bool reserve_releases(struct ws_scene *scene, size_t need)
{
    if (need <= scene->release_capacity)
        return true;
    size_t capacity = scene->release_capacity ? scene->release_capacity : 8;
    while (capacity < need) {
        if (capacity > SIZE_MAX / 2 / sizeof(*scene->released))
            return false;
        capacity *= 2;
    }
    struct release_report *released = realloc(scene->released,
                                              capacity * sizeof(*scene->released));
    if (released == NULL)
        return false;
    scene->released = released;
    scene->release_capacity = capacity;
    return true;
}

static size_t order_position(const struct ws_scene *scene, ws_window_id id)
{
    for (size_t i = 0; i < scene->order_count; i++) {
        if (scene->order[i] == id)
            return i;
    }
    return SIZE_MAX;
}

static void order_remove_at(struct ws_scene *scene, size_t pos)
{
    if (pos == SIZE_MAX || pos >= scene->order_count)
        return;
    size_t after = scene->order_count - pos - 1;
    if (after > 0)
        memmove(scene->order + pos, scene->order + pos + 1,
                after * sizeof(*scene->order));
    scene->order_count--;
}

static bool order_insert_at(struct ws_scene *scene, size_t pos, ws_window_id id)
{
    if (!reserve_order(scene, scene->order_count + 1))
        return false;
    size_t after = scene->order_count - pos;
    if (after > 0)
        memmove(scene->order + pos + 1, scene->order + pos,
                after * sizeof(*scene->order));
    scene->order[pos] = id;
    scene->order_count++;
    return true;
}

static bool rebuild_shown(struct ws_scene *scene)
{
    if (!reserve_shown(scene, scene->order_count))
        return false;
    if (scene->order_count == 0)
        return true;
    size_t *indices = malloc(scene->order_count * sizeof(*indices));
    if (indices == NULL)
        return false;
    for (size_t i = 0; i < scene->order_count; i++) {
        indices[i] = find_index(scene, scene->order[i]);
        if (indices[i] == SIZE_MAX) {
            free(indices);
            return false;
        }
    }
    for (size_t i = 1; i < scene->order_count; i++) {
        size_t current = indices[i];
        int32_t level = scene->windows[current].window.level;
        size_t j = i;
        while (j > 0 && scene->windows[indices[j - 1]].window.level < level) {
            indices[j] = indices[j - 1];
            j--;
        }
        indices[j] = current;
    }
    for (size_t i = 0; i < scene->order_count; i++)
        scene->shown[i] = scene->windows[indices[i]].window.id;
    free(indices);
    return true;
}

// Called when no memory may be obtained; the shown order is rebuilt in place.
static void rebuild_shown_slow(struct ws_scene *scene)
{
    if (scene->order_count == 0)
        return;
    if (scene->shown_capacity < scene->order_count)
        return;
    memcpy(scene->shown, scene->order, scene->order_count * sizeof(*scene->shown));
    for (size_t i = 1; i < scene->order_count; i++) {
        ws_window_id id = scene->shown[i];
        size_t wi = find_index(scene, id);
        int32_t level = wi == SIZE_MAX ? 0 : scene->windows[wi].window.level;
        size_t j = i;
        while (j > 0) {
            size_t pi = find_index(scene, scene->shown[j - 1]);
            int32_t previous = pi == SIZE_MAX ? 0 : scene->windows[pi].window.level;
            if (previous >= level)
                break;
            scene->shown[j] = scene->shown[j - 1];
            j--;
        }
        scene->shown[j] = id;
    }
}

static bool rect_intersects_any(struct ws_rect rect, const struct ws_rect *displays,
                                size_t count)
{
    if (ws_rect_empty(rect))
        return false;
    for (size_t i = 0; i < count; i++) {
        if (!ws_rect_empty(ws_rect_intersect(rect, displays[i])))
            return true;
    }
    return false;
}

static bool region_hits_rect(const struct ws_region *region, struct ws_rect rect)
{
    if (ws_rect_empty(rect))
        return false;
    for (size_t i = 0; i < region->count; i++) {
        if (!ws_rect_empty(ws_rect_intersect(region->rects[i], rect)))
            return true;
    }
    return false;
}

static enum ws_status damage_add_clipped(struct ws_scene *scene, struct ws_rect rect)
{
    if (scene->damage_all || ws_rect_empty(rect))
        return WS_OK;
    for (size_t i = 0; i < scene->display_count; i++) {
        struct ws_rect common = ws_rect_intersect(rect, scene->displays[i]);
        if (ws_rect_empty(common))
            continue;
        enum ws_status status = ws_region_add(&scene->damage, common);
        if (status != WS_OK)
            return status;
        if (scene->damage.count > WS_DAMAGE_LIMIT)
            ws_region_simplify(&scene->damage, WS_DAMAGE_LIMIT);
    }
    return WS_OK;
}

// The shadow margin can leave the valid range; intersecting with a display first keeps
// every rectangle given to the region valid.
static enum ws_status damage_add_whole(struct ws_scene *scene, struct ws_rect bounds,
                                       bool shadow)
{
    if (scene->damage_all || ws_rect_empty(bounds))
        return WS_OK;
    if (!shadow)
        return damage_add_clipped(scene, bounds);
    int64_t left = (int64_t)bounds.x - WS_SHADOW_MARGIN;
    int64_t top = (int64_t)bounds.y - WS_SHADOW_MARGIN;
    int64_t right = (int64_t)bounds.x + bounds.width + WS_SHADOW_MARGIN;
    int64_t bottom = (int64_t)bounds.y + bounds.height + WS_SHADOW_MARGIN;
    for (size_t i = 0; i < scene->display_count; i++) {
        struct ws_rect display = scene->displays[i];
        int64_t dl = display.x;
        int64_t dt = display.y;
        int64_t dr = (int64_t)display.x + display.width;
        int64_t db = (int64_t)display.y + display.height;
        int64_t l = left > dl ? left : dl;
        int64_t t = top > dt ? top : dt;
        int64_t r = right < dr ? right : dr;
        int64_t b = bottom < db ? bottom : db;
        if (r <= l || b <= t)
            continue;
        struct ws_rect piece = {(int32_t)l, (int32_t)t, (int32_t)(r - l),
                                (int32_t)(b - t)};
        enum ws_status status = ws_region_add(&scene->damage, piece);
        if (status != WS_OK)
            return status;
        if (scene->damage.count > WS_DAMAGE_LIMIT)
            ws_region_simplify(&scene->damage, WS_DAMAGE_LIMIT);
    }
    return WS_OK;
}

static bool compute_visibility(const struct ws_scene *scene,
                               const struct ws_rect *displays, size_t display_count,
                               bool *visible)
{
    for (size_t i = 0; i < scene->window_count; i++)
        visible[i] = false;
    struct ws_region uncovered = {0};
    for (size_t i = 0; i < display_count; i++) {
        if (ws_region_add(&uncovered, displays[i]) != WS_OK) {
            ws_region_free(&uncovered);
            return false;
        }
    }
    bool stopped = false;
    for (size_t k = 0; k < scene->order_count; k++) {
        size_t wi = find_index(scene, scene->shown[k]);
        if (wi == SIZE_MAX) {
            ws_region_free(&uncovered);
            return false;
        }
        const struct ws_window *window = &scene->windows[wi].window;
        if (stopped) {
            visible[wi] = rect_intersects_any(window->bounds, displays,
                                              display_count);
        } else {
            visible[wi] = region_hits_rect(&uncovered, window->bounds);
        }
        bool opaque = (window->flags & WS_WINDOW_OPAQUE) != 0;
        if (!stopped && opaque && window->alpha == 1.0f && window->surface != 0 &&
            !ws_rect_empty(window->bounds)) {
            if (ws_region_subtract(&uncovered, window->bounds) != WS_OK) {
                ws_region_free(&uncovered);
                return false;
            }
            if (uncovered.count > WS_COVER_LIMIT)
                stopped = true;
        }
    }
    ws_region_free(&uncovered);
    return true;
}

static bool visible_without_cover(const struct ws_window *window,
                                  const struct ws_rect *displays, size_t count)
{
    if (!window->on_screen || ws_rect_empty(window->bounds))
        return false;
    return rect_intersects_any(window->bounds, displays, count);
}

static bool surface_in_use(const struct ws_scene *scene, ws_client_id client,
                           uint32_t surface)
{
    for (size_t i = 0; i < scene->window_count; i++) {
        const struct ws_window *window = &scene->windows[i].window;
        if (window->client == client && window->surface == surface)
            return true;
    }
    return false;
}

static size_t nonzero_surface_windows(const struct ws_scene *scene)
{
    size_t count = 0;
    for (size_t i = 0; i < scene->window_count; i++) {
        if (scene->windows[i].window.surface != 0)
            count++;
    }
    return count;
}

// Each set surface keeps room for the report its end may later require.
static bool release_ensure_for_state(struct ws_scene *scene, size_t candidates)
{
    size_t base = scene->release_count;
    if (candidates > SIZE_MAX - base)
        return false;
    base += candidates;
    size_t live = nonzero_surface_windows(scene);
    if (live > SIZE_MAX - base)
        return false;
    return reserve_releases(scene, base + live);
}

static void release_withdraw(struct ws_scene *scene, ws_client_id client,
                             uint32_t surface)
{
    size_t kept = 0;
    for (size_t i = 0; i < scene->release_count; i++) {
        if (scene->released[i].client == client &&
            scene->released[i].surface == surface)
            continue;
        if (kept != i)
            scene->released[kept] = scene->released[i];
        kept++;
    }
    scene->release_count = kept;
}

static void candidate_withdraw(struct candidate *candidates, size_t *count,
                               ws_client_id client, uint32_t surface)
{
    size_t kept = 0;
    for (size_t i = 0; i < *count; i++) {
        if (candidates[i].client == client && candidates[i].surface == surface)
            continue;
        if (kept != i)
            candidates[kept] = candidates[i];
        kept++;
    }
    *count = kept;
}

static void candidate_add(struct candidate *candidates, size_t *count,
                          ws_client_id client, uint32_t surface)
{
    for (size_t i = 0; i < *count; i++) {
        if (candidates[i].client == client && candidates[i].surface == surface)
            return;
    }
    candidates[*count].client = client;
    candidates[*count].surface = surface;
    (*count)++;
}

static bool finalize_releases(struct ws_scene *scene, const struct candidate *candidates,
                              size_t count)
{
    for (size_t i = 0; i < count; i++) {
        ws_client_id client = candidates[i].client;
        uint32_t surface = candidates[i].surface;
        if (surface_in_use(scene, client, surface))
            continue;
        bool already = false;
        for (size_t r = 0; r < scene->release_count; r++) {
            if (scene->released[r].client == client &&
                scene->released[r].surface == surface) {
                already = true;
                break;
            }
        }
        if (already)
            continue;
        if (!reserve_releases(scene, scene->release_count + 1))
            return false;
        scene->released[scene->release_count].client = client;
        scene->released[scene->release_count].surface = surface;
        scene->release_count++;
    }
    return true;
}

static bool op_kind_valid(uint16_t kind)
{
    switch (kind) {
    case WS_OP_SET_BOUNDS:
    case WS_OP_SET_LEVEL:
    case WS_OP_ORDER:
    case WS_OP_SET_ALPHA:
    case WS_OP_SET_FLAGS:
    case WS_OP_SET_SURFACE:
    case WS_OP_DESTROY:
        return true;
    default:
        return false;
    }
}

static bool surface_op_valid(const struct ws_op *op)
{
    uint32_t surface = op->u.contents.surface;
    uint32_t width = op->u.contents.width;
    uint32_t height = op->u.contents.height;
    struct ws_rect damage = op->u.contents.damage;
    if (surface == 0) {
        return width == 0 && height == 0 && damage.x == 0 && damage.y == 0 &&
               damage.width == 0 && damage.height == 0;
    }
    if (width == 0 || height == 0)
        return false;
    if (damage.width < 0 || damage.height < 0)
        return false;
    if (damage.width == 0 || damage.height == 0)
        return true;
    if (damage.x < 0 || damage.y < 0)
        return false;
    int64_t right = (int64_t)damage.x + damage.width;
    int64_t bottom = (int64_t)damage.y + damage.height;
    return right <= (int64_t)width && bottom <= (int64_t)height;
}

enum ws_status ws_scene_set_displays(struct ws_scene *scene, const struct ws_rect *displays,
                                     size_t count)
{
    if (count > WS_DISPLAYS_MAX)
        return WS_ERR_LIMIT;
    if (count > 0 && displays == NULL)
        return WS_ERR_INVALID;
    for (size_t i = 0; i < count; i++) {
        if (!ws_rect_valid(displays[i]) || ws_rect_empty(displays[i]))
            return WS_ERR_INVALID;
    }
    struct ws_region fresh = {0};
    for (size_t i = 0; i < count; i++) {
        if (ws_region_add(&fresh, displays[i]) != WS_OK) {
            ws_region_free(&fresh);
            return WS_ERR_NO_MEMORY;
        }
    }
    bool *visible = NULL;
    if (scene->window_count > 0) {
        visible = malloc(scene->window_count * sizeof(*visible));
        if (visible == NULL) {
            ws_region_free(&fresh);
            return WS_ERR_NO_MEMORY;
        }
        if (!compute_visibility(scene, displays, count, visible)) {
            free(visible);
            ws_region_free(&fresh);
            return WS_ERR_NO_MEMORY;
        }
    }
    if (count > 0)
        memcpy(scene->displays, displays, count * sizeof(*displays));
    scene->display_count = count;
    ws_region_free(&scene->damage);
    scene->damage = fresh;
    scene->damage_all = false;
    for (size_t i = 0; i < scene->window_count; i++)
        scene->windows[i].window.visible = visible == NULL ? false : visible[i];
    free(visible);
    return WS_OK;
}

struct ws_scene *ws_scene_create(uint32_t epoch)
{
    if (epoch < 1 || epoch > WS_EPOCH_MAX)
        return NULL;
    struct ws_scene *scene = malloc(sizeof(*scene));
    if (scene == NULL)
        return NULL;
    memset(scene, 0, sizeof(*scene));
    scene->epoch = epoch;
    scene->next_count = 1;
    return scene;
}

void ws_scene_destroy(struct ws_scene *scene)
{
    if (scene == NULL)
        return;
    scene_free_arrays(scene);
    free(scene);
}

static size_t client_window_count(const struct ws_scene *scene, ws_client_id client)
{
    size_t count = 0;
    for (size_t i = 0; i < scene->window_count; i++) {
        if (scene->windows[i].window.client == client)
            count++;
    }
    return count;
}

enum ws_status ws_scene_window_create(struct ws_scene *scene, ws_client_id client,
                                      ws_window_id *out)
{
    if (scene == NULL)
        return WS_ERR_INVALID;
    if (client_window_count(scene, client) >= WS_SCENE_MAX_WINDOWS_PER_CLIENT)
        return WS_ERR_LIMIT;
    if (scene->next_count > WS_WINDOW_NUMBER_MAX)
        return WS_ERR_LIMIT;
    if (!reserve_windows(scene, scene->window_count + 1))
        return WS_ERR_NO_MEMORY;
    uint32_t count = scene->next_count;
    ws_window_id id = ((uint32_t)scene->epoch << WS_EPOCH_SHIFT) | count;
    struct scene_window *entry = &scene->windows[scene->window_count];
    memset(entry, 0, sizeof(*entry));
    entry->window.id = id;
    entry->window.client = client;
    entry->window.alpha = 1.0f;
    scene->window_count++;
    scene->next_count++;
    if (out != NULL)
        *out = id;
    return WS_OK;
}

enum ws_status ws_scene_window_restore(struct ws_scene *scene, ws_client_id client,
                                       ws_window_id id)
{
    if (scene == NULL)
        return WS_ERR_INVALID;
    uint32_t number_epoch = id >> WS_EPOCH_SHIFT;
    uint32_t count = id & WS_WINDOW_NUMBER_MAX;
    if (count == 0 || number_epoch == 0 || number_epoch > scene->epoch)
        return WS_ERR_INVALID;
    if (number_epoch == scene->epoch && count > scene->next_count - 1)
        return WS_ERR_INVALID;
    if (find_index(scene, id) != SIZE_MAX)
        return WS_ERR_NOT_OWNER;
    if (client_window_count(scene, client) >= WS_SCENE_MAX_WINDOWS_PER_CLIENT)
        return WS_ERR_LIMIT;
    if (!reserve_windows(scene, scene->window_count + 1))
        return WS_ERR_NO_MEMORY;
    struct scene_window *entry = &scene->windows[scene->window_count];
    memset(entry, 0, sizeof(*entry));
    entry->window.id = id;
    entry->window.client = client;
    entry->window.alpha = 1.0f;
    scene->window_count++;
    return WS_OK;
}

static enum ws_status apply_surface(struct ws_scene *scene, struct scene_window *entry,
                                    ws_client_id client, const struct ws_op *op,
                                    struct candidate *candidates, size_t *candidate_count)
{
    if (!surface_op_valid(op))
        return WS_ERR_INVALID;
    struct ws_window *window = &entry->window;
    uint32_t new_surface = op->u.contents.surface;
    uint32_t new_width = op->u.contents.width;
    uint32_t new_height = op->u.contents.height;
    struct ws_rect damage = op->u.contents.damage;
    uint32_t old_surface = window->surface;
    uint32_t old_width = window->surface_width;
    uint32_t old_height = window->surface_height;
    bool old_has = old_surface != 0;
    bool new_has = new_surface != 0;
    if (!old_has && !new_has)
        return WS_OK;
    bool size_changed = old_width != new_width || old_height != new_height;
    enum ws_status status;
    if (!old_has || !new_has || size_changed) {
        if (!window->on_screen)
            status = WS_OK;
        else {
            bool shadow = old_has != new_has && (window->flags & WS_WINDOW_SHADOW) != 0;
            status = damage_add_whole(scene, window->bounds, shadow);
        }
        if (status != WS_OK)
            return status;
    } else if (window->on_screen && damage.width > 0 && damage.height > 0 &&
               !ws_rect_empty(window->bounds)) {
        int64_t bounds_w = window->bounds.width;
        int64_t bounds_h = window->bounds.height;
        int64_t surface_w = new_width;
        int64_t surface_h = new_height;
        int64_t dx1 = (int64_t)damage.x + damage.width;
        int64_t dy1 = (int64_t)damage.y + damage.height;
        int64_t x0 = (int64_t)damage.x * bounds_w / surface_w;
        int64_t x1 = (dx1 * bounds_w + surface_w - 1) / surface_w;
        int64_t y0 = (int64_t)damage.y * bounds_h / surface_h;
        int64_t y1 = (dy1 * bounds_h + surface_h - 1) / surface_h;
        struct ws_rect mapped = {
            window->bounds.x + (int32_t)x0,
            window->bounds.y + (int32_t)y0,
            (int32_t)(x1 - x0),
            (int32_t)(y1 - y0),
        };
        status = damage_add_clipped(scene, mapped);
        if (status != WS_OK)
            return status;
    }
    window->surface = new_surface;
    window->surface_width = new_width;
    window->surface_height = new_height;
    if (old_surface != 0 && old_surface != new_surface) {
        if (!surface_in_use(scene, client, old_surface))
            candidate_add(candidates, candidate_count, client, old_surface);
    }
    if (new_surface != 0) {
        release_withdraw(scene, client, new_surface);
        candidate_withdraw(candidates, candidate_count, client, new_surface);
    }
    if (!release_ensure_for_state(scene, *candidate_count))
        return WS_ERR_NO_MEMORY;
    return WS_OK;
}

static enum ws_status apply_order(struct ws_scene *scene, struct scene_window *entry,
                                  ws_client_id client, const struct ws_op *op)
{
    ws_window_id id = entry->window.id;
    uint32_t place = op->u.order.place;
    ws_window_id relative = op->u.order.relative;
    if (place != WS_PLACE_OUT && place != WS_PLACE_ABOVE && place != WS_PLACE_BELOW)
        return WS_ERR_INVALID;
    if (place == WS_PLACE_OUT && relative != 0)
        return WS_ERR_INVALID;
    if (relative == id)
        return WS_ERR_INVALID;
    if (relative != 0) {
        size_t index = find_index(scene, relative);
        if (index != SIZE_MAX) {
            if (scene->windows[index].window.client == client) {
                if (!scene->windows[index].window.on_screen)
                    return WS_ERR_INVALID;
            } else if (!scene->windows[index].window.on_screen) {
                relative = 0;
            }
        } else {
            relative = 0;
        }
    }
    if (place == WS_PLACE_OUT) {
        if (!entry->window.on_screen)
            return WS_OK;
        order_remove_at(scene, order_position(scene, id));
        entry->window.on_screen = false;
        bool shadow = (entry->window.flags & WS_WINDOW_SHADOW) != 0;
        return damage_add_whole(scene, entry->window.bounds, shadow);
    }
    bool was_on = entry->window.on_screen;
    size_t old_pos = SIZE_MAX;
    if (was_on) {
        old_pos = order_position(scene, id);
        order_remove_at(scene, old_pos);
    }
    size_t pos;
    if (relative == 0) {
        pos = place == WS_PLACE_ABOVE ? 0 : scene->order_count;
    } else {
        size_t relative_pos = order_position(scene, relative);
        if (relative_pos == SIZE_MAX) {
            pos = place == WS_PLACE_ABOVE ? 0 : scene->order_count;
        } else {
            pos = place == WS_PLACE_ABOVE ? relative_pos : relative_pos + 1;
        }
    }
    if (!order_insert_at(scene, pos, id))
        return WS_ERR_NO_MEMORY;
    entry->window.on_screen = true;
    entry->window.was_on_screen = true;
    if (!was_on || pos != old_pos) {
        bool shadow = (entry->window.flags & WS_WINDOW_SHADOW) != 0;
        return damage_add_whole(scene, entry->window.bounds, shadow);
    }
    return WS_OK;
}

enum ws_status ws_scene_apply(struct ws_scene *scene, ws_client_id client,
                              const struct ws_op *ops, size_t count, size_t *failed)
{
    if (count == 0)
        return WS_OK;
    if (scene == NULL || ops == NULL) {
        if (failed != NULL)
            *failed = 0;
        return WS_ERR_INVALID;
    }
    struct ws_scene tmp;
    if (!scene_clone(scene, &tmp)) {
        if (failed != NULL)
            *failed = 0;
        return WS_ERR_NO_MEMORY;
    }
    struct candidate *candidates = malloc(count * sizeof(*candidates));
    if (candidates == NULL) {
        scene_free_arrays(&tmp);
        if (failed != NULL)
            *failed = 0;
        return WS_ERR_NO_MEMORY;
    }
    size_t candidate_count = 0;
    enum ws_status status = WS_OK;
    size_t fail_index = 0;
    for (size_t i = 0; i < count; i++) {
        const struct ws_op *op = &ops[i];
        if (!op_kind_valid(op->kind)) {
            status = WS_ERR_INVALID;
            fail_index = i;
            goto done;
        }
        size_t wi = find_index(&tmp, op->window);
        if (wi == SIZE_MAX) {
            status = WS_ERR_NOT_FOUND;
            fail_index = i;
            goto done;
        }
        struct scene_window *entry = &tmp.windows[wi];
        if (entry->window.client != client) {
            status = WS_ERR_NOT_OWNER;
            fail_index = i;
            goto done;
        }
        switch (op->kind) {
        case WS_OP_SET_BOUNDS: {
            if (!ws_rect_valid(op->u.bounds)) {
                status = WS_ERR_INVALID;
                fail_index = i;
                goto done;
            }
            struct ws_rect bounds = op->u.bounds;
            struct ws_rect old = entry->window.bounds;
            if (bounds.x != old.x || bounds.y != old.y || bounds.width != old.width ||
                bounds.height != old.height) {
                if (entry->window.on_screen) {
                    bool shadow = (entry->window.flags & WS_WINDOW_SHADOW) != 0;
                    status = damage_add_whole(&tmp, old, shadow);
                    if (status != WS_OK)
                        goto done;
                    status = damage_add_whole(&tmp, bounds, shadow);
                    if (status != WS_OK)
                        goto done;
                }
                entry->window.bounds = bounds;
            }
            break;
        }
        case WS_OP_SET_LEVEL: {
            if (entry->window.level != op->u.level) {
                entry->window.level = op->u.level;
                if (entry->window.on_screen) {
                    bool shadow = (entry->window.flags & WS_WINDOW_SHADOW) != 0;
                    status = damage_add_whole(&tmp, entry->window.bounds, shadow);
                    if (status != WS_OK)
                        goto done;
                }
            }
            break;
        }
        case WS_OP_ORDER:
            status = apply_order(&tmp, entry, client, op);
            if (status == WS_ERR_NO_MEMORY)
                goto done;
            if (status != WS_OK) {
                fail_index = i;
                goto done;
            }
            break;
        case WS_OP_SET_ALPHA: {
            float alpha = op->u.alpha;
            if (alpha != alpha || alpha > FLT_MAX || alpha < -FLT_MAX) {
                status = WS_ERR_INVALID;
                fail_index = i;
                goto done;
            }
            if (alpha <= 0.0f)
                alpha = 0.0f;
            else if (alpha >= 1.0f)
                alpha = 1.0f;
            if (alpha != entry->window.alpha) {
                entry->window.alpha = alpha;
                if (entry->window.on_screen) {
                    bool shadow = (entry->window.flags & WS_WINDOW_SHADOW) != 0;
                    status = damage_add_whole(&tmp, entry->window.bounds, shadow);
                    if (status != WS_OK)
                        goto done;
                }
            }
            break;
        }
        case WS_OP_SET_FLAGS: {
            if ((op->u.flags & ~(uint32_t)WS_WINDOW_FLAGS_ALL) != 0) {
                status = WS_ERR_INVALID;
                fail_index = i;
                goto done;
            }
            if (op->u.flags != entry->window.flags) {
                bool shadow = ((entry->window.flags | op->u.flags) &
                               WS_WINDOW_SHADOW) != 0;
                entry->window.flags = op->u.flags;
                if (entry->window.on_screen) {
                    status = damage_add_whole(&tmp, entry->window.bounds, shadow);
                    if (status != WS_OK)
                        goto done;
                }
            }
            break;
        }
        case WS_OP_SET_SURFACE:
            status = apply_surface(&tmp, entry, client, op, candidates,
                                   &candidate_count);
            if (status == WS_ERR_INVALID) {
                fail_index = i;
                goto done;
            }
            if (status != WS_OK)
                goto done;
            break;
        case WS_OP_DESTROY: {
            struct ws_rect bounds = entry->window.bounds;
            bool shadow = (entry->window.flags & WS_WINDOW_SHADOW) != 0;
            uint32_t surface = entry->window.surface;
            ws_window_id id = entry->window.id;
            if (entry->window.on_screen) {
                status = damage_add_whole(&tmp, bounds, shadow);
                if (status != WS_OK)
                    goto done;
                order_remove_at(&tmp, order_position(&tmp, id));
            }
            size_t last = tmp.window_count - 1;
            if (wi != last)
                tmp.windows[wi] = tmp.windows[last];
            tmp.window_count = last;
            if (surface != 0 && !surface_in_use(&tmp, client, surface))
                candidate_add(candidates, &candidate_count, client, surface);
            if (!release_ensure_for_state(&tmp, candidate_count)) {
                status = WS_ERR_NO_MEMORY;
                goto done;
            }
            break;
        }
        default:
            status = WS_ERR_INVALID;
            fail_index = i;
            goto done;
        }
        if (status == WS_ERR_NO_MEMORY)
            goto done;
        if (status != WS_OK) {
            fail_index = i;
            goto done;
        }
    }
    if (!rebuild_shown(&tmp)) {
        status = WS_ERR_NO_MEMORY;
        goto done;
    }
    if (tmp.window_count > 0) {
        bool *visible = malloc(tmp.window_count * sizeof(*visible));
        if (visible == NULL) {
            status = WS_ERR_NO_MEMORY;
            goto done;
        }
        if (!compute_visibility(&tmp, tmp.displays, tmp.display_count, visible)) {
            free(visible);
            status = WS_ERR_NO_MEMORY;
            goto done;
        }
        for (size_t i = 0; i < tmp.window_count; i++)
            tmp.windows[i].window.visible = visible[i];
        free(visible);
    }
    if (!finalize_releases(&tmp, candidates, candidate_count)) {
        status = WS_ERR_NO_MEMORY;
        goto done;
    }
    free(candidates);
    scene_take(scene, &tmp);
    return WS_OK;
done:
    free(candidates);
    scene_free_arrays(&tmp);
    if (status == WS_ERR_NO_MEMORY)
        fail_index = 0;
    if (failed != NULL)
        *failed = fail_index;
    return status;
}

void ws_scene_client_gone(struct ws_scene *scene, ws_client_id client)
{
    if (scene == NULL)
        return;
    size_t kept_reports = 0;
    for (size_t i = 0; i < scene->release_count; i++) {
        if (scene->released[i].client == client)
            continue;
        if (kept_reports != i)
            scene->released[kept_reports] = scene->released[i];
        kept_reports++;
    }
    scene->release_count = kept_reports;
    size_t kept = 0;
    for (size_t i = 0; i < scene->window_count; i++) {
        struct ws_window *window = &scene->windows[i].window;
        if (window->client == client) {
            if (window->on_screen) {
                order_remove_at(scene, order_position(scene, window->id));
                bool shadow = (window->flags & WS_WINDOW_SHADOW) != 0;
                if (damage_add_whole(scene, window->bounds, shadow) != WS_OK) {
                    scene->damage_all = true;
                    ws_region_clear(&scene->damage);
                }
            }
            continue;
        }
        if (kept != i)
            scene->windows[kept] = scene->windows[i];
        kept++;
    }
    scene->window_count = kept;
    if (!rebuild_shown(scene))
        rebuild_shown_slow(scene);
    if (scene->window_count > 0) {
        bool *visible = malloc(scene->window_count * sizeof(*visible));
        bool done = false;
        if (visible != NULL &&
            compute_visibility(scene, scene->displays, scene->display_count, visible)) {
            for (size_t i = 0; i < scene->window_count; i++)
                scene->windows[i].window.visible = visible[i];
            done = true;
        }
        if (!done) {
            for (size_t i = 0; i < scene->window_count; i++) {
                scene->windows[i].window.visible =
                    visible_without_cover(&scene->windows[i].window, scene->displays,
                                          scene->display_count);
            }
        }
        free(visible);
    }
}

const struct ws_window *ws_scene_find(const struct ws_scene *scene, ws_window_id id)
{
    if (scene == NULL)
        return NULL;
    size_t index = find_index(scene, id);
    if (index == SIZE_MAX)
        return NULL;
    return &scene->windows[index].window;
}

size_t ws_scene_front_to_back(const struct ws_scene *scene, const struct ws_window **out,
                              size_t capacity)
{
    if (scene == NULL)
        return 0;
    for (size_t i = 0; i < scene->order_count && i < capacity; i++) {
        if (out == NULL)
            break;
        size_t wi = find_index(scene, scene->shown[i]);
        out[i] = wi == SIZE_MAX ? NULL : &scene->windows[wi].window;
    }
    return scene->order_count;
}

enum ws_status ws_scene_take_damage(struct ws_scene *scene, struct ws_region *out)
{
    if (scene == NULL || out == NULL)
        return WS_ERR_INVALID;
    if (scene->damage_all) {
        struct ws_region all = {0};
        for (size_t i = 0; i < scene->display_count; i++) {
            if (ws_region_add(&all, scene->displays[i]) != WS_OK) {
                ws_region_free(&all);
                return WS_ERR_NO_MEMORY;
            }
        }
        if (ws_region_copy(out, &all) != WS_OK) {
            ws_region_free(&all);
            return WS_ERR_NO_MEMORY;
        }
        ws_region_free(&all);
        ws_region_simplify(out, WS_DAMAGE_LIMIT);
        scene->damage_all = false;
        ws_region_clear(&scene->damage);
        return WS_OK;
    }
    if (ws_region_copy(out, &scene->damage) != WS_OK)
        return WS_ERR_NO_MEMORY;
    ws_region_simplify(out, WS_DAMAGE_LIMIT);
    ws_region_clear(&scene->damage);
    return WS_OK;
}

bool ws_scene_next_visibility(struct ws_scene *scene, ws_window_id *window, bool *visible)
{
    if (scene == NULL)
        return false;
    for (size_t k = 0; k < scene->order_count; k++) {
        ws_window_id id = scene->shown[k];
        size_t wi = find_index(scene, id);
        if (wi == SIZE_MAX)
            continue;
        struct scene_window *entry = &scene->windows[wi];
        if (entry->reported != entry->window.visible) {
            entry->reported = entry->window.visible;
            if (window != NULL)
                *window = id;
            if (visible != NULL)
                *visible = entry->window.visible;
            return true;
        }
    }
    size_t best = SIZE_MAX;
    ws_window_id best_id = 0;
    for (size_t i = 0; i < scene->window_count; i++) {
        struct scene_window *entry = &scene->windows[i];
        if (entry->window.on_screen || entry->reported == entry->window.visible)
            continue;
        if (best == SIZE_MAX || entry->window.id < best_id) {
            best = i;
            best_id = entry->window.id;
        }
    }
    if (best == SIZE_MAX)
        return false;
    struct scene_window *entry = &scene->windows[best];
    entry->reported = entry->window.visible;
    if (window != NULL)
        *window = entry->window.id;
    if (visible != NULL)
        *visible = entry->window.visible;
    return true;
}

bool ws_scene_next_released(struct ws_scene *scene, ws_client_id *client, uint32_t *surface)
{
    if (scene == NULL || scene->release_count == 0)
        return false;
    if (client != NULL)
        *client = scene->released[0].client;
    if (surface != NULL)
        *surface = scene->released[0].surface;
    size_t after = scene->release_count - 1;
    if (after > 0)
        memmove(scene->released, scene->released + 1,
                after * sizeof(*scene->released));
    scene->release_count = after;
    return true;
}
