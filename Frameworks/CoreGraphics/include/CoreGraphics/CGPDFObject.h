/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#ifndef COREGRAPHICS_CGPDFOBJECT_H
#define COREGRAPHICS_CGPDFOBJECT_H

#include <CoreGraphics/CGBase.h>

CF_IMPLICIT_BRIDGING_ENABLED
CF_ASSUME_NONNULL_BEGIN

/* The document owns all of these. They are not Core Foundation objects and have no retain or
 * release (claim 14). */
typedef struct CGPDFObject *CGPDFObjectRef;
typedef struct CGPDFArray *CGPDFArrayRef;
typedef struct CGPDFDictionary *CGPDFDictionaryRef;
typedef struct CGPDFStream *CGPDFStreamRef;
typedef struct CGPDFString *CGPDFStringRef;

typedef unsigned char CGPDFBoolean;
typedef long CGPDFInteger;
typedef CGFloat CGPDFReal;

typedef CF_ENUM(int32_t, CGPDFObjectType) {
    kCGPDFObjectTypeNull = 1,
    kCGPDFObjectTypeBoolean = 2,
    kCGPDFObjectTypeInteger = 3,
    kCGPDFObjectTypeReal = 4,
    kCGPDFObjectTypeName = 5,
    kCGPDFObjectTypeString = 6,
    kCGPDFObjectTypeArray = 7,
    kCGPDFObjectTypeDictionary = 8,
    kCGPDFObjectTypeStream = 9,
};

CG_EXTERN CGPDFObjectType CGPDFObjectGetType(CGPDFObjectRef object);
/* `value` points to a variable of the type that `type` names. False if the object is another
 * type, except that an integer can be read as a real. */
CG_EXTERN bool CGPDFObjectGetValue(CGPDFObjectRef object, CGPDFObjectType type,
                                   void *_Nullable value);

CF_ASSUME_NONNULL_END
CF_IMPLICIT_BRIDGING_DISABLED

#endif
