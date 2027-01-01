/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#ifndef COREGRAPHICS_CGPDFPAGE_H
#define COREGRAPHICS_CGPDFPAGE_H

#include <CoreGraphics/CGAffineTransform.h>
#include <CoreGraphics/CGBase.h>
#include <CoreGraphics/CGGeometry.h>
#include <CoreGraphics/CGPDFDocument.h>

CF_IMPLICIT_BRIDGING_ENABLED
CF_ASSUME_NONNULL_BEGIN

/* The five boxes of ISO 32000-1, 14.11.2. */
typedef CF_ENUM(int32_t, CGPDFBox) {
    kCGPDFMediaBox = 0,
    kCGPDFCropBox = 1,
    kCGPDFBleedBox = 2,
    kCGPDFTrimBox = 3,
    kCGPDFArtBox = 4,
};

CG_EXTERN CFTypeID CGPDFPageGetTypeID(void);
CG_EXTERN CGPDFPageRef _Nullable CGPDFPageRetain(CGPDFPageRef _Nullable page);
CG_EXTERN void CGPDFPageRelease(CGPDFPageRef _Nullable page);

CG_EXTERN CGPDFDocumentRef _Nullable CGPDFPageGetDocument(CGPDFPageRef _Nullable page);
CG_EXTERN size_t CGPDFPageGetPageNumber(CGPDFPageRef _Nullable page);
/* A box that the page does not have is the one it defaults to. */
CG_EXTERN CGRect CGPDFPageGetBoxRect(CGPDFPageRef _Nullable page, CGPDFBox box);
/* Degrees, clockwise. */
CG_EXTERN int CGPDFPageGetRotationAngle(CGPDFPageRef _Nullable page);
/* Fits the box into `rect`. It shrinks a page and never makes it larger. */
CG_EXTERN CGAffineTransform CGPDFPageGetDrawingTransform(CGPDFPageRef _Nullable page, CGPDFBox box,
                                                         CGRect rect, int rotate,
                                                         bool preserveAspectRatio);
CG_EXTERN CGPDFDictionaryRef _Nullable CGPDFPageGetDictionary(CGPDFPageRef _Nullable page);

CF_ASSUME_NONNULL_END
CF_IMPLICIT_BRIDGING_DISABLED

#endif
