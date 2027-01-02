/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#ifndef COREGRAPHICS_CGPDFDOCUMENT_H
#define COREGRAPHICS_CGPDFDOCUMENT_H

#include <CoreFoundation/CFDictionary.h>
#include <CoreFoundation/CFString.h>
#include <CoreFoundation/CFURL.h>
#include <CoreGraphics/CGBase.h>
#include <CoreGraphics/CGDataProvider.h>
#include <CoreGraphics/CGGeometry.h>
#include <CoreGraphics/CGPDFObject.h>

CF_IMPLICIT_BRIDGING_ENABLED
CF_ASSUME_NONNULL_BEGIN

typedef struct CF_BRIDGED_TYPE(id) CGPDFDocument *CGPDFDocumentRef;
typedef struct CF_BRIDGED_TYPE(id) CGPDFPage *CGPDFPageRef;

/* A set of the things a reader may do. The documentation names the bits and not their values, so
 * they wait for coregraphics/types:enum. */
typedef uint32_t CGPDFAccessPermissions;

/* Keys of an outline: of each entry, its text, its entries, and where it goes. */
CG_EXTERN CFStringRef const kCGPDFOutlineTitle API_AVAILABLE(macos(10.13));
CG_EXTERN CFStringRef const kCGPDFOutlineChildren API_AVAILABLE(macos(10.13));
CG_EXTERN CFStringRef const kCGPDFOutlineDestination API_AVAILABLE(macos(10.13));
CG_EXTERN CFStringRef const kCGPDFOutlineDestinationRect API_AVAILABLE(macos(10.13));

CG_EXTERN CFTypeID CGPDFDocumentGetTypeID(void);
CG_EXTERN CGPDFDocumentRef _Nullable CGPDFDocumentRetain(CGPDFDocumentRef _Nullable document);
CG_EXTERN void CGPDFDocumentRelease(CGPDFDocumentRef _Nullable document);

CG_EXTERN CGPDFDocumentRef _Nullable CGPDFDocumentCreateWithProvider(CGDataProviderRef provider);
CG_EXTERN CGPDFDocumentRef _Nullable CGPDFDocumentCreateWithURL(CFURLRef url);

CG_EXTERN void CGPDFDocumentGetVersion(CGPDFDocumentRef _Nullable document, int *majorVersion,
                                       int *minorVersion);
CG_EXTERN bool CGPDFDocumentIsEncrypted(CGPDFDocumentRef _Nullable document);
CG_EXTERN bool CGPDFDocumentUnlockWithPassword(CGPDFDocumentRef _Nullable document,
                                               const char *password);
CG_EXTERN bool CGPDFDocumentIsUnlocked(CGPDFDocumentRef _Nullable document);
CG_EXTERN bool CGPDFDocumentAllowsPrinting(CGPDFDocumentRef _Nullable document);
CG_EXTERN bool CGPDFDocumentAllowsCopying(CGPDFDocumentRef _Nullable document);
CG_EXTERN
CGPDFAccessPermissions CGPDFDocumentGetAccessPermissions(CGPDFDocumentRef _Nullable document)
    API_AVAILABLE(macos(10.13));

CG_EXTERN size_t CGPDFDocumentGetNumberOfPages(CGPDFDocumentRef _Nullable document);
/* The first page is 1. */
CG_EXTERN CGPDFPageRef _Nullable CGPDFDocumentGetPage(CGPDFDocumentRef _Nullable document,
                                                      size_t pageNumber);
CG_EXTERN CGPDFDictionaryRef _Nullable CGPDFDocumentGetCatalog(CGPDFDocumentRef _Nullable document);
CG_EXTERN CGPDFDictionaryRef _Nullable CGPDFDocumentGetInfo(CGPDFDocumentRef _Nullable document);
CG_EXTERN CGPDFArrayRef _Nullable CGPDFDocumentGetID(CGPDFDocumentRef _Nullable document);
CG_EXTERN CFDictionaryRef _Nullable CGPDFDocumentGetOutline(CGPDFDocumentRef _Nullable document)
    API_AVAILABLE(macos(10.13));

/* The boxes of a page by its number, from before there was CGPDFPage. */
CG_EXTERN CGRect CGPDFDocumentGetMediaBox(CGPDFDocumentRef _Nullable document, int page)
    API_DEPRECATED("use CGPDFPageGetBoxRect", macos(10.0, 10.5));
CG_EXTERN CGRect CGPDFDocumentGetCropBox(CGPDFDocumentRef _Nullable document, int page)
    API_DEPRECATED("use CGPDFPageGetBoxRect", macos(10.0, 10.5));
CG_EXTERN CGRect CGPDFDocumentGetBleedBox(CGPDFDocumentRef _Nullable document, int page)
    API_DEPRECATED("use CGPDFPageGetBoxRect", macos(10.0, 10.5));
CG_EXTERN CGRect CGPDFDocumentGetTrimBox(CGPDFDocumentRef _Nullable document, int page)
    API_DEPRECATED("use CGPDFPageGetBoxRect", macos(10.0, 10.5));
CG_EXTERN CGRect CGPDFDocumentGetArtBox(CGPDFDocumentRef _Nullable document, int page)
    API_DEPRECATED("use CGPDFPageGetBoxRect", macos(10.0, 10.5));
CG_EXTERN int CGPDFDocumentGetRotationAngle(CGPDFDocumentRef _Nullable document, int page)
    API_DEPRECATED("use CGPDFPageGetRotationAngle", macos(10.0, 10.5));

CF_ASSUME_NONNULL_END
CF_IMPLICIT_BRIDGING_DISABLED

#endif
