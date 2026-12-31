/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#ifndef GOP_FRAMEBUFFER_H
#define GOP_FRAMEBUFFER_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/*
 * The framebuffer the firmware left, as the loader's /framebuffer node says
 * (ADR-613, Boot/loader/video.h). Nothing here knows of IOKit, so
 * Tests/host/gop_framebuffer can check that no node leads outside of the memory.
 */

#ifdef __cplusplus
extern "C" {
#endif

/* A property of the node: NULL when it is missing. */
struct gop_property {
    const void *bytes;
    uint32_t length;
};

struct gop_node {
    struct gop_property base, size, width, height, row_bytes, depth, masks;
};

struct gop_mode {
    uint64_t base;
    uint64_t length; /* of the picture: row_bytes * height */
    uint32_t width, height, row_bytes, depth;
    uint32_t masks[3]; /* red, green, blue */
    uint32_t component_bits;
    char format[64]; /* as IOGraphicsTypes.h writes it */
};

/* A range of a device's memory. */
struct gop_range {
    uint64_t base, length;
};

/* False when the node describes no mode this driver can show. */
bool gop_mode_read(const struct gop_node *node, struct gop_mode *mode);

/*
 * Is all of the picture inside one of the ranges? When the PCI family has moved
 * the device's memory since the firmware set the mode, the kernel's console was
 * told, and console is where it draws now, 0 when it does not: then the mode is
 * there. False when the picture is not in this device's memory at all.
 */
bool gop_mode_place(struct gop_mode *mode, const struct gop_range *ranges, uint32_t count,
                    uint64_t console);

#ifdef __cplusplus
}
#endif

#endif
