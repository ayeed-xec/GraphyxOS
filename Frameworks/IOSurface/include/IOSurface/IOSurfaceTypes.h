// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

#ifndef IOSURFACETYPES_H
#define IOSURFACETYPES_H

#include <IOKit/IOReturn.h>
#include <IOKit/IOTypes.h>
#include <stdint.h>

typedef uint32_t IOSurfaceID;

typedef enum __attribute__((flag_enum))
    : uint32_t {
          kIOSurfaceLockReadOnly = 0x00000001, // the seed stays, and nothing is written
          kIOSurfaceLockAvoidSync =
              0x00000002, // rather kIOReturnCannotLock than wait for a device's copy
      } IOSurfaceLockOptions;

typedef enum : uint32_t {
    kIOSurfacePurgeableNonVolatile = 0,
    kIOSurfacePurgeableVolatile = 1, // the machine may take the memory
    kIOSurfacePurgeableEmpty = 2,
    kIOSurfacePurgeableKeepCurrent = 3, // only a question
} IOSurfacePurgeabilityState;

// For kIOSurfaceCacheMode.
enum : uint32_t {
    kIOSurfaceDefaultCache = 0,
    kIOSurfaceInhibitCache = 1,
    kIOSurfaceWriteThruCache = 2,
    kIOSurfaceCopybackCache = 3,
    kIOSurfaceWriteCombineCache = 4,
    kIOSurfaceCopybackInnerCache = 5,
    kIOSurfaceMapCacheShift = 8,
    kIOSurfaceMapDefaultCache = kIOSurfaceDefaultCache << kIOSurfaceMapCacheShift,
    kIOSurfaceMapInhibitCache = kIOSurfaceInhibitCache << kIOSurfaceMapCacheShift,
    kIOSurfaceMapWriteThruCache = kIOSurfaceWriteThruCache << kIOSurfaceMapCacheShift,
    kIOSurfaceMapCopybackCache = kIOSurfaceCopybackCache << kIOSurfaceMapCacheShift,
    kIOSurfaceMapWriteCombineCache = kIOSurfaceWriteCombineCache << kIOSurfaceMapCacheShift,
    kIOSurfaceMapCopybackInnerCache = kIOSurfaceCopybackInnerCache << kIOSurfaceMapCacheShift,
};

#endif
