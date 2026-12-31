// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// This process's one connection to IOSurface.kext, and its calls (IOSurfaceShared.h). The window
// server has it built in without the framework, and maps for reading only.

#ifndef IOSURFACECONNECTION_H
#define IOSURFACECONNECTION_H

#include <mach/mach.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "IOSurfaceShared.h"

kern_return_t connection_create(const struct IOSurfaceCreateRequest *request,
                                struct IOSurfaceInfo *info);
// kIOSurfaceMethodLookup or kIOSurfaceMethodLookupPort.
kern_return_t connection_look_up(uint32_t method, uint32_t name, struct IOSurfaceInfo *info);
// Methods of a surface with at most one number in and one out.
kern_return_t connection_call(uint32_t method, uint32_t surface, uint32_t in, uint32_t *out);

// kIOSurfaceTrap...
kern_return_t connection_trap(uint32_t trap, uint32_t surface, uint32_t in);

kern_return_t connection_set_values(uint32_t surface, uint32_t edition, const void *bytes,
                                    size_t size);
// `bytes` has room for kIOSurfaceValuesMax.
kern_return_t connection_copy_values(uint32_t surface, void *bytes, size_t *size,
                                     uint32_t *edition);

// NULL: there is no room. `kind` is kIOSurfaceMemory...
void *connection_map(uint32_t surface, uint32_t kind);
void connection_unmap(uint32_t surface, uint32_t kind, void *address);

#endif
