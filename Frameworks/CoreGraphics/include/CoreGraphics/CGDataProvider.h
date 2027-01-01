/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#ifndef COREGRAPHICS_CGDATAPROVIDER_H
#define COREGRAPHICS_CGDATAPROVIDER_H

#include <CoreFoundation/CFData.h>
#include <CoreFoundation/CFURL.h>
#include <CoreGraphics/CGBase.h>

CF_IMPLICIT_BRIDGING_ENABLED
CF_ASSUME_NONNULL_BEGIN

/* Where bytes come from (claim 76). */
typedef struct CF_BRIDGED_TYPE(id) CGDataProvider *CGDataProviderRef;

/* Copies up to `count` bytes and returns how many; 0 at the end. */
typedef size_t (*CGDataProviderGetBytesCallback)(void *_Nullable info, void *buffer, size_t count);
/* Returns how many bytes it passed over. */
typedef off_t (*CGDataProviderSkipForwardCallback)(void *_Nullable info, off_t count);
typedef void (*CGDataProviderRewindCallback)(void *_Nullable info);
typedef void (*CGDataProviderReleaseInfoCallback)(void *_Nullable info);

/* For bytes that are read from front to back. `version` is 0. */
typedef struct CGDataProviderSequentialCallbacks {
    unsigned int version;
    CGDataProviderGetBytesCallback _Nullable getBytes;
    CGDataProviderSkipForwardCallback _Nullable skipForward;
    CGDataProviderRewindCallback _Nullable rewind;
    CGDataProviderReleaseInfoCallback _Nullable releaseInfo;
} CGDataProviderSequentialCallbacks;

typedef const void *_Nullable (*CGDataProviderGetBytePointerCallback)(void *_Nullable info);
typedef void (*CGDataProviderReleaseBytePointerCallback)(void *_Nullable info, const void *pointer);
typedef size_t (*CGDataProviderGetBytesAtPositionCallback)(void *_Nullable info, void *buffer,
                                                           off_t pos, size_t cnt);

/* For bytes that can be read anywhere. One of `getBytePointer` and `getBytesAtPosition` is
 * enough; the pointer is used if both are there. `version` is 0. */
typedef struct CGDataProviderDirectCallbacks {
    unsigned int version;
    CGDataProviderGetBytePointerCallback _Nullable getBytePointer;
    CGDataProviderReleaseBytePointerCallback _Nullable releaseBytePointer;
    CGDataProviderGetBytesAtPositionCallback _Nullable getBytesAtPosition;
    CGDataProviderReleaseInfoCallback _Nullable releaseInfo;
} CGDataProviderDirectCallbacks;

typedef void (*CGDataProviderReleaseDataCallback)(void *_Nullable info, const void *data,
                                                  size_t size);

CG_EXTERN CFTypeID CGDataProviderGetTypeID(void);
CG_EXTERN CGDataProviderRef _Nullable CGDataProviderRetain(CGDataProviderRef _Nullable provider);
CG_EXTERN void CGDataProviderRelease(CGDataProviderRef _Nullable provider);

CG_EXTERN CGDataProviderRef _Nullable CGDataProviderCreateSequential(
    void *_Nullable info, const CGDataProviderSequentialCallbacks *callbacks);
CG_EXTERN CGDataProviderRef _Nullable CGDataProviderCreateDirect(
    void *_Nullable info, off_t size, const CGDataProviderDirectCallbacks *callbacks);
/* `data` stays the caller's until `releaseData` is called. */
CG_EXTERN CGDataProviderRef _Nullable CGDataProviderCreateWithData(
    void *_Nullable info, const void *data, size_t size,
    CGDataProviderReleaseDataCallback _Nullable releaseData);
CG_EXTERN CGDataProviderRef _Nullable CGDataProviderCreateWithCFData(CFDataRef data);
CG_EXTERN CGDataProviderRef _Nullable CGDataProviderCreateWithURL(CFURLRef url);
CG_EXTERN CGDataProviderRef _Nullable CGDataProviderCreateWithFilename(const char *filename);

/* All the bytes. */
CG_EXTERN CFDataRef _Nullable CGDataProviderCopyData(CGDataProviderRef _Nullable provider);
CG_EXTERN void *_Nullable CGDataProviderGetInfo(CGDataProviderRef _Nullable provider)
    API_AVAILABLE(macos(10.13));

CF_ASSUME_NONNULL_END
CF_IMPLICIT_BRIDGING_DISABLED

#endif
