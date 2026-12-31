/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * The kernel-free core of WS-21: the surface registry with use counts, the
 * per-program limits and the death path. The design is
 * Docs/design/WS21-IOSURFACE.md; the contract is ws_surface.h. All state is in
 * the table; there is no global variable.
 */

#include "ws_surface.h"

#include <stdint.h>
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
    size_t bytes_total;
};

static struct ws_surface *surface_of(struct ws_surface_table *t, uint32_t number)
{
    if (t == NULL || number == 0 || number > WS_SURFACE_PER_CLIENT)
        return NULL;
    struct ws_surface *s = &t->surfaces[number - 1];
    return s->live && s->memory != NULL ? s : NULL;
}

static void release_memory(struct ws_surface_table *t, struct ws_surface *s)
{
    if (s->memory == NULL)
        return;
    free(s->memory);
    s->memory = NULL;
    if (t->bytes_used >= s->bytes)
        t->bytes_used -= s->bytes;
    else
        t->bytes_used = 0;
    if (t->bytes_total >= s->bytes)
        t->bytes_total -= s->bytes;
    else
        t->bytes_total = 0;
    s->bytes = 0;
    s->uses = 0;
    s->live = false;
    s->number = 0;
    s->width = 0;
    s->height = 0;
    s->row_bytes = 0;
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
        if (t->surfaces[i].memory != NULL)
            release_memory(t, &t->surfaces[i]);
    }
    free(t);
}

enum ws_status ws_surface_create(struct ws_surface_table *t, uint32_t width, uint32_t height,
                                 uint32_t row_bytes, uint32_t *number)
{
    /* Check every argument before writing through number, and the whole shape
     * before multiplying or allocating. */
    if (number == NULL)
        return WS_ERR_INVALID;
    if (t == NULL || width == 0 || height == 0 || width > WS_SURFACE_WIDTH_MAX ||
        height > WS_SURFACE_HEIGHT_MAX || row_bytes > WS_SURFACE_ROW_BYTES_MAX ||
        (row_bytes % 4u) != 0 || row_bytes < width * 4u) {
        *number = 0;
        return WS_ERR_INVALID;
    }
    *number = 0;
    if ((size_t)height > SIZE_MAX / (size_t)row_bytes)
        return WS_ERR_INVALID;
    size_t bytes = (size_t)height * (size_t)row_bytes;
    if (bytes == 0 || t->count >= WS_SURFACE_PER_CLIENT)
        return WS_ERR_LIMIT;
    if (bytes > WS_SURFACE_BYTES_PER_CLIENT - t->bytes_used ||
        bytes > WS_SURFACE_BYTES_TOTAL - t->bytes_total)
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
        t->bytes_total += bytes;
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
    if (s->width == 0 || s->height == 0 || s->row_bytes < s->width * 4u ||
        (s->row_bytes % 4u) != 0 || s->bytes != (size_t)s->height * (size_t)s->row_bytes ||
        s->bytes == 0 || s->bytes > WS_SURFACE_BYTES_PER_CLIENT)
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
    if (s->memory == NULL || s->uses == 0)
        return;
    s->uses--;
    if (s->uses == 0 && !s->live)
        release_memory(t, s);
}

static void surface_teardown(struct ws_surface_table *t, struct ws_surface *s)
{
    s->live = false;
    if (t->count > 0)
        t->count--;
    if (s->uses == 0)
        release_memory(t, s);
    /* With readers outstanding the memory and its bytes stay charged until
     * the last ws_surface_use_release. */
}

void ws_surface_unmap(struct ws_surface_table *t, uint32_t number)
{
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
    return t == NULL ? 0 : t->bytes_total;
}
