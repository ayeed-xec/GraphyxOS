/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#ifndef COREGRAPHICS_CGPDFSTRING_H
#define COREGRAPHICS_CGPDFSTRING_H

#include <CoreFoundation/CFDate.h>
#include <CoreFoundation/CFString.h>
#include <CoreGraphics/CGBase.h>
#include <CoreGraphics/CGPDFObject.h>

CF_IMPLICIT_BRIDGING_ENABLED
CF_ASSUME_NONNULL_BEGIN

/* The bytes as they are in the file, which need not be text. */
CG_EXTERN size_t CGPDFStringGetLength(CGPDFStringRef string);
CG_EXTERN const unsigned char *_Nullable CGPDFStringGetBytePtr(CGPDFStringRef string);

/* The bytes read as PDF text or as a PDF date. */
CG_EXTERN CFStringRef _Nullable CGPDFStringCopyTextString(CGPDFStringRef string);
CG_EXTERN CFDateRef _Nullable CGPDFStringCopyDate(CGPDFStringRef string);

CF_ASSUME_NONNULL_END
CF_IMPLICIT_BRIDGING_DISABLED

#endif
