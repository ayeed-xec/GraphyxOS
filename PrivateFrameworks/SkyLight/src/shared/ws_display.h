/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * ws_display.h: the kernel-free core of WS-22 — the display list, the
 * begin/end frame contract of ws_server.h, and the pacer target. The design
 * is Docs/design/WS22-DISPLAY.md. The boot framebuffer is the first provider;
 * a real scanout device (virtio-gpu on QEMU, a GPU on the machine) registers
 * as another provider behind the same interface.
 */

#ifndef WS_DISPLAY_H
#define WS_DISPLAY_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "../server/ws_composite.h" /* struct ws_image */
#include "ws_types.h"

#define WS_DISPLAYS_MAX 16u /* already pinned by ws_types.h */

/* One mode of one display. */
struct ws_display_mode {
    uint32_t width, height;
    uint32_t row_bytes;
    uint32_t refresh_hz;
};

/*
 * A provider owns one display's scanout. begin hands the caller a buffer of
 * the display's current mode; end returns it and, when shown is true, the
 * glass shows it. The boot framebuffer's begin is a wrap of its memory; a
 * device's begin is its DMA buffer.
 */
struct ws_display_provider {
    const char *name;
    bool (*begin)(void *context, uint32_t display, struct ws_image *out, uint32_t *age);
    void (*end)(void *context, uint32_t display, bool shown);
    size_t (*mode_count)(void *context, uint32_t display);
    const struct ws_display_mode *(*modes)(void *context, uint32_t display);
    void *context;
};

struct ws_displays;

enum ws_status ws_displays_create(struct ws_displays **out);
void ws_displays_destroy(struct ws_displays *d);

/*
 * Register a provider. Its displays take the first free numbers from 1; the
 * boot framebuffer is registered first and so is display 1. Returns
 * WS_ERR_LIMIT when all WS_DISPLAYS_MAX numbers are taken.
 */
enum ws_status ws_displays_register(struct ws_displays *d, const struct ws_display_provider *p);

/* Unregister: its displays leave the list; the others keep their numbers. */
void ws_displays_unregister(struct ws_displays *d, const struct ws_display_provider *p);

/* How many displays are listed now. */
size_t ws_displays_count(const struct ws_displays *d);

/* The mode list of one display; false when the display is not listed. */
bool ws_displays_modes(const struct ws_displays *d, uint32_t display,
                       const struct ws_display_mode **modes, size_t *count);

/* The begin/end contract of ws_server.h, over the listed displays. */
bool ws_displays_begin(struct ws_displays *d, uint32_t display, struct ws_image *out,
                       uint32_t *age);
void ws_displays_end(struct ws_displays *d, uint32_t display, bool shown);

/* The pacer's target: steps only when a frame was shown since the last step. */
uint64_t ws_displays_next_target(const struct ws_displays *d, uint32_t display,
                                 uint64_t refresh_period_ns);

/* The pacer calls this after taking a target: the display may pace again. */
void ws_displays_target_taken(struct ws_displays *d, uint32_t display);

#endif /* WS_DISPLAY_H */
