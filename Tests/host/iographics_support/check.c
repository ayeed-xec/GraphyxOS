// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors
//
// XXH64 against values other programs publish: the reference implementation's
// own self-test (a buffer it generates, at lengths on each path through the
// algorithm) and the examples in the documentation of Python's xxhash. Then what
// drivers say about modes, against the timings of known monitors.
#include <stdio.h>
#include <string.h>

#include "IOFramebufferModes.h"
#include "xxh64.h"

static int checks, failed;

static void check(const char *what, uint64_t got, uint64_t want)
{
    checks++;
    if (got != want) {
        failed++;
        printf("FAIL: %s: %016llx, not %016llx\n", what, (unsigned long long)got,
               (unsigned long long)want);
    }
}

static void check_formats(void)
{
    static const struct {
        uint32_t depth, masks[3];
        const char *format;
        uint32_t bits;
    } good[] = {
        {32, {0xff0000, 0xff00, 0xff}, "--------RRRRRRRRGGGGGGGGBBBBBBBB", 8},
        {32, {0xff, 0xff00, 0xff0000}, "--------BBBBBBBBGGGGGGGGRRRRRRRR", 8},
        {32, {0x3ff00000, 0xffc00, 0x3ff}, "--RRRRRRRRRRGGGGGGGGGGBBBBBBBBBB", 10},
        {32, {0xff000000, 0xff0000, 0xff00}, "RRRRRRRRGGGGGGGGBBBBBBBB--------", 8},
        {16, {0x7c00, 0x3e0, 0x1f}, "-RRRRRGGGGGBBBBB", 5},
        {16, {0xf800, 0x7e0, 0x1f}, "RRRRRGGGGGGBBBBB", 6},
    };
    static const struct {
        uint32_t depth, masks[3];
    } bad[] = {{24, {0xff0000, 0xff00, 0xff}},       {8, {0xe0, 0x1c, 3}},
               {32, {0xff0000, 0xff00, 0}},          {32, {0xff0000, 0x1ff00, 0xff}},
               {32, {0xff0000, 0xf0f00, 0xff}},      {16, {0xff0000, 0x7e0, 0x1f}},
               {32, {0xff0000, 0xf0f0, 0xff000000}}, {0, {0, 0, 0}}};
    char format[64];

    for (size_t i = 0; i < sizeof(good) / sizeof(good[0]); i++) {
        check("a format", framebuffer_pixel_format(good[i].depth, good[i].masks, format), 1);
        check(good[i].format, strcmp(format, good[i].format) != 0, 0);
        check(good[i].format, framebuffer_component_bits(good[i].masks), good[i].bits);
    }
    for (size_t i = 0; i < sizeof(bad) / sizeof(bad[0]); i++)
        check("no format", framebuffer_pixel_format(bad[i].depth, bad[i].masks, format), 0);
}

/* The reduced-blanking timings monitors of these sizes are known to use. */
static void check_timings(void)
{
    static const struct {
        uint32_t width, height, khz, htotal, vtotal, vsync;
    } known[] = {
        {1280, 768, 68250, 1440, 790, 7},    {1280, 800, 71000, 1440, 823, 6},
        {1440, 900, 88750, 1600, 926, 6},    {1680, 1050, 119000, 1840, 1080, 6},
        {1920, 1200, 154000, 2080, 1235, 6}, {2560, 1600, 268500, 2720, 1646, 6},
        {1920, 1080, 138500, 2080, 1111, 5}, {2560, 1440, 241500, 2720, 1481, 5},
    };

    for (size_t i = 0; i < sizeof(known) / sizeof(known[0]); i++) {
        struct framebuffer_timing t = framebuffer_timing(known[i].width, known[i].height);

        check("pixel clock", t.pixel_clock, known[i].khz * 1000ull);
        check("pixels of a line", known[i].width + t.horizontal_blanking, known[i].htotal);
        check("lines of a frame", known[i].height + t.vertical_blanking, known[i].vtotal);
        check("vertical sync", t.vertical_sync_width, known[i].vsync);
    }
    /* A few lines, and the largest there is: nothing wraps, sync fits in blank. */
    for (uint32_t height = 1; height <= 16384; height *= 2) {
        struct framebuffer_timing t = framebuffer_timing(16384, height);

        check("sync in the blank",
              t.vertical_sync_offset + t.vertical_sync_width < t.vertical_blanking, 1);
        check("a clock", t.pixel_clock > 60ull * 16384 * height, 1);
    }
}

static void check_modes(void)
{
    struct framebuffer_mode modes[FRAMEBUFFER_MODES];
    uint32_t count = framebuffer_modes(1280, 800, UINT64_MAX, modes);

    check("modes of a usual size", count, 12);
    check("the preferred first", modes[0].width == 1280 && modes[0].height == 800, 1);
    check("then the largest", modes[1].width == 1920 && modes[1].height == 1200, 1);
    count = framebuffer_modes(1234, 777, UINT64_MAX, modes);
    check("modes of another size", count, 13);
    check("the preferred first", modes[0].width == 1234 && modes[0].height == 777, 1);
    count = framebuffer_modes(5120, 2880, UINT64_MAX, modes);
    check("modes of a large display", count, FRAMEBUFFER_MODES);
    check("no display's own size", framebuffer_modes(0, 0, UINT64_MAX, modes), 12);
    check("a size the family has no picture for", framebuffer_modes(127, 600, UINT64_MAX, modes),
          12);
    for (uint32_t i = 0; i < count; i++) {
        for (uint32_t j = 0; j < i; j++)
            check("each once",
                  modes[i].width == modes[j].width && modes[i].height == modes[j].height, 0);
        count = framebuffer_modes(1024, 768, UINT64_MAX, modes);
    }
    count = framebuffer_modes(16384, 16384, 16u << 20, modes);
    check("a display that asks for a gigabyte", count, 14);
    check("gets what there is memory for", modes[0].width == 2560 && modes[0].height == 1600, 1);
    count = framebuffer_modes(1280, 800, 1024 * 768 * 4 - 1, modes);
    check("nearly no memory", count, 2);
    check("small modes", modes[0].width == 800 && modes[1].width == 640, 1);
    count = framebuffer_modes(1280, 800, 0, modes);
    check("none at all", count == 1 && modes[0].width == 640 && modes[0].height == 480, 1);
}

int main(void)
{
    static const uint64_t seed = 2654435761u;
    uint8_t buffer[222];
    uint64_t generator = seed;

    for (size_t i = 0; i < sizeof(buffer); i++) {
        buffer[i] = (uint8_t)(generator >> 56);
        generator *= 11400714785074694797ull;
    }
    check("0 bytes", xxh64(buffer, 0, 0), 0xef46db3751d8e999);
    check("0 bytes, seed", xxh64(buffer, 0, seed), 0xac75fda2929b17ef);
    check("1 byte", xxh64(buffer, 1, 0), 0xe934a84adb052768);
    check("1 byte, seed", xxh64(buffer, 1, seed), 0x5014607643a9b4c3);
    check("4 bytes", xxh64(buffer, 4, 0), 0x9136a0dca57457ee);
    check("14 bytes", xxh64(buffer, 14, 0), 0x8282dcc4994e35c8);
    check("14 bytes, seed", xxh64(buffer, 14, seed), 0xc3bd6bf63deb6df0);
    check("222 bytes", xxh64(buffer, 222, 0), 0xb641ae8cb691c174);
    check("222 bytes, seed", xxh64(buffer, 222, seed), 0x20cb8ab7ae10c14a);
    check("a string", xxh64("xxhash", 6, 0), 0x32dd38952c4bc720);
    check("a string, seed", xxh64("xxhash", 6, 20141025), 0xb559b98d844e0635);
    check_formats();
    check_timings();
    check_modes();
    printf("iographics_support: %d checks, %d failed\n", checks, failed);
    return failed != 0;
}
