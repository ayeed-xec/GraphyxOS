/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#ifndef COREGRAPHICS_CGPDFDICTIONARY_H
#define COREGRAPHICS_CGPDFDICTIONARY_H

#include <CoreGraphics/CGBase.h>
#include <CoreGraphics/CGPDFObject.h>

CF_IMPLICIT_BRIDGING_ENABLED
CF_ASSUME_NONNULL_BEGIN

CG_EXTERN size_t CGPDFDictionaryGetCount(CGPDFDictionaryRef dict);

/* False if there is no such key or its value is not of that type. */
CG_EXTERN bool CGPDFDictionaryGetObject(CGPDFDictionaryRef dict, const char *key,
                                        CGPDFObjectRef _Nullable *_Nullable value);
CG_EXTERN bool CGPDFDictionaryGetBoolean(CGPDFDictionaryRef dict, const char *key,
                                         CGPDFBoolean *_Nullable value);
CG_EXTERN bool CGPDFDictionaryGetInteger(CGPDFDictionaryRef dict, const char *key,
                                         CGPDFInteger *_Nullable value);
CG_EXTERN bool CGPDFDictionaryGetNumber(CGPDFDictionaryRef dict, const char *key,
                                        CGPDFReal *_Nullable value);
CG_EXTERN bool CGPDFDictionaryGetName(CGPDFDictionaryRef dict, const char *key,
                                      const char *_Nullable *_Nullable value);
CG_EXTERN bool CGPDFDictionaryGetString(CGPDFDictionaryRef dict, const char *key,
                                        CGPDFStringRef _Nullable *_Nullable value);
CG_EXTERN bool CGPDFDictionaryGetArray(CGPDFDictionaryRef dict, const char *key,
                                       CGPDFArrayRef _Nullable *_Nullable value);
CG_EXTERN bool CGPDFDictionaryGetDictionary(CGPDFDictionaryRef dict, const char *key,
                                            CGPDFDictionaryRef _Nullable *_Nullable value);
CG_EXTERN bool CGPDFDictionaryGetStream(CGPDFDictionaryRef dict, const char *key,
                                        CGPDFStreamRef _Nullable *_Nullable value);

typedef void (*CGPDFDictionaryApplierFunction)(const char *key, CGPDFObjectRef value,
                                               void *_Nullable info);

CG_EXTERN void CGPDFDictionaryApplyFunction(CGPDFDictionaryRef dict,
                                            CGPDFDictionaryApplierFunction function,
                                            void *_Nullable info);

#ifdef __BLOCKS__
/* Returns false to stop. */
typedef bool (^CGPDFDictionaryApplierBlock)(const char *key, CGPDFObjectRef value,
                                            void *_Nullable info);

CG_EXTERN void CGPDFDictionaryApplyBlock(CGPDFDictionaryRef dict, CGPDFDictionaryApplierBlock block,
                                         void *_Nullable info) API_AVAILABLE(macos(10.14));
#endif

CF_ASSUME_NONNULL_END
CF_IMPLICIT_BRIDGING_DISABLED

#endif
