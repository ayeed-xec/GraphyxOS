// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors
#include "video.h"

#include "util.h"

static uint32_t mask_size(uint32_t mask)
{
    uint32_t bits = 0;
    while (mask != 0) {
        bits += mask & 1u;
        mask >>= 1;
    }
    return bits;
}

int video_from_gop(const struct gop_mode_info *gop, struct video_mode *out)
{
    // A mode the kernel cannot address: no framebuffer, or only blits.
    if (gop->base == 0 || gop->width == 0 || gop->height == 0 ||
        gop->pixels_per_scan_line < gop->width)
        return 0;

    uint32_t depth;
    switch (gop->pixel_format) {
    case PixelRedGreenBlueReserved8BitPerColor:
    case PixelBlueGreenRedReserved8BitPerColor:
        depth = 32;
        break;
    case PixelBitMask:
        depth = gop->red_mask_size + gop->green_mask_size + gop->blue_mask_size +
                gop->reserved_mask_size;
        // The kernel reads whole bytes of pixels; a 24-bit mask layout packs
        // three and is fine, anything else is not a layout XNU can index.
        if (depth == 0 || depth % 8 != 0)
            return 0;
        break;
    default:
        return 0;
    }

    uint64_t row_bytes = (uint64_t)gop->pixels_per_scan_line * (depth / 8);
    if (row_bytes > UINT32_MAX)
        return 0;

    out->base = gop->base;
    out->display = VIDEO_GRAPHICS_MODE;
    out->row_bytes = (uint32_t)row_bytes;
    out->width = gop->width;
    out->height = gop->height;
    out->depth = depth;
    return 1;
}

int video_init(struct efi_boot_services *bs, struct xnu_boot_args *ba)
{
    struct efi_graphics_output_protocol *gop = 0;
    if (bs->locate_protocol(EFI_GRAPHICS_OUTPUT_PROTOCOL_GUID, 0, (void **)&gop) != EFI_SUCCESS ||
        gop == 0 || gop->mode == 0 || gop->mode->info == 0) {
        serial_puts("LOADER video none\n");
        return 0;
    }

    const struct efi_graphics_output_mode_information *info = gop->mode->info;
    struct gop_mode_info gop_mode = {
        .base = gop->mode->frame_buffer_base,
        .width = info->horizontal_resolution,
        .height = info->vertical_resolution,
        .pixels_per_scan_line = info->pixels_per_scan_line,
        .pixel_format = (uint32_t)info->pixel_format,
        .red_mask_size = mask_size(info->pixel_information.red_mask),
        .green_mask_size = mask_size(info->pixel_information.green_mask),
        .blue_mask_size = mask_size(info->pixel_information.blue_mask),
        .reserved_mask_size = mask_size(info->pixel_information.reserved_mask),
    };

    // Only arm64's Boot_Video has a 64-bit base; the x86_64 layout keeps a
    // 32-bit one and truncating a framebuffer above 4 GiB would hand the
    // kernel an address it never mapped (S04), so leave Video empty instead.
#if !defined(__aarch64__)
    if (gop_mode.base > UINT32_MAX) {
        serial_puts("LOADER video above-4g\n");
        return 0;
    }
#endif

    struct video_mode mode;
    if (!video_from_gop(&gop_mode, &mode)) {
        serial_puts("LOADER video unsupported\n");
        return 0;
    }

#if defined(__aarch64__)
    ba->Video.v_baseAddr = mode.base;
    ba->Video.v_display = mode.display;
    ba->Video.v_rowBytes = mode.row_bytes;
    ba->Video.v_width = mode.width;
    ba->Video.v_height = mode.height;
    ba->Video.v_depth = mode.depth;
#else
    ba->Video.v_display = mode.display;
    ba->Video.v_rowBytes = mode.row_bytes;
    ba->Video.v_width = mode.width;
    ba->Video.v_height = mode.height;
    ba->Video.v_depth = mode.depth;
    ba->Video.v_baseAddr = (uint32_t)mode.base;

    ba->VideoV1.v_baseAddr = (uint32_t)mode.base;
    ba->VideoV1.v_display = mode.display;
    ba->VideoV1.v_rowBytes = mode.row_bytes;
    ba->VideoV1.v_width = mode.width;
    ba->VideoV1.v_height = mode.height;
    ba->VideoV1.v_depth = mode.depth;
#endif

    serial_puts("LOADER video width=");
    serial_hex16(mode.width);
    serial_puts(" height=");
    serial_hex16(mode.height);
    serial_puts(" depth=");
    serial_hex16(mode.depth);
    serial_puts(" base=");
    serial_hex64(mode.base);
    serial_puts("\n");
    return 1;
}
