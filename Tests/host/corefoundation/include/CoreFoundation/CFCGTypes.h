// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// Patch 0013 adds CFCGTypes.h to the framework, so the unpatched tree has no file to include. The
// suite corefoundation_standin compares the definitions below with the patch, line by line.
#ifndef __COREFOUNDATION_CFCGTYPES__
#define __COREFOUNDATION_CFCGTYPES__

#include <CoreFoundation/CFBase.h>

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

#endif
