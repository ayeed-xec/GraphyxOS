// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors
//
// Host-side tests for the loader's video.c: boot_args.Video and the
// /framebuffer node must describe the firmware's framebuffer exactly (S04,
// ADR-613), and the ways a GOP mode cannot be handed over (blit-only, no
// framebuffer, a base the x86_64 layout cannot hold) are proven here, where a
// QEMU smoke cannot see them.
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "video.h"

static int failures;
static int passed;

static void check(int ok, const char *what)
{
    if (!ok) {
        printf("not ok: %s\n", what);
        failures++;
    }
    else {
        printf("ok: %s\n", what);
        passed++;
    }
}

// The loader's own serial helpers, so the module links on the host; the tests
// read back the line it would have printed.
static char printed[256];

void serial_puts(const char *s)
{
    size_t used = strlen(printed);
    if (used < sizeof(printed) - 1)
        strncat(printed, s, sizeof(printed) - 1 - used);
}

void serial_hex16(uint32_t value)
{
    char text[16];
    snprintf(text, sizeof(text), "0x%08x", value);
    serial_puts(text);
}

void serial_hex64(uint64_t value)
{
    char text[32];
    snprintf(text, sizeof(text), "0x%016llx", (unsigned long long)value);
    serial_puts(text);
}

// One GOP mode as the firmware would describe it.
static struct efi_graphics_output_mode_information info;
static struct efi_graphics_output_mode gop_mode;
static struct efi_graphics_output_protocol gop;
// What dtree.c takes from the loader's util.c, which holds x86_64 port code.
void fill_bytes(void *dst, uint8_t value, uint64_t size)
{
    memset(dst, value, size);
}

void copy_bytes(void *dst, const void *src, uint64_t size)
{
    memcpy(dst, src, size);
}

int streq(const char *a, const char *b)
{
    return strcmp(a, b) == 0;
}

static struct efi_boot_services boot_services;
static struct efi_edid_active_protocol active_edid;
static uint8_t edid[1024];

static efi_status fake_locate_protocol(const uint8_t *protocol, void *registration,
                                       void **interface)
{
    (void)registration;
    if (memcmp(protocol, EFI_EDID_ACTIVE_PROTOCOL_GUID, 16) == 0 && active_edid.edid != 0) {
        *interface = &active_edid;
        return EFI_SUCCESS;
    }
    if (memcmp(protocol, EFI_GRAPHICS_OUTPUT_PROTOCOL_GUID, 16) != 0)
        return EFI_NOT_FOUND;
    *interface = &gop;
    return EFI_SUCCESS;
}

static efi_status fake_locate_missing(const uint8_t *protocol, void *registration, void **interface)
{
    (void)protocol;
    (void)registration;
    (void)interface;
    return EFI_NOT_FOUND;
}

static void reset(struct xnu_boot_args *ba)
{
    memset(ba, 0, sizeof(*ba));
    memset(&info, 0, sizeof(info));
    memset(&gop_mode, 0, sizeof(gop_mode));
    memset(&gop, 0, sizeof(gop));
    memset(&active_edid, 0, sizeof(active_edid));
    memset(printed, 0, sizeof(printed));
}

// A 1024x768 32-bit framebuffer, the shape OVMF's GOP reports.
static void gop_rgb(struct xnu_boot_args *ba)
{
    reset(ba);
    info.horizontal_resolution = 1024;
    info.vertical_resolution = 768;
    info.pixel_format = PixelRedGreenBlueReserved8BitPerColor;
    info.pixels_per_scan_line = 1024;
    gop_mode.frame_buffer_base = 0x80000000u;
    gop_mode.frame_buffer_size = 1024u * 768u * 4u;
    gop_mode.info = &info;
    gop.mode = &gop_mode;
    boot_services.locate_protocol = fake_locate_protocol;
}

// video_find() and video_boot_args(), as the loader calls them.
static struct video_mode found;

static int hand_over(struct xnu_boot_args *ba)
{
    return video_find(&boot_services, &found) && video_boot_args(&found, ba);
}

// The value of a property of the tree's only child node, or null.
static const void *node_value(const struct device_tree *dt, const char *name, uint32_t *length)
{
    for (uint32_t at = dt->nodes[1].first_prop; at != DT_NONE;) {
        const struct dt_prop *props = (const struct dt_prop *)(const void *)dt->pool;
        if (strcmp(props[at].name, name) == 0) {
            *length = props[at].length;
            return dt->pool + props[at].value_offset;
        }
        at = props[at].next;
    }
    return 0;
}

static int node_is(const struct device_tree *dt, const char *name, const void *want, uint32_t size)
{
    uint32_t length = 0;
    const void *value = node_value(dt, name, &length);
    return value != 0 && length == size && memcmp(value, want, size) == 0;
}

static void check_node(void)
{
    static uint64_t storage[512];
    struct device_tree dt;
    struct video_mode mode = {.base = 0x380000000000u,
                              .size = 0x800000,
                              .row_bytes = 7680,
                              .width = 1920,
                              .height = 1080,
                              .depth = 32,
                              .masks = {0xff, 0xff00, 0xff0000}};
    uint32_t length = 0;

    dt_init(&dt, storage, sizeof(storage), 4);
    check(video_node(&dt, dt_root(&dt, "/"), &mode, 1) == 0, "the node is made");
    check(node_is(&dt, "base", &mode.base, 8) && node_is(&dt, "size", &mode.size, 8),
          "the node has all 64 bits of the range");
    check(node_is(&dt, "width", &mode.width, 4) && node_is(&dt, "height", &mode.height, 4) &&
              node_is(&dt, "row-bytes", &mode.row_bytes, 4) &&
              node_is(&dt, "depth", &mode.depth, 4),
          "the node has the geometry");
    check(node_is(&dt, "masks", mode.masks, 12), "the node has the order of the colours");
    check(node_value(&dt, "compatible", &length) == 0 && node_value(&dt, "edid", &length) == 0,
          "a framebuffer of a PCI device is no device of its own");

    mode.edid_length = 128;
    memcpy(mode.edid, edid, 128);
    dt_init(&dt, storage, sizeof(storage), 4);
    check(video_node(&dt, dt_root(&dt, "/"), &mode, 0) == 0 &&
              node_is(&dt, "compatible", "firmware-framebuffer", 21) &&
              node_is(&dt, "edid", edid, 128),
          "a framebuffer in memory is a device, with its EDID");

    dt_init(&dt, storage, 256, 1);
    check(video_node(&dt, dt_root(&dt, "/"), &mode, 0) == -1, "a full tree is reported");
}

int main(void)
{
    struct gop_mode_info gm;
    struct video_mode vm;
    struct xnu_boot_args ba;

    memset(&gm, 0, sizeof(gm));
    gm.base = 0x80000000u;
    gm.width = 1024;
    gm.height = 768;
    gm.pixels_per_scan_line = 1024;

    gm.pixel_format = PixelRedGreenBlueReserved8BitPerColor;
    check(video_from_gop(&gm, &vm) == 1, "an RGB 32-bit mode converts");
    check(vm.masks[0] == 0xff && vm.masks[2] == 0xff0000, "red is the first byte of an RGB pixel");
    check(vm.size == 1024 * 768 * 4, "the size is computed when the firmware gives none");
    check(vm.display == 1, "the display code is GRAPHICS_MODE");
    check(vm.depth == 32, "an RGB mode is 32 bits per pixel");
    check(vm.row_bytes == 4096, "rowBytes is pixelsPerScanLine * depth / 8");
    check(vm.base == 0x80000000u && vm.width == 1024 && vm.height == 768,
          "the geometry and the base are kept as given");

    gm.pixel_format = PixelBlueGreenRedReserved8BitPerColor;
    check(video_from_gop(&gm, &vm) == 1 && vm.depth == 32,
          "a BGR 32-bit mode converts the same way");
    check(vm.masks[0] == 0xff0000 && vm.masks[2] == 0xff, "blue is the first byte of a BGR pixel");
    gm.size = 1024 * 768 * 4 - 1;
    check(video_from_gop(&gm, &vm) == 0, "a framebuffer smaller than its mode is refused");
    gm.size = 0;
    gm.base = UINT64_MAX - 4096;
    check(video_from_gop(&gm, &vm) == 0, "a framebuffer that wraps is refused");
    gm.base = 0x80000000u;

    gm.pixel_format = PixelBitMask;
    gm.red_mask = 0xf800;
    gm.green_mask = 0x07e0;
    gm.blue_mask = 0x001f;
    check(video_from_gop(&gm, &vm) == 1 && vm.depth == 16 && vm.masks[0] == 0xf800 &&
              vm.masks[1] == 0x07e0 && vm.masks[2] == 0x001f,
          "a 5:6:5 bitmask mode is 16 bits per pixel");
    check(vm.row_bytes == 2048, "a 16-bit mode has two bytes per pixel");

    gm.pixels_per_scan_line = 1920;
    check(video_from_gop(&gm, &vm) == 1 && vm.row_bytes == 3840,
          "row padding follows pixelsPerScanLine, not width");

    gm.red_mask = 0x7c00;
    gm.green_mask = 0x03e0;
    check(video_from_gop(&gm, &vm) == 0, "a 15-bit mask layout is refused");

    gm.red_mask = 0xfc00;
    gm.green_mask = 0x07e0;
    check(video_from_gop(&gm, &vm) == 0, "colours that share a bit are refused");
    gm.red_mask = 0xf400;
    gm.green_mask = 0x0be0;
    check(video_from_gop(&gm, &vm) == 0, "a colour with a hole in it is refused");

    gm.pixels_per_scan_line = 1024;
    gm.pixel_format = PixelBltOnly;
    check(video_from_gop(&gm, &vm) == 0, "a blit-only mode is refused");

    gm.pixel_format = PixelRedGreenBlueReserved8BitPerColor;
    gm.base = 0;
    check(video_from_gop(&gm, &vm) == 0, "a mode with no framebuffer is refused");

    gm.base = 0x80000000u;
    gm.pixels_per_scan_line = 512;
    check(video_from_gop(&gm, &vm) == 0, "a row shorter than the width is refused");

    gm.width = 0;
    check(video_from_gop(&gm, &vm) == 0, "an empty mode is refused");

    // video_init(): what the loader hands the kernel, on the x86_64 layout.
    gop_rgb(&ba);
    check(hand_over(&ba) == 1, "the GOP is found and recorded");
    check(ba.Video.v_display == 1, "boot_args.Video carries the display code");
    check(ba.Video.v_width == 1024 && ba.Video.v_height == 768, "boot_args.Video has the size");
    check(ba.Video.v_depth == 32 && ba.Video.v_rowBytes == 4096,
          "boot_args.Video has the depth and the row");
    check(ba.VideoV1.v_baseAddr == 0x80000000u && ba.VideoV1.v_width == 1024,
          "boot_args.VideoV1 matches Video");
    check(strstr(printed, "LOADER video width=0x00000400 height=0x00000300 depth=0x00000020 "
                          "base=0x0000000080000000") != 0,
          "the loader prints the mode it handed over");

    gop_rgb(&ba);
    gop_mode.frame_buffer_base = 0x100000000u;
    check(hand_over(&ba) == 0, "a framebuffer above 4 GiB is refused");
    check(ba.Video.v_baseAddr == 0 && ba.VideoV1.v_baseAddr == 0,
          "a refused framebuffer leaves Video empty rather than truncated");
    check(strstr(printed, "LOADER video above-4g") != 0, "the refusal is printed");
    check(found.base == 0x100000000u, "the mode above 4 GiB is still found, for the node");

    for (uint32_t i = 0; i < sizeof(edid); i++)
        edid[i] = (uint8_t)i;
    memcpy(edid, "\0\xff\xff\xff\xff\xff\xff\0", 8);
    gop_rgb(&ba);
    active_edid.size_of_edid = 300;
    active_edid.edid = edid;
    check(hand_over(&ba) == 1 && found.edid_length == 256 && memcmp(found.edid, edid, 256) == 0,
          "the EDID is taken in whole blocks");
    active_edid.size_of_edid = sizeof(edid);
    check(hand_over(&ba) == 1 && found.edid_length == VIDEO_EDID_MAX, "a long EDID is cut");
    active_edid.size_of_edid = 127;
    check(hand_over(&ba) == 1 && found.edid_length == 0, "a short EDID is left out");
    active_edid.size_of_edid = 128;
    edid[0] = 1;
    check(hand_over(&ba) == 1 && found.edid_length == 0, "a block without the header is no EDID");
    edid[0] = 0;

    check_node();

    gop_rgb(&ba);
    info.pixel_format = PixelBltOnly;
    check(hand_over(&ba) == 0, "a blit-only firmware records no mode");
    check(strstr(printed, "LOADER video unsupported") != 0, "the unsupported mode is printed");

    reset(&ba);
    boot_services.locate_protocol = fake_locate_missing;
    check(hand_over(&ba) == 0, "a firmware with no GOP records no mode");
    check(ba.Video.v_width == 0 && ba.VideoV1.v_width == 0, "no GOP leaves Video empty");
    check(strstr(printed, "LOADER video none") != 0, "no GOP is printed as none");

    if (failures) {
        printf("video tests: %d failed\n", failures);
        return 1;
    }
    printf("video tests: %d passed, 0 failed\n", passed);
    return 0;
}
