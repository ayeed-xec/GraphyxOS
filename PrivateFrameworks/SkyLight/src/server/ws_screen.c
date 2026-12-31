// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

#include "ws_screen.h"

#include <string.h>

// Past this many rectangles the bounds of all are cheaper to draw than the pieces are to plan.
#define DIRTY_RECTS_MAX 64u

static void dirty_clear(struct ws_dirty *dirty)
{
    ws_region_clear(&dirty->region);
    dirty->all = false;
}

static void dirty_all(struct ws_dirty *dirty)
{
    ws_region_clear(&dirty->region);
    dirty->all = true;
}

static void dirty_add(struct ws_dirty *dirty, struct ws_rect rect)
{
    if (dirty->all)
        return;
    if (ws_region_add(&dirty->region, rect) != WS_OK) {
        dirty_all(dirty);
        return;
    }
    ws_region_simplify(&dirty->region, DIRTY_RECTS_MAX);
}

enum ws_status ws_screen_init(struct ws_screen *screen, const struct ws_display *display,
                              uint64_t budget_ns, uint64_t last_frame, uint64_t now)
{
    memset(screen, 0, sizeof *screen);
    screen->display = *display;
    screen->last_frame = last_frame;
    if (display->refresh_mhz == 0)
        return WS_ERR_INVALID;
    uint64_t refresh_ns = UINT64_C(1000000000000) / display->refresh_mhz;
    uint64_t half = refresh_ns / 2;
    uint64_t budget = budget_ns == 0 || budget_ns > half ? half : budget_ns;
    enum ws_status status = ws_pacer_init(&screen->pacer, refresh_ns, budget, now);
    screen->pacer.composed_vsync = last_frame; // so that the pacer aims past it
    if (status == WS_OK)
        status = ws_shadow_init(&screen->shadow, display->scale);
    if (status == WS_OK)
        status = ws_region_add(&screen->whole, display->bounds);
    if (status == WS_OK)
        ws_screen_damage_all(screen, now);
    return status;
}

void ws_screen_free(struct ws_screen *screen)
{
    ws_shadow_free(&screen->shadow);
    ws_region_free(&screen->owed.region);
    ws_region_free(&screen->drawing.region);
    for (size_t i = 0; i < WS_SCREEN_AGE_MAX - 1u; i++)
        ws_region_free(&screen->past[i].region);
    ws_region_free(&screen->whole);
    ws_region_free(&screen->redraw);
}

bool ws_screen_damage(struct ws_screen *screen, struct ws_rect rect, uint64_t now)
{
    struct ws_rect part = ws_rect_intersect(rect, screen->display.bounds);
    if (ws_rect_empty(part))
        return false;
    dirty_add(&screen->owed, part);
    ws_pacer_damage(&screen->pacer, now);
    return true;
}

void ws_screen_damage_all(struct ws_screen *screen, uint64_t now)
{
    dirty_all(&screen->owed);
    ws_pacer_damage(&screen->pacer, now);
}

uint64_t ws_screen_frame_due(struct ws_screen *screen, uint64_t now)
{
    uint64_t frame = ws_pacer_begin(&screen->pacer, now);
    if (frame == 0)
        return 0;
    if (frame > screen->last_frame) {
        struct ws_dirty empty = screen->drawing;
        screen->drawing = screen->owed;
        screen->owed = empty;
        return frame;
    }
    // A corrected count can point back at a refresh that already has its frame.
    ws_pacer_damage(&screen->pacer, now);
    return 0;
}

void ws_screen_frame_damage(struct ws_screen *screen, struct ws_rect rect)
{
    struct ws_rect part = ws_rect_intersect(rect, screen->display.bounds);
    if (!ws_rect_empty(part))
        dirty_add(&screen->drawing, part);
}

const struct ws_region *ws_screen_redraw(struct ws_screen *screen, uint32_t age)
{
    // The buffer lacks what this frame is for and what the age - 1 frames after its own changed.
    if (age == 0 || age - 1 > screen->past_count || screen->drawing.all)
        return &screen->whole;
    if (ws_region_copy(&screen->redraw, &screen->drawing.region) != WS_OK)
        return &screen->whole;
    for (uint32_t i = 0; i < age - 1; i++) {
        const struct ws_dirty *past = &screen->past[i];
        if (past->all)
            return &screen->whole;
        for (size_t k = 0; k < past->region.count; k++) {
            if (ws_region_add(&screen->redraw, past->region.rects[k]) != WS_OK)
                return &screen->whole;
        }
    }
    ws_region_simplify(&screen->redraw, DIRTY_RECTS_MAX);
    return &screen->redraw;
}

void ws_screen_frame_done(struct ws_screen *screen, uint64_t frame)
{
    const size_t kept = WS_SCREEN_AGE_MAX - 1u;
    struct ws_dirty oldest = screen->past[kept - 1];
    memmove(&screen->past[1], &screen->past[0], (kept - 1) * sizeof screen->past[0]);
    screen->past[0] = screen->drawing;
    screen->drawing = oldest;
    dirty_clear(&screen->drawing);
    if (screen->past_count < kept)
        screen->past_count++;
    screen->last_frame = frame;
}

void ws_screen_frame_failed(struct ws_screen *screen, uint64_t now)
{
    if (screen->drawing.all)
        dirty_all(&screen->owed);
    for (size_t i = 0; i < screen->drawing.region.count; i++)
        dirty_add(&screen->owed, screen->drawing.region.rects[i]);
    dirty_clear(&screen->drawing);
    ws_pacer_damage(&screen->pacer, now);
}
