// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// What a surface is asked for with, and the numbers that go with each property.

#include <IOSurface/IOSurfaceObjC.h>

#include "surface.h"

#define PROPERTY(name)                                                                             \
    const CFStringRef kIOSurface##name = CFSTR("IOSurface" #name);                                 \
    IOSurfacePropertyKey const IOSurfacePropertyKey##name = @"IOSurface" #name;

PROPERTY(AllocSize)
PROPERTY(Width)
PROPERTY(Height)
PROPERTY(BytesPerRow)
PROPERTY(BytesPerElement)
PROPERTY(ElementWidth)
PROPERTY(ElementHeight)
PROPERTY(Offset)
PROPERTY(PixelFormat)
PROPERTY(CacheMode)
PROPERTY(PixelSizeCastingAllowed)
PROPERTY(Name)
PROPERTY(PlaneInfo)
PROPERTY(PlaneWidth)
PROPERTY(PlaneHeight)
PROPERTY(PlaneBytesPerRow)
PROPERTY(PlaneOffset)
PROPERTY(PlaneSize)
PROPERTY(PlaneBase)
PROPERTY(PlaneBytesPerElement)
PROPERTY(PlaneElementWidth)
PROPERTY(PlaneElementHeight)
const CFStringRef kIOSurfaceIsGlobal = CFSTR("IOSurfaceIsGlobal");
const CFStringRef kIOSurfaceColorSpace = CFSTR("IOSurfaceColorSpace");

// 0 for one that is not there. false: it is something else than a number that can be meant.
static bool number(CFDictionaryRef from, CFStringRef key, uint64_t *out)
{
    const CFTypeRef value = CFDictionaryGetValue(from, key);
    int64_t got = 0;
    *out = 0;
    if (value == NULL)
        return true;
    if (CFGetTypeID(value) != CFNumberGetTypeID() ||
        !CFNumberGetValue(value, kCFNumberSInt64Type, &got) || got < 0)
        return false;
    *out = (uint64_t)got;
    return true;
}

static bool truth(CFDictionaryRef from, CFStringRef key, bool without)
{
    const CFTypeRef value = CFDictionaryGetValue(from, key);
    int64_t got = 0;
    if (value == NULL)
        return without;
    if (CFGetTypeID(value) == CFBooleanGetTypeID())
        return CFBooleanGetValue(value);
    return CFGetTypeID(value) == CFNumberGetTypeID() &&
           CFNumberGetValue(value, kCFNumberSInt64Type, &got) && got != 0;
}

static bool plane_read(CFDictionaryRef from, struct IOSurfacePlaneInfo *plane, bool *placed)
{
    const CFStringRef where = CFDictionaryContainsKey(from, kIOSurfacePlaneOffset)
                                  ? kIOSurfacePlaneOffset
                                  : kIOSurfacePlaneBase;
    *placed = CFDictionaryContainsKey(from, where);
    return number(from, kIOSurfacePlaneWidth, &plane->width) &&
           number(from, kIOSurfacePlaneHeight, &plane->height) &&
           number(from, kIOSurfacePlaneElementWidth, &plane->elementWidth) &&
           number(from, kIOSurfacePlaneElementHeight, &plane->elementHeight) &&
           number(from, kIOSurfacePlaneBytesPerElement, &plane->bytesPerElement) &&
           number(from, kIOSurfacePlaneBytesPerRow, &plane->bytesPerRow) &&
           number(from, where, &plane->offset) && number(from, kIOSurfacePlaneSize, &plane->size);
}

static bool planes_read(CFTypeRef from, struct IOSurfaceCreateRequest *request)
{
    if (CFGetTypeID(from) != CFArrayGetTypeID() || CFArrayGetCount(from) > kIOSurfaceSharedPlanes)
        return false;
    const CFIndex count = CFArrayGetCount(from);
    CFIndex placed = 0;
    for (CFIndex i = 0; i < count; i++) {
        const CFTypeRef plane = CFArrayGetValueAtIndex(from, i);
        bool here = false;
        if (CFGetTypeID(plane) != CFDictionaryGetTypeID() ||
            !plane_read(plane, &request->planes[i], &here))
            return false;
        placed += here;
    }
    request->planeCount = (uint32_t)count;
    if (placed != 0)
        request->flags |= kIOSurfaceCreateOffsetsGiven;
    return placed == 0 || placed == count; // else nobody knows where the others are meant to be
}

bool properties_read(CFDictionaryRef from, struct IOSurfaceCreateRequest *request)
{
    struct IOSurfacePlaneInfo *whole = &request->whole;
    uint64_t format, cache;
    *request = (struct IOSurfaceCreateRequest){0};
    if (!number(from, kIOSurfaceWidth, &whole->width) ||
        !number(from, kIOSurfaceHeight, &whole->height) ||
        !number(from, kIOSurfaceElementWidth, &whole->elementWidth) ||
        !number(from, kIOSurfaceElementHeight, &whole->elementHeight) ||
        !number(from, kIOSurfaceBytesPerElement, &whole->bytesPerElement) ||
        !number(from, kIOSurfaceBytesPerRow, &whole->bytesPerRow) ||
        !number(from, kIOSurfaceOffset, &whole->offset) ||
        !number(from, kIOSurfaceAllocSize, &request->allocSize) ||
        !number(from, kIOSurfacePixelFormat, &format) || format > UINT32_MAX ||
        !number(from, kIOSurfaceCacheMode, &cache) || cache > kIOSurfaceMapCopybackInnerCache ||
        (cache & ((1u << kIOSurfaceMapCacheShift) - 1)) != 0)
        return false;
    request->pixelFormat = (uint32_t)format;
    request->cacheMode = (uint32_t)cache >> kIOSurfaceMapCacheShift;
    if (truth(from, kIOSurfaceIsGlobal, false))
        request->flags |= kIOSurfaceCreateGlobal;
    if (!truth(from, kIOSurfacePixelSizeCastingAllowed, true))
        request->flags |= kIOSurfaceCreateNoCasting;
    const CFTypeRef planes = CFDictionaryGetValue(from, kIOSurfacePlaneInfo);
    return planes == NULL || planes_read(planes, request);
}

Boolean IOSurfaceAllowsPixelSizeCasting(IOSurfaceRef buffer)
{
    return (buffer->info.flags & kIOSurfaceCreateNoCasting) == 0;
}

// Claims 31 and 32 of Docs/spec/windowserver.md; R161 asks for the others.
size_t IOSurfaceGetPropertyMaximum(CFStringRef property)
{
    if (CFEqual(property, kIOSurfaceWidth) || CFEqual(property, kIOSurfaceHeight) ||
        CFEqual(property, kIOSurfacePlaneWidth) || CFEqual(property, kIOSurfacePlaneHeight))
        return 16384;
    if (CFEqual(property, kIOSurfaceBytesPerRow) || CFEqual(property, kIOSurfacePlaneBytesPerRow))
        return 32768;
    return 0;
}

size_t IOSurfaceGetPropertyAlignment(CFStringRef property)
{
    if (CFEqual(property, kIOSurfaceBytesPerRow) || CFEqual(property, kIOSurfacePlaneBytesPerRow) ||
        CFEqual(property, kIOSurfacePlaneOffset) || CFEqual(property, kIOSurfacePlaneBase))
        return 128;
    return 1;
}

size_t IOSurfaceAlignProperty(CFStringRef property, size_t value)
{
    const size_t alignment = IOSurfaceGetPropertyAlignment(property);
    return value > SIZE_MAX - alignment + 1 ? value
                                            : (value + alignment - 1) / alignment * alignment;
}
