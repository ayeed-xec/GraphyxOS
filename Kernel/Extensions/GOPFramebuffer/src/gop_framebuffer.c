/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#include "gop_framebuffer.h"

#include <string.h>

#include <IOKit/graphics/IOFramebufferModes.h>

/* The family counts rows and lines in 32 bits, and in fewer in places. */
enum { LEAST_WIDTH = 128, MOST_SIZE = 16384, MOST_ROW_BYTES = 1 << 18 };

static bool number(const struct gop_property *property, void *value, uint32_t size)
{
    if (!property->bytes || property->length != size)
        return false;
    memcpy(value, property->bytes, size);
    return true;
}

bool gop_mode_read(const struct gop_node *node, struct gop_mode *mode)
{
    uint64_t size;

    memset(mode, 0, sizeof(*mode));
    if (!number(&node->base, &mode->base, 8) || !number(&node->size, &size, 8) ||
        !number(&node->width, &mode->width, 4) || !number(&node->height, &mode->height, 4) ||
        !number(&node->row_bytes, &mode->row_bytes, 4) || !number(&node->depth, &mode->depth, 4) ||
        !number(&node->masks, mode->masks, sizeof(mode->masks)))
        return false;
    if (mode->width < LEAST_WIDTH || mode->width > MOST_SIZE || mode->height == 0 ||
        mode->height > MOST_SIZE || mode->row_bytes > MOST_ROW_BYTES ||
        !framebuffer_pixel_format(mode->depth, mode->masks, mode->format) ||
        mode->row_bytes % (mode->depth / 8) != 0 ||
        mode->row_bytes < mode->width * (mode->depth / 8))
        return false;
    mode->component_bits = framebuffer_component_bits(mode->masks);
    mode->length = (uint64_t)mode->row_bytes * mode->height;
    /* A size of 0 is a firmware that does not say one. */
    return mode->base != 0 && (size == 0 || mode->length <= size) &&
           mode->length <= UINT64_MAX - mode->base;
}

static bool inside(uint64_t base, uint64_t length, const struct gop_range *ranges, uint32_t count)
{
    for (uint32_t i = 0; i < count; i++) {
        if (base >= ranges[i].base && length <= ranges[i].length &&
            base - ranges[i].base <= ranges[i].length - length)
            return true;
    }
    return false;
}

bool gop_mode_place(struct gop_mode *mode, const struct gop_range *ranges, uint32_t count,
                    uint64_t console)
{
    if (inside(mode->base, mode->length, ranges, count))
        return true;
    if (console == 0 || !inside(console, mode->length, ranges, count))
        return false;
    mode->base = console;
    return true;
}
