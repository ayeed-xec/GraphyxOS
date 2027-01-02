/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#ifndef COREGRAPHICS_CGPDFCONTENTSTREAM_H
#define COREGRAPHICS_CGPDFCONTENTSTREAM_H

#include <CoreFoundation/CFArray.h>
#include <CoreGraphics/CGBase.h>
#include <CoreGraphics/CGPDFObject.h>
#include <CoreGraphics/CGPDFPage.h>

CF_IMPLICIT_BRIDGING_ENABLED
CF_ASSUME_NONNULL_BEGIN

/* The streams of a page, or one stream, with the resources they name. */
typedef struct CGPDFContentStream *CGPDFContentStreamRef;

CG_EXTERN CGPDFContentStreamRef CGPDFContentStreamCreateWithPage(CGPDFPageRef page);
CG_EXTERN CGPDFContentStreamRef CGPDFContentStreamCreateWithStream(
    CGPDFStreamRef stream, CGPDFDictionaryRef streamResources, CGPDFContentStreamRef parent);
CG_EXTERN CGPDFContentStreamRef CGPDFContentStreamRetain(CGPDFContentStreamRef cs);
CG_EXTERN void CGPDFContentStreamRelease(CGPDFContentStreamRef cs);

/* CGPDFStreamRefs, which are not objects. */
CG_EXTERN CFArrayRef _Nullable CGPDFContentStreamGetStreams(CGPDFContentStreamRef cs);
/* Looks in the parent too. */
CG_EXTERN CGPDFObjectRef _Nullable CGPDFContentStreamGetResource(CGPDFContentStreamRef cs,
                                                                 const char *category,
                                                                 const char *name);

CF_ASSUME_NONNULL_END
CF_IMPLICIT_BRIDGING_DISABLED

#endif
