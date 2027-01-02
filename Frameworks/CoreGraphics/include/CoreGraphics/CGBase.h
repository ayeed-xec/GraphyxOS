/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#ifndef COREGRAPHICS_CGBASE_H
#define COREGRAPHICS_CGBASE_H

#include <CoreFoundation/CFBase.h>
#include <CoreFoundation/CFCGTypes.h>

#include <float.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <sys/types.h>

/* A name that the library exports: C linkage, and visible whatever the including file's default
 * visibility is. Spec: Docs/spec/CoreGraphics-exports.md lists every one. */
#ifndef CG_EXTERN
#if defined(__cplusplus)
#define CG_EXTERN extern "C" __attribute__((visibility("default")))
#else
#define CG_EXTERN extern __attribute__((visibility("default")))
#endif
#endif

#ifndef CG_INLINE
#define CG_INLINE static inline
#endif

/* An older spelling that programs still use. */
#ifndef cg_nullable
#define cg_nullable _Nullable
#endif

/* CGFloat is a double on both targets (claim 8). CFCGTypes.h has the type and not these. */
#ifndef CGFLOAT_DEFINED
#define CGFLOAT_DEFINED 1
#endif
#ifndef CGFLOAT_IS_DOUBLE
#define CGFLOAT_IS_DOUBLE 1
#endif
#ifndef CGFLOAT_MIN
#define CGFLOAT_MIN DBL_MIN
#endif
#ifndef CGFLOAT_MAX
#define CGFLOAT_MAX DBL_MAX
#endif
#ifndef CGFLOAT_EPSILON
#define CGFLOAT_EPSILON DBL_EPSILON
#endif

#endif
