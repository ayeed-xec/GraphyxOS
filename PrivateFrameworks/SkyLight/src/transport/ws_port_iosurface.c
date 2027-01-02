// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

#include "ws_port_iosurface.h"

#include <mach_debug/ipc_info.h>
#include <stdlib.h>

#include "IOSurfaceConnection.h"

#define PIXELS_BGRA 0x42475241u // 'BGRA', the pixels of ws_image

// One for a surface, however many windows and programs show it: the kernel gives every mapping of
// it in a process the same address, and the first end would be the end of all.
struct iosurface {
    uint32_t number; // the table's key, never 0
    size_t holders;
    void *address;
};

static bool fits(const struct IOSurfaceInfo *is, const struct ws_surface_info *info, uint64_t max)
{
    return is->planeCount == 0 && is->pixelFormat == PIXELS_BGRA &&
           is->whole.bytesPerElement == sizeof(uint32_t) && is->whole.width == info->width &&
           is->whole.height == info->height && is->whole.bytesPerRow == info->row_bytes &&
           is->whole.offset % sizeof(uint32_t) == 0 && is->allocSize <= max;
}

static struct iosurface *hold(struct ws_table *mapped, uint32_t number)
{
    struct iosurface *surface = ws_table_find(mapped, number);
    if (surface == NULL) {
        surface = ws_table_reserve(mapped, 1) ? calloc(1, sizeof *surface) : NULL;
        if (surface == NULL)
            return NULL;
        surface->number = number;
        surface->address = connection_map(number, kIOSurfaceMemoryPixelsReadOnly);
        if (surface->address == NULL) {
            free(surface);
            return NULL;
        }
        ws_table_add(mapped, surface);
    }
    surface->holders++;
    return surface;
}

bool ws_port_iosurface_map(struct ws_table *mapped, mach_port_t right,
                           const struct ws_surface_info *info, uint64_t max,
                           struct ws_port_mapping *out)
{
    natural_t object = IPC_OTYPE_NONE;
    mach_vm_address_t hidden = 0;
    struct IOSurfaceInfo is;
    if (!MACH_PORT_VALID(right) ||
        mach_port_kobject(mach_task_self(), right, &object, &hidden) != KERN_SUCCESS ||
        object != IPC_OTYPE_IOKIT_IDENT ||
        connection_look_up(kIOSurfaceMethodLookupPort, right, &is) != KERN_SUCCESS)
        return false;
    // The use comes before the mapping: what is in use stays there.
    if (fits(&is, info, max) &&
        connection_trap(kIOSurfaceTrapUse, is.identifier, 0) == KERN_SUCCESS) {
        const struct iosurface *surface = hold(mapped, is.identifier);
        if (surface != NULL) {
            const mach_vm_address_t address = (uintptr_t)surface->address;
            *out = (struct ws_port_mapping){.address = address,
                                            .size = is.allocSize,
                                            .pixels = address + is.whole.offset,
                                            .iosurface = is.identifier};
            return true;
        }
        connection_trap(kIOSurfaceTrapUnuse, is.identifier, 0);
    }
    connection_call(kIOSurfaceMethodRelease, is.identifier, 0, NULL);
    return false;
}

void ws_port_iosurface_unmap(struct ws_table *mapped, const struct ws_port_mapping *mapping)
{
    struct iosurface *surface = ws_table_find(mapped, mapping->iosurface);
    if (--surface->holders == 0) {
        connection_unmap(surface->number, kIOSurfaceMemoryPixelsReadOnly, surface->address);
        ws_table_remove(mapped, surface);
        free(surface);
    }
    connection_trap(kIOSurfaceTrapUnuse, mapping->iosurface, 0);
    connection_call(kIOSurfaceMethodRelease, mapping->iosurface, 0, NULL);
}
