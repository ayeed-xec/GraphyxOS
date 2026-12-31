// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

#include "surface.h"

#include <objc/runtime.h>
#include <stdlib.h>

#include "IOSurfaceConnection.h"

// The objects that there are, by number. `gone` is told of each that is taken out.
static struct {
    pthread_mutex_t lock;
    pthread_cond_t gone;
    CFMutableDictionaryRef surfaces;
} all = {PTHREAD_MUTEX_INITIALIZER, PTHREAD_COND_INITIALIZER, NULL};

static const void *key_of(uint32_t number)
{
    return (const void *)(uintptr_t)number;
}

// ---- the type ----

static void surface_finalize(CFTypeRef cf)
{
    IOSurfaceRef surface = (IOSurfaceRef)cf;
    const uint32_t number = surface->info.identifier;
    // All at once for whoever looks the same surface up now: the kernel gives two mappings of one
    // process the same address, and the end of this one would be the end of the other.
    pthread_mutex_lock(&all.lock);
    if (surface->pixels != NULL)
        connection_unmap(number, kIOSurfaceMemoryPixels, surface->pixels);
    if (surface->state != NULL)
        connection_unmap(number, kIOSurfaceMemoryState, surface->state);
    connection_call(kIOSurfaceMethodRelease, number, 0, NULL);
    if (all.surfaces != NULL)
        CFDictionaryRemoveValue(all.surfaces, key_of(number));
    pthread_cond_broadcast(&all.gone);
    pthread_mutex_unlock(&all.lock);
    pthread_mutex_destroy(&surface->lock);
}

static CFStringRef surface_describe(CFTypeRef cf)
{
    const struct IOSurfaceInfo *info = &((IOSurfaceRef)cf)->info;
    return CFStringCreateWithFormat(NULL, NULL,
                                    CFSTR("<IOSurface: %p> id = %u, %llu x %llu, format = 0x%x, "
                                          "row = %llu, planes = %u, size = %llu"),
                                    cf, info->identifier, info->whole.width, info->whole.height,
                                    info->pixelFormat, info->whole.bytesPerRow, info->planeCount,
                                    info->allocSize);
}

static CFTypeID type;

static void type_make(void)
{
    static const CFRuntimeClass class = {
        .className = "IOSurface",
        .finalize = surface_finalize,
        .copyDebugDesc = surface_describe,
    };
    type = _CFRuntimeRegisterClass(&class);
    _CFRuntimeBridgeTypeToClass(type, objc_getClass("IOSurface"));
}

CFTypeID IOSurfaceGetTypeID(void)
{
    static pthread_once_t once = PTHREAD_ONCE_INIT;
    pthread_once(&once, type_make);
    return type;
}

IOSurfaceRef surface_from(const struct IOSurfaceInfo *info)
{
    const uint32_t number = info->identifier;
    const CFTypeID id = IOSurfaceGetTypeID();
    IOSurfaceRef surface = NULL;
    const void *there;

    pthread_mutex_lock(&all.lock);
    if (all.surfaces == NULL)
        all.surfaces = CFDictionaryCreateMutable(NULL, 0, NULL, NULL);
    while (all.surfaces != NULL &&
           CFDictionaryGetValueIfPresent(all.surfaces, key_of(number), &there)) {
        surface = (IOSurfaceRef)_CFTryRetain(there);
        if (surface != NULL) // this process has one reference in the kernel for each object
            break;
        pthread_cond_wait(&all.gone, &all.lock); // its last holder is letting it go
    }
    if (surface == NULL && all.surfaces != NULL) {
        surface = (IOSurfaceRef)_CFRuntimeCreateInstance(
            NULL, id, sizeof *surface - sizeof surface->base, NULL);
        if (surface != NULL) {
            surface->info = *info;
            pthread_mutex_init(&surface->lock, NULL);
            CFDictionarySetValue(all.surfaces, key_of(number), surface);
            pthread_mutex_unlock(&all.lock);
            return surface;
        }
    }
    connection_call(kIOSurfaceMethodRelease, number, 0, NULL);
    pthread_mutex_unlock(&all.lock);
    return surface;
}

IOSurfaceRef IOSurfaceCreate(CFDictionaryRef properties)
{
    struct IOSurfaceCreateRequest request;
    struct IOSurfaceInfo info;
    if (properties == NULL || !properties_read(properties, &request) ||
        connection_create(&request, &info) != KERN_SUCCESS)
        return NULL;
    return surface_from(&info);
}

IOSurfaceRef IOSurfaceLookup(IOSurfaceID csid)
{
    struct IOSurfaceInfo info;
    if (connection_look_up(kIOSurfaceMethodLookup, csid, &info) != KERN_SUCCESS)
        return NULL;
    return surface_from(&info);
}

IOSurfaceRef IOSurfaceLookupFromMachPort(mach_port_t port)
{
    struct IOSurfaceInfo info;
    if (!MACH_PORT_VALID(port) ||
        connection_look_up(kIOSurfaceMethodLookupPort, port, &info) != KERN_SUCCESS)
        return NULL;
    return surface_from(&info);
}

mach_port_t IOSurfaceCreateMachPort(IOSurfaceRef buffer)
{
    uint32_t name = MACH_PORT_NULL;
    if (connection_call(kIOSurfaceMethodMakePort, buffer->info.identifier, 0, &name) !=
        KERN_SUCCESS)
        return MACH_PORT_NULL;
    return name;
}

// ---- memory ----

static void *mapped(IOSurfaceRef surface, uint32_t kind, void *_Atomic *where)
{
    void *address = *where;
    if (address != NULL)
        return address;
    pthread_mutex_lock(&surface->lock);
    address = *where;
    if (address == NULL)
        *where = address = connection_map(surface->info.identifier, kind);
    pthread_mutex_unlock(&surface->lock);
    return address;
}

static const struct IOSurfaceState *state_of(IOSurfaceRef surface)
{
    static const struct IOSurfaceState none;
    const void *state =
        mapped(surface, kIOSurfaceMemoryState, (void *_Atomic *)(void *)&surface->state);
    return state != NULL ? state : &none;
}

static void *address_at(IOSurfaceRef surface, uint64_t offset)
{
    uint8_t *base = mapped(surface, kIOSurfaceMemoryPixels, &surface->pixels);
    return base != NULL ? base + offset : NULL;
}

uint32_t IOSurfaceGetSeed(IOSurfaceRef buffer)
{
    return __atomic_load_n(&state_of(buffer)->seed, __ATOMIC_ACQUIRE);
}

static kern_return_t lock_call(IOSurfaceRef surface, uint32_t trap, IOSurfaceLockOptions options,
                               uint32_t *seed)
{
    const uint32_t known = kIOSurfaceLockReadOnly | kIOSurfaceLockAvoidSync;
    if ((options & ~known) != 0)
        return kIOReturnBadArgument;
    // No device has a copy of its own, so there is never one to wait for.
    const kern_return_t result =
        connection_trap(trap, surface->info.identifier, (options & kIOSurfaceLockReadOnly) != 0);
    if (result == KERN_SUCCESS && seed != NULL)
        *seed = IOSurfaceGetSeed(surface);
    return result;
}

kern_return_t IOSurfaceLock(IOSurfaceRef buffer, IOSurfaceLockOptions options, uint32_t *seed)
{
    return lock_call(buffer, kIOSurfaceTrapLock, options, seed);
}

kern_return_t IOSurfaceUnlock(IOSurfaceRef buffer, IOSurfaceLockOptions options, uint32_t *seed)
{
    return lock_call(buffer, kIOSurfaceTrapUnlock, options, seed);
}

// ---- use ----

void IOSurfaceIncrementUseCount(IOSurfaceRef buffer)
{
    pthread_mutex_lock(&buffer->lock);
    if (buffer->uses < INT32_MAX &&
        (buffer->uses > 0 ||
         connection_trap(kIOSurfaceTrapUse, buffer->info.identifier, 0) == KERN_SUCCESS))
        buffer->uses++;
    pthread_mutex_unlock(&buffer->lock);
}

void IOSurfaceDecrementUseCount(IOSurfaceRef buffer)
{
    pthread_mutex_lock(&buffer->lock);
    if (buffer->uses > 0 && --buffer->uses == 0)
        connection_trap(kIOSurfaceTrapUnuse, buffer->info.identifier, 0);
    pthread_mutex_unlock(&buffer->lock);
}

int32_t IOSurfaceGetUseCount(IOSurfaceRef buffer)
{
    pthread_mutex_lock(&buffer->lock);
    const int32_t uses = buffer->uses;
    pthread_mutex_unlock(&buffer->lock);
    return uses;
}

Boolean IOSurfaceIsInUse(IOSurfaceRef buffer)
{
    return __atomic_load_n(&state_of(buffer)->inUse, __ATOMIC_ACQUIRE) != 0;
}

kern_return_t IOSurfaceSetPurgeable(IOSurfaceRef buffer, uint32_t newState, uint32_t *oldState)
{
    uint32_t before = 0;
    const kern_return_t result =
        connection_call(kIOSurfaceMethodSetPurgeable, buffer->info.identifier, newState, &before);
    if (result == KERN_SUCCESS && oldState != NULL)
        *oldState = before;
    return result;
}

// ---- layout ----

IOSurfaceID IOSurfaceGetID(IOSurfaceRef buffer)
{
    return buffer->info.identifier;
}

size_t IOSurfaceGetAllocSize(IOSurfaceRef buffer)
{
    return (size_t)buffer->info.allocSize;
}

size_t IOSurfaceGetWidth(IOSurfaceRef buffer)
{
    return (size_t)buffer->info.whole.width;
}

size_t IOSurfaceGetHeight(IOSurfaceRef buffer)
{
    return (size_t)buffer->info.whole.height;
}

size_t IOSurfaceGetBytesPerElement(IOSurfaceRef buffer)
{
    return (size_t)buffer->info.whole.bytesPerElement;
}

size_t IOSurfaceGetBytesPerRow(IOSurfaceRef buffer)
{
    return (size_t)buffer->info.whole.bytesPerRow;
}

size_t IOSurfaceGetElementWidth(IOSurfaceRef buffer)
{
    return (size_t)buffer->info.whole.elementWidth;
}

size_t IOSurfaceGetElementHeight(IOSurfaceRef buffer)
{
    return (size_t)buffer->info.whole.elementHeight;
}

void *IOSurfaceGetBaseAddress(IOSurfaceRef buffer)
{
    return address_at(buffer, buffer->info.whole.offset);
}

OSType IOSurfaceGetPixelFormat(IOSurfaceRef buffer)
{
    return buffer->info.pixelFormat;
}

size_t IOSurfaceGetPlaneCount(IOSurfaceRef buffer)
{
    return buffer->info.planeCount;
}

static const struct IOSurfacePlaneInfo *plane_of(IOSurfaceRef surface, size_t index)
{
    static const struct IOSurfacePlaneInfo none;
    if (index < surface->info.planeCount)
        return &surface->info.planes[index];
    return index == 0 ? &surface->info.whole : &none;
}

size_t IOSurfaceGetWidthOfPlane(IOSurfaceRef buffer, size_t planeIndex)
{
    return (size_t)plane_of(buffer, planeIndex)->width;
}

size_t IOSurfaceGetHeightOfPlane(IOSurfaceRef buffer, size_t planeIndex)
{
    return (size_t)plane_of(buffer, planeIndex)->height;
}

size_t IOSurfaceGetBytesPerElementOfPlane(IOSurfaceRef buffer, size_t planeIndex)
{
    return (size_t)plane_of(buffer, planeIndex)->bytesPerElement;
}

size_t IOSurfaceGetBytesPerRowOfPlane(IOSurfaceRef buffer, size_t planeIndex)
{
    return (size_t)plane_of(buffer, planeIndex)->bytesPerRow;
}

size_t IOSurfaceGetElementWidthOfPlane(IOSurfaceRef buffer, size_t planeIndex)
{
    return (size_t)plane_of(buffer, planeIndex)->elementWidth;
}

size_t IOSurfaceGetElementHeightOfPlane(IOSurfaceRef buffer, size_t planeIndex)
{
    return (size_t)plane_of(buffer, planeIndex)->elementHeight;
}

void *IOSurfaceGetBaseAddressOfPlane(IOSurfaceRef buffer, size_t planeIndex)
{
    const struct IOSurfacePlaneInfo *plane = plane_of(buffer, planeIndex);
    return plane->width != 0 ? address_at(buffer, plane->offset) : NULL;
}
