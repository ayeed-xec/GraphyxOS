// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// Pixels that several processes have at once. Docs/design/IOSURFACE.md says what is not here yet.

#ifndef IOSURFACEREF_H
#define IOSURFACEREF_H

#include <CoreFoundation/CoreFoundation.h>
#include <IOSurface/IOSurfaceTypes.h>
#include <mach/mach.h>

CF_EXTERN_C_BEGIN
CF_ASSUME_NONNULL_BEGIN
CF_IMPLICIT_BRIDGING_ENABLED

typedef struct CF_BRIDGED_TYPE(IOSurface) __IOSurface *IOSurfaceRef;

// What a surface is made with. All are numbers unless it says otherwise.
extern const CFStringRef kIOSurfaceAllocSize;
extern const CFStringRef kIOSurfaceWidth;  // pixels
extern const CFStringRef kIOSurfaceHeight; // pixels
extern const CFStringRef kIOSurfaceBytesPerRow;
extern const CFStringRef kIOSurfaceBytesPerElement;
extern const CFStringRef kIOSurfaceElementWidth;  // pixels, 1 without it
extern const CFStringRef kIOSurfaceElementHeight; // the same
extern const CFStringRef kIOSurfaceOffset;        // of the first pixel, in bytes
extern const CFStringRef kIOSurfacePixelFormat;   // OSType
extern const CFStringRef kIOSurfaceCacheMode;     // one of kIOSurfaceMap...Cache
extern const CFStringRef kIOSurfaceIsGlobal;      // CFBoolean: anybody finds it by its number
extern const CFStringRef kIOSurfacePixelSizeCastingAllowed; // CFBoolean, true without it
extern const CFStringRef kIOSurfaceName;                    // CFString

extern const CFStringRef kIOSurfacePlaneInfo; // CFArray of CFDictionary, with these:
extern const CFStringRef kIOSurfacePlaneWidth;
extern const CFStringRef kIOSurfacePlaneHeight;
extern const CFStringRef kIOSurfacePlaneBytesPerRow;
extern const CFStringRef kIOSurfacePlaneOffset; // from the base of the surface
extern const CFStringRef kIOSurfacePlaneSize;
extern const CFStringRef kIOSurfacePlaneBase; // another name of kIOSurfacePlaneOffset
extern const CFStringRef kIOSurfacePlaneBytesPerElement;
extern const CFStringRef kIOSurfacePlaneElementWidth;
extern const CFStringRef kIOSurfacePlaneElementHeight;

// To attach with IOSurfaceSetValue.
extern const CFStringRef kIOSurfaceColorSpace; // what CGColorSpaceCopyPropertyList gives

CFTypeID IOSurfaceGetTypeID(void);

// NULL: no such surface can be, or there is no memory.
IOSurfaceRef _Nullable IOSurfaceCreate(CFDictionaryRef properties) CF_RETURNS_RETAINED;
// Only one that this process has already, or that was made with kIOSurfaceIsGlobal.
IOSurfaceRef _Nullable IOSurfaceLookup(IOSurfaceID csid) CF_RETURNS_RETAINED;
IOSurfaceID IOSurfaceGetID(IOSurfaceRef buffer);

// Around everything that the CPU does with the pixels. It keeps nobody out. A seed that is another
// one than the last time says that somebody wrote since.
kern_return_t IOSurfaceLock(IOSurfaceRef buffer, IOSurfaceLockOptions options,
                            uint32_t *_Nullable seed);
kern_return_t IOSurfaceUnlock(IOSurfaceRef buffer, IOSurfaceLockOptions options,
                              uint32_t *_Nullable seed);

size_t IOSurfaceGetAllocSize(IOSurfaceRef buffer);
size_t IOSurfaceGetWidth(IOSurfaceRef buffer);
size_t IOSurfaceGetHeight(IOSurfaceRef buffer);
size_t IOSurfaceGetBytesPerElement(IOSurfaceRef buffer);
size_t IOSurfaceGetBytesPerRow(IOSurfaceRef buffer);
void *IOSurfaceGetBaseAddress(IOSurfaceRef buffer); // of the first pixel
size_t IOSurfaceGetElementWidth(IOSurfaceRef buffer);
size_t IOSurfaceGetElementHeight(IOSurfaceRef buffer);
OSType IOSurfaceGetPixelFormat(IOSurfaceRef buffer);
uint32_t IOSurfaceGetSeed(IOSurfaceRef buffer);

// 0 for a surface that was made without planes. Plane 0 of that is the whole.
size_t IOSurfaceGetPlaneCount(IOSurfaceRef buffer);
size_t IOSurfaceGetWidthOfPlane(IOSurfaceRef buffer, size_t planeIndex);
size_t IOSurfaceGetHeightOfPlane(IOSurfaceRef buffer, size_t planeIndex);
size_t IOSurfaceGetBytesPerElementOfPlane(IOSurfaceRef buffer, size_t planeIndex);
size_t IOSurfaceGetBytesPerRowOfPlane(IOSurfaceRef buffer, size_t planeIndex);
void *_Nullable IOSurfaceGetBaseAddressOfPlane(IOSurfaceRef buffer, size_t planeIndex);
size_t IOSurfaceGetElementWidthOfPlane(IOSurfaceRef buffer, size_t planeIndex);
size_t IOSurfaceGetElementHeightOfPlane(IOSurfaceRef buffer, size_t planeIndex);

// Property lists that go with the surface to every process that has it.
void IOSurfaceSetValue(IOSurfaceRef buffer, CFStringRef key, CFTypeRef value);
CFTypeRef _Nullable IOSurfaceCopyValue(IOSurfaceRef buffer, CFStringRef key) CF_RETURNS_RETAINED;
void IOSurfaceRemoveValue(IOSurfaceRef buffer, CFStringRef key);
void IOSurfaceSetValues(IOSurfaceRef buffer, CFDictionaryRef keysAndValues);
CFDictionaryRef _Nullable IOSurfaceCopyAllValues(IOSurfaceRef buffer) CF_RETURNS_RETAINED;
void IOSurfaceRemoveAllValues(IOSurfaceRef buffer);

// A send right. Whoever gets it has the surface, and it lives as long as the right does.
mach_port_t IOSurfaceCreateMachPort(IOSurfaceRef buffer);
// The right stays the caller's.
IOSurfaceRef _Nullable IOSurfaceLookupFromMachPort(mach_port_t port) CF_RETURNS_RETAINED;

size_t IOSurfaceGetPropertyMaximum(CFStringRef property); // 0: there is none
size_t IOSurfaceGetPropertyAlignment(CFStringRef property);
size_t IOSurfaceAlignProperty(CFStringRef property, size_t value);

// The count is this process's own. The surface is in use while any process has one.
void IOSurfaceIncrementUseCount(IOSurfaceRef buffer);
void IOSurfaceDecrementUseCount(IOSurfaceRef buffer);
int32_t IOSurfaceGetUseCount(IOSurfaceRef buffer);
Boolean IOSurfaceIsInUse(IOSurfaceRef buffer);

Boolean IOSurfaceAllowsPixelSizeCasting(IOSurfaceRef buffer);
kern_return_t IOSurfaceSetPurgeable(IOSurfaceRef buffer, uint32_t newState,
                                    uint32_t *_Nullable oldState);

CF_IMPLICIT_BRIDGING_DISABLED
CF_ASSUME_NONNULL_END
CF_EXTERN_C_END

#endif
