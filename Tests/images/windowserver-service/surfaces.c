// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// Memory of windows by IOSurface.framework, as programs have it on macOS (ADR-660).

#include <IOSurface/IOSurfaceRef.h>
#include <stdlib.h>

#include "roles.h"
#include "ws_port_memory.h"

#define PLACES 32

// The surface that a place of a program has its pixels from. It goes when that gets another one:
// the right that the transport has keeps the memory for the server until then and after.
static struct place {
    uint32_t **pixels;
    IOSurfaceRef surface;
} places[PLACES];

static CFNumberRef number(int32_t value)
{
    return CFNumberCreate(NULL, kCFNumberSInt32Type, &value);
}

static IOSurfaceRef make(uint32_t width, uint32_t height)
{
    const void *keys[] = {kIOSurfaceWidth, kIOSurfaceHeight, kIOSurfaceBytesPerElement,
                          kIOSurfaceBytesPerRow, kIOSurfacePixelFormat};
    const void *values[] = {number((int32_t)width), number((int32_t)height), number(4),
                            number((int32_t)width * 4), number(0x42475241)}; // 'BGRA'
    CFDictionaryRef properties = CFDictionaryCreate(
        NULL, keys, values, 5, &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks);
    IOSurfaceRef surface = IOSurfaceCreate(properties);
    CFRelease(properties);
    for (size_t i = 0; i < 5; i++)
        CFRelease(values[i]);
    return surface;
}

struct ws_port_memory *memory_of_surface(uint32_t width, uint32_t height, uint32_t **pixels)
{
    struct place *place = places;
    while (place->pixels != pixels && place->pixels != NULL)
        if (++place == places + PLACES)
            abort();
    if (place->surface != NULL)
        CFRelease(place->surface);
    place->pixels = pixels;
    place->surface = make(width, height);
    if (place->surface == NULL)
        abort();
    *pixels = IOSurfaceGetBaseAddress(place->surface);
    return ws_port_memory_create_with_right(IOSurfaceCreateMachPort(place->surface));
}
