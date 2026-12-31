/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * The kernel-free core of WS-22: the display list and the begin/end frame
 * contract over registered providers. The design is Docs/design/WS22-DISPLAY.md;
 * the contract is ws_display.h.
 */

#include "ws_display.h"

#include <stdlib.h>
#include <string.h>

#include "../server/ws_composite.h" /* struct ws_image */

struct ws_display_slot {
    const struct ws_display_provider *p;
    uint32_t number; /* the display number the server sees, 1-based */
    bool shown_since_target;
    bool begun; /* begin returned a frame that end still owns */
};

struct ws_displays {
    struct ws_display_slot slots[WS_DISPLAYS_MAX];
    size_t count;
};

static struct ws_display_slot *slot_of(struct ws_displays *d, uint32_t display)
{
    if (d == NULL || display == 0 || display > WS_DISPLAYS_MAX)
        return NULL;
    struct ws_display_slot *s = &d->slots[display - 1];
    return s->p != NULL ? s : NULL;
}

enum ws_status ws_displays_create(struct ws_displays **out)
{
    if (out == NULL)
        return WS_ERR_INVALID;
    *out = NULL;
    struct ws_displays *d = calloc(1, sizeof *d);
    if (d == NULL)
        return WS_ERR_NO_MEMORY;
    *out = d;
    return WS_OK;
}

void ws_displays_destroy(struct ws_displays *d)
{
    free(d);
}

enum ws_status ws_displays_register(struct ws_displays *d, const struct ws_display_provider *p)
{
    if (d == NULL || p == NULL || p->name == NULL || p->begin == NULL || p->end == NULL)
        return WS_ERR_INVALID;
    if (p->mode_count != NULL && p->modes == NULL)
        return WS_ERR_INVALID;
    if (d->count >= WS_DISPLAYS_MAX)
        return WS_ERR_LIMIT;
    uint32_t number = 1; /* first free number from 1: the boot display registers first */
    while (slot_of(d, number) != NULL) {
        if (++number > WS_DISPLAYS_MAX)
            return WS_ERR_LIMIT;
    }
    d->slots[number - 1].p = p;
    d->slots[number - 1].number = number;
    d->slots[number - 1].shown_since_target = false;
    d->slots[number - 1].begun = false;
    d->count++;
    return WS_OK;
}

void ws_displays_unregister(struct ws_displays *d, const struct ws_display_provider *p)
{
    if (d == NULL || p == NULL)
        return;
    for (size_t i = 0; i < WS_DISPLAYS_MAX; i++) {
        if (d->slots[i].p != p)
            continue;
        d->slots[i].p = NULL;
        d->slots[i].number = 0;
        d->slots[i].begun = false;
        if (d->count > 0)
            d->count--;
    }
}

size_t ws_displays_count(const struct ws_displays *d)
{
    if (d == NULL)
        return 0;
    size_t n = 0;
    for (size_t i = 0; i < WS_DISPLAYS_MAX; i++)
        if (d->slots[i].p != NULL)
            n++;
    return n;
}

bool ws_displays_modes(const struct ws_displays *d, uint32_t display,
                       const struct ws_display_mode **modes, size_t *count)
{
    if (d == NULL || modes == NULL || count == NULL)
        return false;
    *modes = NULL;
    *count = 0;
    const struct ws_display_slot *s = slot_of((struct ws_displays *)d, display);
    if (s == NULL || s->p->mode_count == NULL)
        return false;
    *count = s->p->mode_count(s->p->context, display);
    *modes = s->p->modes(s->p->context, display);
    return true;
}

bool ws_displays_begin(struct ws_displays *d, uint32_t display, struct ws_image *out, uint32_t *age)
{
    if (d == NULL || out == NULL)
        return false;
    struct ws_display_slot *s = slot_of(d, display);
    if (s == NULL)
        return false;
    s->begun = false;
    if (!s->p->begin(s->p->context, display, out, age))
        return false; /* a failed begin leaves no frame to end */
    s->begun = true;
    return true;
}

void ws_displays_end(struct ws_displays *d, uint32_t display, bool shown)
{
    if (d == NULL)
        return;
    struct ws_display_slot *s = slot_of(d, display);
    if (s == NULL || !s->begun)
        return; /* no frame was handed out: a stray end shows nothing */
    s->begun = false;
    s->p->end(s->p->context, display, shown);
    if (shown)
        s->shown_since_target = true;
}

uint64_t ws_displays_next_target(const struct ws_displays *d, uint32_t display,
                                 uint64_t refresh_period_ns)
{
    const struct ws_display_slot *s = slot_of((struct ws_displays *)d, display);
    if (s == NULL || refresh_period_ns == 0)
        return 0;
    /* The pacer's rule (ws_pacer.h): one target per refresh; the core only
     * remembers whether this display showed a frame since the last target so
     * a display that never shows does not push targets. */
    return s->shown_since_target ? refresh_period_ns : 0;
}

/* Mark the target consumed; the pacer calls it after taking a target. */
void ws_displays_target_taken(struct ws_displays *d, uint32_t display)
{
    struct ws_display_slot *s = slot_of(d, display);
    if (s != NULL)
        s->shown_since_target = false;
}
