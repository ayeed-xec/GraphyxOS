/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * The kernel-free core of WS-21: the surface registry with use counts, the
 * per-program limits and the death path. The design is
 * Docs/design/WS21-IOSURFACE.md; the contract is ws_surface.h.
 */

#include "ws_surface.h"

#include <stdlib.h>
#include <string.h>

struct ws_surface {
    bool live; /* mapped: the creator has not unmapped or died */
    uint32_t number;
    uint32_t width, height, row_bytes;
    uint8_t *memory;
    size_t bytes;
    size_t uses; /* readers' views outstanding */
};

struct ws_surface_table {
    struct ws_surface surfaces[WS_SURFACE_PER_CLIENT];
    size_t count;
    size_t bytes_used;
};

static size_t bytes_total;

static struct ws_surface *surface_of(struct ws_surface_table *t, uint32_t number)
{
    if (number == 0 || number > WS_SURFACE_PER_CLIENT)
        return NULL;
    struct ws_surface *s = &t->surfaces[number - 1];
    return s->live ? s : NULL;
}

enum ws_status ws_surface_table_create(struct ws_surface_table **out)
{
    if (out == NULL)
        return WS_ERR_INVALID;
    *out = NULL;
    struct ws_surface_table *t = calloc(1, sizeof *t);
    if (t == NULL)
        return WS_ERR_NO_MEMORY;
    *out = t;
    return WS_OK;
}

void ws_surface_table_destroy(struct ws_surface_table *t)
{
    if (t == NULL)
        return;
    for (size_t i = 0; i < WS_SURFACE_PER_CLIENT; i++) {
        struct ws_surface *s = &t->surfaces[i];
        if (s->memory != NULL && s->uses == 0)
            free(s->memory);
        /* A reader's view must not dangle: with uses outstanding the test is
         * reading through us, so free is deferred to it — the host core can
         * only honor this by leaking here, which the destruction contract
         * rules out: destroy is called only when no reader holds a view. */
    }
    free(t);
}

enum ws_status ws_surface_create(struct ws_surface_table *t, uint32_t width, uint32_t height,
                                 uint32_t row_bytes, uint32_t *number)
{
    *number = 0;
    if (t == NULL || width == 0 || height == 0 || row_bytes < width * 4u)
        return WS_ERR_INVALID;
    if (width > 16384 || height > 16384 || row_bytes > 262144)
        return WS_ERR_INVALID;
    if (t->count >= WS_SURFACE_PER_CLIENT)
        return WS_ERR_LIMIT;
    size_t bytes = (size_t)height * row_bytes;
    if (t->bytes_used + bytes > WS_SURFACE_BYTES_PER_CLIENT ||
        bytes_total + bytes > WS_SURFACE_BYTES_TOTAL)
        return WS_ERR_LIMIT;
    uint8_t *memory = calloc(1, bytes);
    if (memory == NULL)
        return WS_ERR_NO_MEMORY;
    for (size_t i = 0; i < WS_SURFACE_PER_CLIENT; i++) {
        struct ws_surface *s = &t->surfaces[i];
        if (s->live || s->memory != NULL)
            continue; /* slot still draining a reader's view: never reused */
        s->live = true;
        s->number = (uint32_t)(i + 1);
        s->width = width;
        s->height = height;
        s->row_bytes = row_bytes;
        s->memory = memory;
        s->bytes = bytes;
        s->uses = 0;
        t->count++;
        t->bytes_used += bytes;
        bytes_total += bytes;
        *number = s->number;
        return WS_OK;
    }
    free(memory);
    return WS_ERR_LIMIT; /* every slot draining: none free now */
}

enum ws_status ws_surface_map(struct ws_surface_table *t, uint32_t number, const void **pixels,
                              size_t *bytes)
{
    if (t == NULL || pixels == NULL || bytes == NULL)
        return WS_ERR_INVALID;
    *pixels = NULL;
    *bytes = 0;
    struct ws_surface *s = surface_of(t, number);
    if (s == NULL)
        return WS_ERR_INVALID;
    s->uses++;
    *pixels = s->memory;
    *bytes = s->bytes;
    return WS_OK;
}

void ws_surface_use_release(struct ws_surface_table *t, uint32_t number)
{
    if (t == NULL || number == 0 || number > WS_SURFACE_PER_CLIENT)
        return;
    struct ws_surface *s = &t->surfaces[number - 1];
    if (s->uses > 0)
        s->uses--;
    if (s->uses == 0 && !s->live && s->memory != NULL) {
        free(s->memory);
        s->memory = NULL;
    }
}

static void surface_teardown(struct ws_surface_table *t, struct ws_surface *s)
{
    s->live = false;
    t->count--;
    t->bytes_used -= s->bytes;
    bytes_total -= s->bytes;
    if (s->uses == 0) {
        free(s->memory);
        s->memory = NULL;
    }
}

void ws_surface_unmap(struct ws_surface_table *t, uint32_t number)
{
    if (t == NULL || number == 0 || number > WS_SURFACE_PER_CLIENT)
        return;
    struct ws_surface *s = surface_of(t, number);
    if (s == NULL)
        return;
    surface_teardown(t, s);
}

void ws_surface_client_dead(struct ws_surface_table *t)
{
    if (t == NULL)
        return;
    for (size_t i = 0; i < WS_SURFACE_PER_CLIENT; i++) {
        struct ws_surface *s = &t->surfaces[i];
        if (!s->live)
            continue;
        surface_teardown(t, s);
    }
}

size_t ws_surface_count(const struct ws_surface_table *t)
{
    return t == NULL ? 0 : t->count;
}

size_t ws_surface_bytes(const struct ws_surface_table *t)
{
    return t == NULL ? 0 : t->bytes_used;
}

size_t ws_surface_bytes_total(const struct ws_surface_table *t)
{
    (void)t;
    return bytes_total;
}
