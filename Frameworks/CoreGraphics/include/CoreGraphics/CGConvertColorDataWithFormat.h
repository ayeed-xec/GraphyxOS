/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#ifndef COREGRAPHICS_CGCONVERTCOLORDATAWITHFORMAT_H
#define COREGRAPHICS_CGCONVERTCOLORDATAWITHFORMAT_H

#include <CoreFoundation/CFDictionary.h>
#include <CoreGraphics/CGBase.h>
#include <CoreGraphics/CGColorSpace.h>
#include <CoreGraphics/CGImage.h>

CF_IMPLICIT_BRIDGING_ENABLED
CF_ASSUME_NONNULL_BEGIN

/* The layout of a buffer and how to read its colours. */
typedef struct {
    uint32_t version;
    CFTypeRef _Null_unspecified colorspace_info;
    CGBitmapInfo bitmap_info;
    size_t bits_per_component;
    size_t bytes_per_row;
    CGColorRenderingIntent intent;
    CGFloat *_Null_unspecified decode;
} CGColorDataFormat;

CG_EXTERN bool CGConvertColorDataWithFormat(size_t width, size_t height,
                                            void *_Null_unspecified dst_data,
                                            CGColorDataFormat dst_format,
                                            void *_Null_unspecified src_data,
                                            CGColorDataFormat src_format,
                                            CFDictionaryRef _Null_unspecified options);

CF_ASSUME_NONNULL_END
CF_IMPLICIT_BRIDGING_DISABLED

#endif
