/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#ifndef COREGRAPHICS_CGPDFSCANNER_H
#define COREGRAPHICS_CGPDFSCANNER_H

#include <CoreGraphics/CGBase.h>
#include <CoreGraphics/CGPDFContentStream.h>
#include <CoreGraphics/CGPDFObject.h>
#include <CoreGraphics/CGPDFOperatorTable.h>

CF_IMPLICIT_BRIDGING_ENABLED
CF_ASSUME_NONNULL_BEGIN

CG_EXTERN CGPDFScannerRef CGPDFScannerCreate(CGPDFContentStreamRef cs,
                                             CGPDFOperatorTableRef _Nullable table,
                                             void *_Nullable info);
CG_EXTERN CGPDFScannerRef CGPDFScannerRetain(CGPDFScannerRef scanner);
CG_EXTERN void CGPDFScannerRelease(CGPDFScannerRef scanner);

/* Runs through the content and calls the table's functions. */
CG_EXTERN bool CGPDFScannerScan(CGPDFScannerRef scanner);
CG_EXTERN void CGPDFScannerStop(CGPDFScannerRef scanner);
CG_EXTERN CGPDFContentStreamRef CGPDFScannerGetContentStream(CGPDFScannerRef scanner);

/* Take the last operand. False if there is none or it is not of that type. */
CG_EXTERN bool CGPDFScannerPopObject(CGPDFScannerRef scanner,
                                     CGPDFObjectRef _Nullable *_Nullable value);
CG_EXTERN bool CGPDFScannerPopBoolean(CGPDFScannerRef scanner, CGPDFBoolean *_Nullable value);
CG_EXTERN bool CGPDFScannerPopInteger(CGPDFScannerRef scanner, CGPDFInteger *_Nullable value);
CG_EXTERN bool CGPDFScannerPopNumber(CGPDFScannerRef scanner, CGPDFReal *_Nullable value);
CG_EXTERN bool CGPDFScannerPopName(CGPDFScannerRef scanner, const char *_Nullable *_Nullable value);
CG_EXTERN bool CGPDFScannerPopString(CGPDFScannerRef scanner,
                                     CGPDFStringRef _Nullable *_Nullable value);
CG_EXTERN bool CGPDFScannerPopArray(CGPDFScannerRef scanner,
                                    CGPDFArrayRef _Nullable *_Nullable value);
CG_EXTERN bool CGPDFScannerPopDictionary(CGPDFScannerRef scanner,
                                         CGPDFDictionaryRef _Nullable *_Nullable value);
CG_EXTERN bool CGPDFScannerPopStream(CGPDFScannerRef scanner,
                                     CGPDFStreamRef _Nullable *_Nullable value);

CF_ASSUME_NONNULL_END
CF_IMPLICIT_BRIDGING_DISABLED

#endif
