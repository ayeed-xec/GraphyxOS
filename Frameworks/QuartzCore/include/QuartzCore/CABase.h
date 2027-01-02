/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#ifndef QUARTZCORE_CABASE_H
#define QUARTZCORE_CABASE_H

#include <CoreFoundation/CFCGTypes.h>
#include <CoreFoundation/CoreFoundation.h>
#include <stdbool.h>

#ifdef __OBJC__
#include <Foundation/Foundation.h>
#endif

#ifdef __cplusplus
#define CA_EXTERN extern "C" __attribute__((visibility("default")))
#else
#define CA_EXTERN extern __attribute__((visibility("default")))
#endif

/* Before a class that programs link to; the framework hides what is not marked. */
#define CA_CLASS __attribute__((visibility("default")))

/* A string type whose values are the constants declared for it. */
#if __has_attribute(swift_wrapper)
#define CA_STRING_ENUM __attribute__((swift_wrapper(enum)))
#else
#define CA_STRING_ENUM
#endif

/* The same types as in CoreGraphics, which need not be there. */
typedef struct CGColor *CGColorRef;
typedef const struct CGPath *CGPathRef;
typedef struct CGContext *CGContextRef;

/* The clock of all layers: the host's absolute time, in seconds. */
CA_EXTERN CFTimeInterval CACurrentMediaTime(void);

#endif
