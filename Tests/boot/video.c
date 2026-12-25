// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors
//
// Host-side tests for video_from_gop() and video_init(): boot_args.Video
// must describe the firmware's framebuffer exactly (S04), and the ways a GOP
// mode cannot be handed over — blit-only, no framebuffer, a base the x86_64
// layout cannot hold — are proven here, where a QEMU smoke cannot see them.
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "video.h"

static int failures;

static void check(int ok, const char *what)
{
    if (!ok) {
        printf("not ok: %s\n", what);
        failures++;
    }
    else {
        printf("ok: %s\n", what);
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
static struct efi_boot_services boot_services;
static int locate_calls;

static efi_status fake_locate_protocol(const uint8_t *protocol, void *registration,
                                       void **interface)
{
    (void)registration;
    locate_calls++;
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
    memset(printed, 0, sizeof(printed));
    locate_calls = 0;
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
    check(vm.display == 1, "the display code is GRAPHICS_MODE");
    check(vm.depth == 32, "an RGB mode is 32 bits per pixel");
    check(vm.row_bytes == 4096, "rowBytes is pixelsPerScanLine * depth / 8");
    check(vm.base == 0x80000000u && vm.width == 1024 && vm.height == 768,
          "the geometry and the base are kept as given");

    gm.pixel_format = PixelBlueGreenRedReserved8BitPerColor;
    check(video_from_gop(&gm, &vm) == 1 && vm.depth == 32,
          "a BGR 32-bit mode converts the same way");

    gm.pixel_format = PixelBitMask;
    gm.red_mask_size = 5;
    gm.green_mask_size = 6;
    gm.blue_mask_size = 5;
    check(video_from_gop(&gm, &vm) == 1 && vm.depth == 16,
          "a 5:6:5 bitmask mode is 16 bits per pixel");
    check(vm.row_bytes == 2048, "a 16-bit mode has two bytes per pixel");

    gm.pixels_per_scan_line = 1920;
    check(video_from_gop(&gm, &vm) == 1 && vm.row_bytes == 3840,
          "row padding follows pixelsPerScanLine, not width");

    gm.red_mask_size = 5;
    gm.green_mask_size = 5;
    gm.blue_mask_size = 5;
    check(video_from_gop(&gm, &vm) == 0, "a 15-bit mask layout is refused");

    gm.pixels_per_scan_line = 1024;
    gm.red_mask_size = 5;
    gm.green_mask_size = 6;
    gm.blue_mask_size = 5;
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
    check(video_init(&boot_services, &ba) == 1, "the GOP is found and recorded");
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
    check(video_init(&boot_services, &ba) == 0, "a framebuffer above 4 GiB is refused");
    check(ba.Video.v_baseAddr == 0 && ba.VideoV1.v_baseAddr == 0,
          "a refused framebuffer leaves Video empty rather than truncated");
    check(strstr(printed, "LOADER video above-4g") != 0, "the refusal is printed");

    gop_rgb(&ba);
    info.pixel_format = PixelBltOnly;
    check(video_init(&boot_services, &ba) == 0, "a blit-only firmware records no mode");
    check(strstr(printed, "LOADER video unsupported") != 0, "the unsupported mode is printed");

    reset(&ba);
    boot_services.locate_protocol = fake_locate_missing;
    check(video_init(&boot_services, &ba) == 0, "a firmware with no GOP records no mode");
    check(ba.Video.v_width == 0 && ba.VideoV1.v_width == 0, "no GOP leaves Video empty");
    check(strstr(printed, "LOADER video none") != 0, "no GOP is printed as none");

    if (failures) {
        printf("video tests: %d failed\n", failures);
        return 1;
    }
    printf("video tests: 28 passed, 0 failed\n");
    return 0;
}
