/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#ifndef IOSURFACESHARED_H
#define IOSURFACESHARED_H

#include <stdint.h>

/*
 * Between IOSurface.framework and IOSurface.kext (Docs/design/IOSURFACE.md). The
 * window server uses it as well. The service is IOSurfaceRoot, and every process has one connection
 * of type 0.
 */

struct IOSurfacePlaneInfo {
    uint64_t width, height;
    uint64_t elementWidth, elementHeight;
    uint64_t bytesPerElement;
    uint64_t bytesPerRow;
    uint64_t offset;
    uint64_t size;
};
#define kIOSurfaceSharedPlanes 4

enum {
    kIOSurfaceCreateGlobal = 1, /* its number is enough for any process */
    kIOSurfaceCreateOffsetsGiven = 2,
    kIOSurfaceCreateNoCasting = 4, /* kept for who asks; the kernel does nothing with it */
};

struct IOSurfaceCreateRequest { /* 0 in what was not asked for */
    struct IOSurfacePlaneInfo whole;
    struct IOSurfacePlaneInfo planes[kIOSurfaceSharedPlanes];
    uint64_t allocSize;
    uint32_t planeCount;
    uint32_t pixelFormat;
    uint32_t cacheMode; /* as kIOSurfaceMapCacheMode: kIOMap...Cache >> kIOMapCacheShift */
    uint32_t flags;
};

struct IOSurfaceInfo {
    struct IOSurfacePlaneInfo whole;
    struct IOSurfacePlaneInfo planes[kIOSurfaceSharedPlanes];
    uint64_t allocSize;
    uint32_t planeCount;
    uint32_t pixelFormat;
    uint32_t cacheMode;
    uint32_t identifier;
    uint32_t flags; /* as in the request */
    uint32_t zero;
};

/* A process has a reference for each create and each lookup, and gives it back with
 * a release. With the last one goes everything else it has done to that surface. */
enum {
    kIOSurfaceMethodCreate,       /* struct in: IOSurfaceCreateRequest, out: IOSurfaceInfo */
    kIOSurfaceMethodLookup,       /* in: number; struct out: IOSurfaceInfo */
    kIOSurfaceMethodLookupPort,   /* in: name of a send right; struct out: IOSurfaceInfo */
    kIOSurfaceMethodRelease,      /* in: number */
    kIOSurfaceMethodMakePort,     /* in: number; out: name of a new send right */
    kIOSurfaceMethodSetPurgeable, /* in: number, state; out: the state before */
    kIOSurfaceMethodSetValues,    /* in: number, edition; struct in: bytes, all from now on */
    kIOSurfaceMethodCopyValues,   /* in: number; struct out: bytes; out: how many, edition */
    kIOSurfaceMethodCount
};
/* What is done for each frame goes by iokit_user_client_trap, which sends no message. */
enum {
    kIOSurfaceTrapLock,   /* number, 1 for reading only */
    kIOSurfaceTrapUnlock, /* the same */
    kIOSurfaceTrapUse,    /* number */
    kIOSurfaceTrapUnuse,  /* number */
    kIOSurfaceTrapCount
};
#define kIOSurfaceValuesMax 65536
/* The edition is one more after each kIOSurfaceMethodSetValues. With another one than the
 * surface has it is kIOReturnBusy: somebody else changed the values since they were read. */

/* Memory types: the surface's number times four, and one of these. */
enum {
    kIOSurfaceMemoryPixels,
    kIOSurfaceMemoryPixelsReadOnly,
    kIOSurfaceMemoryState, /* struct IOSurfaceState, for reading */
};
struct IOSurfaceState { /* the start of a page; the kernel writes each with one store */
    uint32_t seed;
    uint32_t useCount; /* of all processes */
    uint32_t inUse;    /* 0 or 1: a use count, or a right that is somewhere */
    uint32_t purgeable;
};
#define kIOSurfaceNumberMax 0x3fffffffu

#endif
