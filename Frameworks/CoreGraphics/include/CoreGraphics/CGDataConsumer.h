/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#ifndef COREGRAPHICS_CGDATACONSUMER_H
#define COREGRAPHICS_CGDATACONSUMER_H

#include <CoreFoundation/CFData.h>
#include <CoreFoundation/CFURL.h>
#include <CoreGraphics/CGBase.h>

CF_IMPLICIT_BRIDGING_ENABLED
CF_ASSUME_NONNULL_BEGIN

/* Where bytes go (claim 76). */
typedef struct CF_BRIDGED_TYPE(id) CGDataConsumer *CGDataConsumerRef;

/* Returns how many bytes it took. */
typedef size_t (*CGDataConsumerPutBytesCallback)(void *_Nullable info, const void *buffer,
                                                 size_t count);
typedef void (*CGDataConsumerReleaseInfoCallback)(void *_Nullable info);

typedef struct CGDataConsumerCallbacks {
    CGDataConsumerPutBytesCallback _Nullable putBytes;
    CGDataConsumerReleaseInfoCallback _Nullable releaseConsumer;
} CGDataConsumerCallbacks;

CG_EXTERN CFTypeID CGDataConsumerGetTypeID(void);
CG_EXTERN CGDataConsumerRef _Nullable CGDataConsumerRetain(CGDataConsumerRef _Nullable consumer);
CG_EXTERN void CGDataConsumerRelease(CGDataConsumerRef _Nullable consumer);

CG_EXTERN CGDataConsumerRef _Nullable CGDataConsumerCreate(void *_Nullable info,
                                                           const CGDataConsumerCallbacks *cbks);
CG_EXTERN CGDataConsumerRef _Nullable CGDataConsumerCreateWithURL(CFURLRef url);
/* Appends to `data`. */
CG_EXTERN CGDataConsumerRef _Nullable CGDataConsumerCreateWithCFData(CFMutableDataRef data);

CF_ASSUME_NONNULL_END
CF_IMPLICIT_BRIDGING_DISABLED

#endif
