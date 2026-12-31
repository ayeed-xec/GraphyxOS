// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors
#ifndef LOADER_VIDEO_H
#define LOADER_VIDEO_H

#include <stdint.h>

#include "boot_args.h"
#include "dtree.h"
#include "efi.h"

// S04: boot_args.Video names the firmware's framebuffer, so the kernel can
// draw before a driver matches (S22). The UEFI side is one GOP mode; it is
// copied into a plain struct here so the conversion is testable on the host.
struct gop_mode_info {
    uint64_t base;
    uint64_t size; // of the framebuffer, 0 when the firmware does not say
    uint32_t width;
    uint32_t height;
    uint32_t pixels_per_scan_line;
    uint32_t pixel_format; // enum efi_graphics_pixel_format
    uint32_t red_mask;
    uint32_t green_mask;
    uint32_t blue_mask;
    uint32_t reserved_mask;
};

#define VIDEO_EDID_MAX 512u // a base block and three extensions

struct video_mode {
    uint64_t base;
    uint64_t size;
    uint32_t display; // GRAPHICS_MODE, as boot_args carries it
    uint32_t row_bytes;
    uint32_t width;
    uint32_t height;
    uint32_t depth;       // bits per pixel
    uint32_t masks[3];    // the red, green and blue bits of a pixel
    uint32_t edid_length; // 0: the firmware has none
    uint8_t edid[VIDEO_EDID_MAX];
};

// Convert one GOP mode into what boot_args carries. Returns 1 when the kernel
// can draw into the framebuffer as described, 0 when the firmware only blits
// (PixelBltOnly), describes no mode, or names no framebuffer.
int video_from_gop(const struct gop_mode_info *gop, struct video_mode *out);

// Look the GOP up through the firmware's boot services, with the EDID of its
// display. Prints what it found, including why nothing was. Returns 1 when out
// holds a mode.
int video_find(struct efi_boot_services *bs, struct video_mode *out);

// Fill boot_args.Video (VideoV1 too on the x86_64 layout), from which the kernel
// draws its console. Returns 0 when the layout cannot hold the address: the
// kernel then has no early console, and the display driver still has the node.
int video_boot_args(const struct video_mode *mode, struct xnu_boot_args *ba);

/*
 * /framebuffer, from which the framebuffer driver takes the mode (ADR-613):
 * boot_args has no room for a 64-bit address on x86_64, nor for the order of
 * the colours. Values are in the kernel's byte order:
 *
 *   base, size            u64, the physical range
 *   width, height,
 *   row-bytes, depth      u32
 *   masks                 u32 {red, green, blue}
 *   edid                  bytes, when the firmware has them
 *   compatible            "firmware-framebuffer", when no PCI device has the
 *                         memory: then the node itself is the device
 */
int video_node(struct device_tree *dt, int parent, const struct video_mode *mode, int on_pci);

#endif
