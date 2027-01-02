/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#ifndef COREGRAPHICS_CGPDFOPERATORTABLE_H
#define COREGRAPHICS_CGPDFOPERATORTABLE_H

#include <CoreGraphics/CGBase.h>

CF_IMPLICIT_BRIDGING_ENABLED
CF_ASSUME_NONNULL_BEGIN

/* These have their own retain and release and are not Core Foundation objects (claim 14). */
typedef struct CGPDFOperatorTable *CGPDFOperatorTableRef;
typedef struct CGPDFScanner *CGPDFScannerRef;

/* Called for an operator; its operands are on the scanner's stack. */
typedef void (*CGPDFOperatorCallback)(CGPDFScannerRef scanner, void *_Nullable info);

CG_EXTERN CGPDFOperatorTableRef _Nullable CGPDFOperatorTableCreate(void);
CG_EXTERN CGPDFOperatorTableRef CGPDFOperatorTableRetain(CGPDFOperatorTableRef table);
CG_EXTERN void CGPDFOperatorTableRelease(CGPDFOperatorTableRef table);
/* `name` is the operator as it is written in the file, such as "re". */
CG_EXTERN void CGPDFOperatorTableSetCallback(CGPDFOperatorTableRef table, const char *name,
                                             CGPDFOperatorCallback callback);

CF_ASSUME_NONNULL_END
CF_IMPLICIT_BRIDGING_DISABLED

#endif
