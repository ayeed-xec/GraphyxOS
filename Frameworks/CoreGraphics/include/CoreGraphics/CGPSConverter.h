/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#ifndef COREGRAPHICS_CGPSCONVERTER_H
#define COREGRAPHICS_CGPSCONVERTER_H

#include <CoreFoundation/CFDictionary.h>
#include <CoreFoundation/CFString.h>
#include <CoreGraphics/CGBase.h>
#include <CoreGraphics/CGDataConsumer.h>
#include <CoreGraphics/CGDataProvider.h>

CF_IMPLICIT_BRIDGING_ENABLED
CF_ASSUME_NONNULL_BEGIN

/* Makes PDF from PostScript. */
typedef struct CF_BRIDGED_TYPE(id) CGPSConverter *CGPSConverterRef;

typedef void (*CGPSConverterBeginDocumentCallback)(void *_Nullable info);
typedef void (*CGPSConverterEndDocumentCallback)(void *_Nullable info, bool success);
typedef void (*CGPSConverterBeginPageCallback)(void *_Nullable info, size_t pageNumber,
                                               CFDictionaryRef pageInfo);
typedef void (*CGPSConverterEndPageCallback)(void *_Nullable info, size_t pageNumber,
                                             CFDictionaryRef pageInfo);
typedef void (*CGPSConverterProgressCallback)(void *_Nullable info);
typedef void (*CGPSConverterMessageCallback)(void *_Nullable info, CFStringRef message);
typedef void (*CGPSConverterReleaseInfoCallback)(void *_Nullable info);

/* `version` is 0. */
typedef struct CGPSConverterCallbacks {
    unsigned int version;
    CGPSConverterBeginDocumentCallback _Nullable beginDocument;
    CGPSConverterEndDocumentCallback _Nullable endDocument;
    CGPSConverterBeginPageCallback _Nullable beginPage;
    CGPSConverterEndPageCallback _Nullable endPage;
    CGPSConverterProgressCallback _Nullable noteProgress;
    CGPSConverterMessageCallback _Nullable noteMessage;
    CGPSConverterReleaseInfoCallback _Nullable releaseInfo;
} CGPSConverterCallbacks;

CG_EXTERN CFTypeID CGPSConverterGetTypeID(void);
CG_EXTERN CGPSConverterRef _Nullable CGPSConverterCreate(void *_Nullable info,
                                                         const CGPSConverterCallbacks *callbacks,
                                                         CFDictionaryRef _Nullable options);
/* One conversion at a time. */
CG_EXTERN bool CGPSConverterConvert(CGPSConverterRef _Nullable converter,
                                    CGDataProviderRef provider, CGDataConsumerRef consumer,
                                    CFDictionaryRef _Nullable options);
CG_EXTERN bool CGPSConverterAbort(CGPSConverterRef _Nullable converter);
CG_EXTERN bool CGPSConverterIsConverting(CGPSConverterRef _Nullable converter);

CF_ASSUME_NONNULL_END
CF_IMPLICIT_BRIDGING_DISABLED

#endif
