/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#ifndef IOFRAMEBUFFERMODES_H
#define IOFRAMEBUFFERMODES_H

#include <stdbool.h>
#include <stdint.h>

/*
 * What every framebuffer driver of ours has to say about a mode (ADR-612), in
 * plain C, so that Tests/host/iographics_support checks it.
 */

/*
 * The pixel format in the words of IOGraphicsTypes.h: a letter for each bit of a
 * pixel, the highest first, "--------RRRRRRRRGGGGGGGGBBBBBBBB" for most. False
 * for a format the family cannot draw in: a depth other than 16 and 32, colours
 * that share bits, have none, or are not in one piece.
 */
static inline bool framebuffer_pixel_format(uint32_t depth, const uint32_t masks[3],
                                            char format[64])
{
    static const char letters[3] = {'R', 'G', 'B'};
    uint32_t bit;

    if (depth != 16 && depth != 32)
        return false;
    for (bit = 0; bit < 64; bit++)
        format[bit] = bit < depth ? '-' : 0;
    for (uint32_t color = 0; color < 3; color++) {
        uint32_t mask = masks[color], low = mask & (~mask + 1);

        if (mask == 0 || ((mask / low) & (mask / low + 1)) != 0 || (depth == 16 && mask > 0xffff))
            return false;
        for (bit = 0; bit < depth; bit++) {
            if (!(mask & (1u << bit)))
                continue;
            if (format[depth - 1 - bit] != '-')
                return false;
            format[depth - 1 - bit] = letters[color];
        }
    }
    return true;
}

/* Bits of the widest colour, which is what the family calls bits per component. */
static inline uint32_t framebuffer_component_bits(const uint32_t masks[3])
{
    uint32_t most = 0;

    for (uint32_t color = 0; color < 3; color++) {
        uint32_t count = 0;

        for (uint32_t mask = masks[color]; mask != 0; mask &= mask - 1)
            count++;
        most = count > most ? count : most;
    }
    return most;
}

/*
 * The timing of a mode at 60 Hz: VESA's Coordinated Video Timings 1.1 with
 * reduced blanking. A firmware's or a virtual display has none of its own, and
 * programs compute the refresh rate from these numbers.
 */
struct framebuffer_timing {
    uint64_t pixel_clock; /* Hz */
    uint32_t horizontal_blanking, horizontal_sync_offset, horizontal_sync_width;
    uint32_t vertical_blanking, vertical_sync_offset, vertical_sync_width;
};

static inline struct framebuffer_timing framebuffer_timing(uint32_t width, uint32_t height)
{
    struct framebuffer_timing timing = {0, 160, 48, 32, 0, 3, 10};
    uint32_t least;

    /* The width of the vertical sync names the shape of the picture. */
    if (width * 3ull == height * 4ull)
        timing.vertical_sync_width = 4;
    else if (width * 9ull == height * 16ull)
        timing.vertical_sync_width = 5;
    else if (width * 10ull == height * 16ull)
        timing.vertical_sync_width = 6;
    else if (width * 4ull == height * 5ull || width * 9ull == height * 15ull)
        timing.vertical_sync_width = 7;
    /* At least 460 microseconds of a frame of 1/60 s are blank. */
    timing.vertical_blanking = (uint32_t)(27600000ull * height / 972400000ull) + 1;
    least = timing.vertical_sync_offset + timing.vertical_sync_width + 6;
    if (timing.vertical_blanking < least)
        timing.vertical_blanking = least;
    timing.pixel_clock = 60ull * ((uint64_t)width + timing.horizontal_blanking) *
                         ((uint64_t)height + timing.vertical_blanking);
    timing.pixel_clock -= timing.pixel_clock % 250000;
    return timing;
}

struct framebuffer_mode {
    uint32_t width, height;
};

#define FRAMEBUFFER_MODES 16

static inline uint64_t framebuffer_mode_bytes(struct framebuffer_mode mode)
{
    return (uint64_t)mode.width * mode.height * 4;
}

/*
 * The modes of a display that can show any size, as a virtual one can: the size
 * it prefers first, then the usual ones, the largest first. Those larger than
 * both the preferred size and 1920 x 1200 are left out: they would cost memory
 * nobody asked for. So are those whose picture has more than most_bytes, whatever
 * the display prefers. Returns how many there are, at least the smallest.
 */
static inline uint32_t framebuffer_modes(uint32_t width, uint32_t height, uint64_t most_bytes,
                                         struct framebuffer_mode modes[FRAMEBUFFER_MODES])
{
    static const struct framebuffer_mode usual[] = {
        {3840, 2160}, {2560, 1600}, {2560, 1440}, {1920, 1200}, {1920, 1080},
        {1680, 1050}, {1600, 900},  {1440, 900},  {1366, 768},  {1280, 1024},
        {1280, 800},  {1280, 720},  {1024, 768},  {800, 600},   {640, 480}};
    const uint32_t most_width = width > 1920 ? width : 1920;
    const uint32_t most_height = height > 1200 ? height : 1200;
    uint32_t count = 0;

    /* The family has no picture narrower than 128 pixels. */
    if (width >= 128 && height >= 64 && (uint64_t)width * height * 4 <= most_bytes)
        modes[count++] = (struct framebuffer_mode){width, height};
    for (uint32_t i = 0; i < sizeof(usual) / sizeof(usual[0]); i++) {
        if (usual[i].width <= most_width && usual[i].height <= most_height &&
            framebuffer_mode_bytes(usual[i]) <= most_bytes &&
            (usual[i].width != width || usual[i].height != height))
            modes[count++] = usual[i];
    }
    if (count == 0)
        modes[count++] = (struct framebuffer_mode){640, 480};
    return count;
}

#if defined(KERNEL) && defined(__cplusplus)

#include <IOKit/graphics/IOGraphicsTypes.h>

/* A property of an IOFramebuffer whose memory is RAM that the device reads
 * through the caches; its value does not matter. */
#define kIOFBMemoryIsCachedKey "IOFBMemoryIsCached"

/* What a driver answers with, from the numbers above. */

static inline void framebuffer_pixel_information(IOPixelInformation *info, uint32_t width,
                                                 uint32_t height, uint32_t row_bytes,
                                                 uint32_t depth, const uint32_t masks[3])
{
    bzero(info, sizeof(*info));
    (void)framebuffer_pixel_format(depth, masks, info->pixelFormat);
    info->pixelType = kIORGBDirectPixels;
    info->bitsPerPixel = depth;
    info->componentCount = 3;
    info->bitsPerComponent = framebuffer_component_bits(masks);
    for (uint32_t color = 0; color < 3; color++)
        info->componentMasks[color] = masks[color];
    info->bytesPerRow = row_bytes;
    info->activeWidth = width;
    info->activeHeight = height;
}

static inline void framebuffer_mode_information(IODisplayModeInformation *info, uint32_t width,
                                                uint32_t height, uint32_t flags)
{
    bzero(info, sizeof(*info));
    info->nominalWidth = width;
    info->nominalHeight = height;
    info->refreshRate = 60 << 16;
    info->flags = flags;
}

/* The caller cleared nothing, and says in flags which version it wants. */
static inline void framebuffer_timing_information(IOTimingInformation *info, uint32_t width,
                                                  uint32_t height)
{
    const struct framebuffer_timing timing = framebuffer_timing(width, height);
    IODetailedTimingInformationV2 *detail = &info->detailedInfo.v2;

    info->appleTimingID = kIOTimingIDInvalid;
    info->flags = kIODetailedTimingValid;
    bzero(detail, sizeof(*detail));
    detail->signalConfig = kIODigitalSignal;
    detail->pixelClock = detail->minPixelClock = detail->maxPixelClock = timing.pixel_clock;
    detail->horizontalActive = width;
    detail->horizontalBlanking = timing.horizontal_blanking;
    detail->horizontalSyncOffset = timing.horizontal_sync_offset;
    detail->horizontalSyncPulseWidth = timing.horizontal_sync_width;
    detail->horizontalSyncConfig = kIOSyncPositivePolarity;
    detail->verticalActive = height;
    detail->verticalBlanking = timing.vertical_blanking;
    detail->verticalSyncOffset = timing.vertical_sync_offset;
    detail->verticalSyncPulseWidth = timing.vertical_sync_width;
    detail->numLinks = 1;
}

#endif

#endif
