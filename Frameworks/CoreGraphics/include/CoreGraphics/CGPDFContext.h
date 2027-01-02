/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#ifndef COREGRAPHICS_CGPDFCONTEXT_H
#define COREGRAPHICS_CGPDFCONTEXT_H

#include <CoreFoundation/CFData.h>
#include <CoreFoundation/CFDictionary.h>
#include <CoreFoundation/CFString.h>
#include <CoreFoundation/CFURL.h>
#include <CoreGraphics/CGBase.h>
#include <CoreGraphics/CGContext.h>
#include <CoreGraphics/CGDataConsumer.h>
#include <CoreGraphics/CGPDFObject.h>

CF_IMPLICIT_BRIDGING_ENABLED
CF_ASSUME_NONNULL_BEGIN

/* What a part of a page is, for readers that need to know. The documentation names the types and
 * not their values, so they wait for coregraphics/types:enum. */
typedef int32_t CGPDFTagType;

/* Boxes of a page: keys of a page's dictionary, and the first of the document's too. */
CG_EXTERN CFStringRef const kCGPDFContextMediaBox;
CG_EXTERN CFStringRef const kCGPDFContextCropBox;
CG_EXTERN CFStringRef const kCGPDFContextBleedBox;
CG_EXTERN CFStringRef const kCGPDFContextTrimBox;
CG_EXTERN CFStringRef const kCGPDFContextArtBox;

/* Keys of the document's dictionary. */
CG_EXTERN CFStringRef const kCGPDFContextTitle;
CG_EXTERN CFStringRef const kCGPDFContextAuthor;
CG_EXTERN CFStringRef const kCGPDFContextSubject;
CG_EXTERN CFStringRef const kCGPDFContextKeywords;
CG_EXTERN CFStringRef const kCGPDFContextCreator;
CG_EXTERN CFStringRef const kCGPDFContextOwnerPassword;
CG_EXTERN CFStringRef const kCGPDFContextUserPassword;
CG_EXTERN CFStringRef const kCGPDFContextEncryptionKeyLength;
CG_EXTERN CFStringRef const kCGPDFContextAllowsPrinting;
CG_EXTERN CFStringRef const kCGPDFContextAllowsCopying;
CG_EXTERN CFStringRef const kCGPDFContextAccessPermissions API_AVAILABLE(macos(10.13));
CG_EXTERN CFStringRef const kCGPDFContextOutputIntent;
CG_EXTERN CFStringRef const kCGPDFContextOutputIntents;
CG_EXTERN CFStringRef const kCGPDFContextCreateLinearizedPDF API_AVAILABLE(macos(11.0));
CG_EXTERN CFStringRef const kCGPDFContextCreatePDFA API_AVAILABLE(macos(11.0));

/* Keys of an output intent (ISO 32000-1, 14.11.5). */
CG_EXTERN CFStringRef const kCGPDFXOutputIntentSubtype;
CG_EXTERN CFStringRef const kCGPDFXOutputConditionIdentifier;
CG_EXTERN CFStringRef const kCGPDFXOutputCondition;
CG_EXTERN CFStringRef const kCGPDFXRegistryName;
CG_EXTERN CFStringRef const kCGPDFXInfo;
CG_EXTERN CFStringRef const kCGPDFXDestinationOutputProfile;

/* A NULL box is 612 by 792 points. */
CG_EXTERN CGContextRef _Nullable CGPDFContextCreate(CGDataConsumerRef consumer,
                                                    const CGRect *_Nullable mediaBox,
                                                    CFDictionaryRef _Nullable auxiliaryInfo);
CG_EXTERN CGContextRef _Nullable CGPDFContextCreateWithURL(CFURLRef url,
                                                           const CGRect *_Nullable mediaBox,
                                                           CFDictionaryRef _Nullable auxiliaryInfo);
/* Writes the end of the file. Nothing can be drawn afterwards. */
CG_EXTERN void CGPDFContextClose(CGContextRef _Nullable context);

CG_EXTERN void CGPDFContextBeginPage(CGContextRef _Nullable context,
                                     CFDictionaryRef _Nullable pageInfo);
CG_EXTERN void CGPDFContextEndPage(CGContextRef _Nullable context);

/* XMP. */
CG_EXTERN void CGPDFContextAddDocumentMetadata(CGContextRef _Nullable context,
                                               CFDataRef _Nullable metadata);
CG_EXTERN void CGPDFContextSetParentTree(CGContextRef context,
                                         CGPDFDictionaryRef parentTreeDictionary);
CG_EXTERN void CGPDFContextSetIDTree(CGContextRef context, CGPDFDictionaryRef IDTreeDictionary);
CG_EXTERN void CGPDFContextSetPageTagStructureTree(CGContextRef context,
                                                   CFDictionaryRef pageTagStructureTreeDictionary);

/* Links: to a URL, and to a place that has a name. */
CG_EXTERN void CGPDFContextSetURLForRect(CGContextRef _Nullable context, CFURLRef url, CGRect rect);
CG_EXTERN void CGPDFContextAddDestinationAtPoint(CGContextRef _Nullable context, CFStringRef name,
                                                 CGPoint point);
CG_EXTERN void CGPDFContextSetDestinationForRect(CGContextRef _Nullable context, CFStringRef name,
                                                 CGRect rect);
CG_EXTERN void CGPDFContextSetOutline(CGContextRef context, CFDictionaryRef _Nullable outline)
    API_AVAILABLE(macos(10.13));

/* What is drawn between the two belongs to the tag. */
CG_EXTERN void CGPDFContextBeginTag(CGContextRef context, CGPDFTagType tagType,
                                    CFDictionaryRef tagProperties) API_AVAILABLE(macos(10.15));
CG_EXTERN void CGPDFContextEndTag(CGContextRef context) API_AVAILABLE(macos(10.15));
CG_EXTERN const char *CGPDFTagTypeGetName(CGPDFTagType tagType) API_AVAILABLE(macos(10.15));

CF_ASSUME_NONNULL_END
CF_IMPLICIT_BRIDGING_DISABLED

#endif
