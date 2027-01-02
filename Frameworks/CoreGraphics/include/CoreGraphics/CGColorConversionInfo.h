/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#ifndef COREGRAPHICS_CGCOLORCONVERSIONINFO_H
#define COREGRAPHICS_CGCOLORCONVERSIONINFO_H

#include <CoreFoundation/CFDictionary.h>
#include <CoreFoundation/CFError.h>
#include <CoreFoundation/CFString.h>
#include <CoreGraphics/CGBase.h>
#include <CoreGraphics/CGColorSpace.h>
#include <CoreGraphics/CGImage.h>
#include <CoreGraphics/CGToneMapping.h>

#include <stdarg.h>

CF_IMPLICIT_BRIDGING_ENABLED
CF_ASSUME_NONNULL_BEGIN

/* A conversion from one colour space to another, prepared once and used many times. */
typedef const struct CF_BRIDGED_TYPE(id) CGColorConversionInfo *CGColorConversionInfoRef;

/* What a step of a list does with its space: go from it, to it, or through it. The values are not
 * documented and wait for coregraphics/types:enum. */
typedef uint32_t CGColorConversionInfoTransformType;

/* The layout of a buffer for CGColorConversionInfoConvertData. */
typedef struct {
    uint32_t version;
    CGBitmapInfo bitmapInfo;
    size_t bitsPerComponent;
    size_t bitsPerPixel;
    size_t bytesPerRow;
} CGColorBufferFormat;

/* Keys of the options dictionaries. */
CG_EXTERN CFStringRef const kCGColorConversionBlackPointCompensation API_AVAILABLE(macos(10.12));
CG_EXTERN CFStringRef const kCGColorConversionTRCSize API_AVAILABLE(macos(10.13));

CG_EXTERN CFTypeID CGColorConversionInfoGetTypeID(void);
CG_EXTERN CGColorConversionInfoRef _Nullable CGColorConversionInfoCreate(CGColorSpaceRef src,
                                                                         CGColorSpaceRef dst)
    API_AVAILABLE(macos(10.12));
CG_EXTERN CGColorConversionInfoRef _Nullable CGColorConversionInfoCreateWithOptions(
    CGColorSpaceRef src, CGColorSpaceRef dst, CFDictionaryRef _Nullable options)
    API_AVAILABLE(macos(10.14.6));
/* Groups of a space, a transform type and an intent. NULL ends the list. */
CG_EXTERN CGColorConversionInfoRef _Nullable CGColorConversionInfoCreateFromList(
    CFDictionaryRef _Nullable options, CGColorSpaceRef _Nullable space,
    CGColorConversionInfoTransformType type, CGColorRenderingIntent intent, ...)
    API_AVAILABLE(macos(10.12));
CG_EXTERN CGColorConversionInfoRef _Nullable CGColorConversionInfoCreateFromListWithArguments(
    CFDictionaryRef _Nullable options, CGColorSpaceRef _Nullable space,
    CGColorConversionInfoTransformType type, CGColorRenderingIntent intent, va_list args)
    API_AVAILABLE(macos(10.13));
/* A headroom is how much brighter than white the brightest value is, as a factor. */
CG_EXTERN CGColorConversionInfoRef _Nullable CGColorConversionInfoCreateForToneMapping(
    CGColorSpaceRef source, float source_headroom, CGColorSpaceRef target, float target_headroom,
    CGToneMapping method, CFDictionaryRef _Nullable options, CFErrorRef _Nullable *_Nullable error)
    API_AVAILABLE(macos(15.0));

/* False when one of the formats cannot be converted. */
CG_EXTERN bool
CGColorConversionInfoConvertData(CGColorConversionInfoRef _Nullable info, size_t width,
                                 size_t height, void *dst_data, CGColorBufferFormat dst_format,
                                 const void *src_data, CGColorBufferFormat src_format,
                                 CFDictionaryRef _Nullable options) API_AVAILABLE(macos(15.0));

CF_ASSUME_NONNULL_END
CF_IMPLICIT_BRIDGING_DISABLED

#endif
