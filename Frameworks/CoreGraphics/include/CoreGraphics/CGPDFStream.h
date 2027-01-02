/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#ifndef COREGRAPHICS_CGPDFSTREAM_H
#define COREGRAPHICS_CGPDFSTREAM_H

#include <CoreFoundation/CFData.h>
#include <CoreGraphics/CGBase.h>
#include <CoreGraphics/CGPDFObject.h>

CF_IMPLICIT_BRIDGING_ENABLED
CF_ASSUME_NONNULL_BEGIN

/* What the bytes of CGPDFStreamCopyData are: decoded, or still a picture file. */
typedef CF_ENUM(int32_t, CGPDFDataFormat) {
    CGPDFDataFormatRaw = 0,
    CGPDFDataFormatJPEGEncoded = 1,
    CGPDFDataFormatJPEG2000 = 2,
};

CG_EXTERN CGPDFDictionaryRef _Nullable CGPDFStreamGetDictionary(CGPDFStreamRef stream);
CG_EXTERN CFDataRef _Nullable CGPDFStreamCopyData(CGPDFStreamRef stream, CGPDFDataFormat *format);

CF_ASSUME_NONNULL_END
CF_IMPLICIT_BRIDGING_DISABLED

#endif
