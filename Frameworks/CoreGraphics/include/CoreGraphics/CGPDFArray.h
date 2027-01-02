/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#ifndef COREGRAPHICS_CGPDFARRAY_H
#define COREGRAPHICS_CGPDFARRAY_H

#include <CoreGraphics/CGBase.h>
#include <CoreGraphics/CGPDFObject.h>

CF_IMPLICIT_BRIDGING_ENABLED
CF_ASSUME_NONNULL_BEGIN

CG_EXTERN size_t CGPDFArrayGetCount(CGPDFArrayRef array);

/* False if there is no such element or it is not of that type. */
CG_EXTERN bool CGPDFArrayGetObject(CGPDFArrayRef array, size_t index,
                                   CGPDFObjectRef _Nullable *_Nullable value);
CG_EXTERN bool CGPDFArrayGetNull(CGPDFArrayRef array, size_t index);
CG_EXTERN bool CGPDFArrayGetBoolean(CGPDFArrayRef array, size_t index,
                                    CGPDFBoolean *_Nullable value);
CG_EXTERN bool CGPDFArrayGetInteger(CGPDFArrayRef array, size_t index,
                                    CGPDFInteger *_Nullable value);
CG_EXTERN bool CGPDFArrayGetNumber(CGPDFArrayRef array, size_t index, CGPDFReal *_Nullable value);
CG_EXTERN bool CGPDFArrayGetName(CGPDFArrayRef array, size_t index,
                                 const char *_Nullable *_Nullable value);
CG_EXTERN bool CGPDFArrayGetString(CGPDFArrayRef array, size_t index,
                                   CGPDFStringRef _Nullable *_Nullable value);
CG_EXTERN bool CGPDFArrayGetArray(CGPDFArrayRef array, size_t index,
                                  CGPDFArrayRef _Nullable *_Nullable value);
CG_EXTERN bool CGPDFArrayGetDictionary(CGPDFArrayRef array, size_t index,
                                       CGPDFDictionaryRef _Nullable *_Nullable value);
CG_EXTERN bool CGPDFArrayGetStream(CGPDFArrayRef array, size_t index,
                                   CGPDFStreamRef _Nullable *_Nullable value);

#ifdef __BLOCKS__
/* Returns false to stop. */
typedef bool (^CGPDFArrayApplierBlock)(size_t index, CGPDFObjectRef value, void *_Nullable info);

CG_EXTERN void CGPDFArrayApplyBlock(CGPDFArrayRef array, CGPDFArrayApplierBlock block,
                                    void *_Nullable info) API_AVAILABLE(macos(10.14));
#endif

CF_ASSUME_NONNULL_END
CF_IMPLICIT_BRIDGING_DISABLED

#endif
