// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors
#include "video.h"

#include "util.h"

static uint32_t count_bits(uint32_t mask)
{
    uint32_t bits = 0;
    while (mask != 0) {
        bits += mask & 1u;
        mask >>= 1;
    }
    return bits;
}

// A mask is one run of bits, as colours are.
static int one_run(uint32_t mask)
{
    uint32_t low = mask & (0u - mask);
    return mask != 0 && ((mask + low) & mask) == 0;
}

int video_from_gop(const struct gop_mode_info *gop, struct video_mode *out)
{
    // A mode the kernel cannot address: no framebuffer, or only blits.
    if (gop->base == 0 || gop->width == 0 || gop->height == 0 ||
        gop->pixels_per_scan_line < gop->width)
        return 0;

    uint32_t depth;
    uint32_t masks[3];
    switch (gop->pixel_format) {
    case PixelRedGreenBlueReserved8BitPerColor:
        depth = 32;
        masks[0] = 0x000000ff;
        masks[1] = 0x0000ff00;
        masks[2] = 0x00ff0000;
        break;
    case PixelBlueGreenRedReserved8BitPerColor:
        depth = 32;
        masks[0] = 0x00ff0000;
        masks[1] = 0x0000ff00;
        masks[2] = 0x000000ff;
        break;
    case PixelBitMask: {
        uint32_t colors = gop->red_mask | gop->green_mask | gop->blue_mask;
        // Every colour is a run of its own bits.
        if (!one_run(gop->red_mask) || !one_run(gop->green_mask) || !one_run(gop->blue_mask) ||
            count_bits(colors) != count_bits(gop->red_mask) + count_bits(gop->green_mask) +
                                      count_bits(gop->blue_mask) ||
            (colors & gop->reserved_mask) != 0)
            return 0;
        depth = count_bits(colors | gop->reserved_mask);
        // The kernel reads whole bytes of pixels; a 24-bit mask layout packs
        // three and is fine, anything else is not a layout XNU can index.
        if (depth % 8 != 0)
            return 0;
        masks[0] = gop->red_mask;
        masks[1] = gop->green_mask;
        masks[2] = gop->blue_mask;
        break;
    }
    default:
        return 0;
    }

    uint64_t row_bytes = (uint64_t)gop->pixels_per_scan_line * (depth / 8);
    if (row_bytes > UINT32_MAX)
        return 0;
    uint64_t bytes = row_bytes * gop->height;
    uint64_t size = gop->size != 0 ? gop->size : bytes;
    if (size < bytes || gop->base + size < gop->base)
        return 0;

    out->base = gop->base;
    out->size = size;
    out->display = VIDEO_GRAPHICS_MODE;
    out->row_bytes = (uint32_t)row_bytes;
    out->width = gop->width;
    out->height = gop->height;
    out->depth = depth;
    for (uint32_t i = 0; i < 3; i++)
        out->masks[i] = masks[i];
    out->edid_length = 0;
    return 1;
}

// Whole blocks of 128 bytes, the first with the header every EDID starts with.
static void find_edid(struct efi_boot_services *bs, struct video_mode *out)
{
    static const uint8_t header[8] = {0, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0};
    struct efi_edid_active_protocol *edid = 0;
    if (bs->locate_protocol(EFI_EDID_ACTIVE_PROTOCOL_GUID, 0, (void **)&edid) != EFI_SUCCESS ||
        edid == 0 || edid->edid == 0 || edid->size_of_edid < 128)
        return;
    for (uint32_t i = 0; i < sizeof(header); i++)
        if (edid->edid[i] != header[i])
            return;
    uint32_t length = edid->size_of_edid & ~127u;
    if (length > VIDEO_EDID_MAX)
        length = VIDEO_EDID_MAX;
    for (uint32_t i = 0; i < length; i++)
        out->edid[i] = edid->edid[i];
    out->edid_length = length;
}

int video_find(struct efi_boot_services *bs, struct video_mode *out)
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
        .size = gop->mode->frame_buffer_size,
        .width = info->horizontal_resolution,
        .height = info->vertical_resolution,
        .pixels_per_scan_line = info->pixels_per_scan_line,
        .pixel_format = (uint32_t)info->pixel_format,
        .red_mask = info->pixel_information.red_mask,
        .green_mask = info->pixel_information.green_mask,
        .blue_mask = info->pixel_information.blue_mask,
        .reserved_mask = info->pixel_information.reserved_mask,
    };
    if (!video_from_gop(&gop_mode, out)) {
        serial_puts("LOADER video unsupported\n");
        return 0;
    }
    find_edid(bs, out);

    serial_puts("LOADER video width=");
    serial_hex16(out->width);
    serial_puts(" height=");
    serial_hex16(out->height);
    serial_puts(" depth=");
    serial_hex16(out->depth);
    serial_puts(" base=");
    serial_hex64(out->base);
    serial_puts("\n");
    return 1;
}

int video_boot_args(const struct video_mode *mode, struct xnu_boot_args *ba)
{
    // Only arm64's Boot_Video has a 64-bit base; the x86_64 layout keeps a
    // 32-bit one and truncating a framebuffer above 4 GiB would hand the
    // kernel an address it never mapped (S04), so leave Video empty instead.
#if !defined(__aarch64__)
    if (mode->base > UINT32_MAX) {
        serial_puts("LOADER video above-4g\n");
        return 0;
    }
#endif

    ba->Video.v_display = mode->display;
    ba->Video.v_rowBytes = mode->row_bytes;
    ba->Video.v_width = mode->width;
    ba->Video.v_height = mode->height;
    ba->Video.v_depth = mode->depth;
#if defined(__aarch64__)
    ba->Video.v_baseAddr = mode->base;
#else
    ba->Video.v_baseAddr = (uint32_t)mode->base;

    ba->VideoV1.v_baseAddr = (uint32_t)mode->base;
    ba->VideoV1.v_display = mode->display;
    ba->VideoV1.v_rowBytes = mode->row_bytes;
    ba->VideoV1.v_width = mode->width;
    ba->VideoV1.v_height = mode->height;
    ba->VideoV1.v_depth = mode->depth;
#endif
    return 1;
}

int video_node(struct device_tree *dt, int parent, const struct video_mode *mode, int on_pci)
{
    int node = dt_node(dt, parent, "framebuffer");
    if (node < 0)
        return -1;
    int bad = dt_u64(dt, node, "base", mode->base);
    bad |= dt_u64(dt, node, "size", mode->size);
    bad |= dt_u32(dt, node, "width", mode->width);
    bad |= dt_u32(dt, node, "height", mode->height);
    bad |= dt_u32(dt, node, "row-bytes", mode->row_bytes);
    bad |= dt_u32(dt, node, "depth", mode->depth);
    bad |= dt_prop(dt, node, "masks", mode->masks, sizeof(mode->masks));
    if (mode->edid_length != 0)
        bad |= dt_prop(dt, node, "edid", mode->edid, mode->edid_length);
    if (!on_pci)
        bad |= dt_string(dt, node, "compatible", "firmware-framebuffer");
    return bad ? -1 : 0;
}
