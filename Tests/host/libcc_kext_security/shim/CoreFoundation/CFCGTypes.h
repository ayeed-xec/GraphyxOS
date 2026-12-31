/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#ifndef __COREFOUNDATION_CFCGTYPES__
#define __COREFOUNDATION_CFCGTYPES__

#include <CoreFoundation/CFBase.h>

/* CoreGraphics.h defines the same types if this header was not there first. */
#ifndef CFCGTYPES_DEFINED
#define CFCGTYPES_DEFINED 1

typedef double CGFloat;

typedef struct CGPoint {
    CGFloat x;
    CGFloat y;
} CGPoint;

typedef struct CGSize {
    CGFloat width;
    CGFloat height;
} CGSize;

typedef struct CGRect {
    CGPoint origin;
    CGSize size;
} CGRect;

#endif

#endif /* __COREFOUNDATION_CFCGTYPES__ */
