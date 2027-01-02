// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

#ifndef SURFACE_H
#define SURFACE_H

#include <CoreFoundation/CFRuntime.h>
#include <IOSurface/IOSurfaceRef.h>
#include <pthread.h>
#include <stdbool.h>

#include "IOSurfaceShared.h"

// One for a surface in a process, however often it was looked up.
struct __IOSurface {
    CFRuntimeBase base;
    struct IOSurfaceInfo info;
    pthread_mutex_t lock;                 // of what follows
    void *_Atomic pixels;                 // NULL until somebody asks
    struct IOSurfaceState *_Atomic state; // the same
    int32_t uses;                         // the kernel knows only whether there are any
};

// Takes the reference that the kernel gave with `info`.
IOSurfaceRef surface_from(const struct IOSurfaceInfo *info);

extern CFTypeRef _CFTryRetain(CFTypeRef cf); // CoreFoundation's; NULL: its last holder has gone
extern Boolean _CFIsDeallocating(CFTypeRef cf);
extern void _CFRuntimeBridgeTypeToClass(CFTypeID type, const void *class);

// false: there can be no such surface.
bool properties_read(CFDictionaryRef properties, struct IOSurfaceCreateRequest *request);

#endif
