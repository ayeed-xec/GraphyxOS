/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/* What a macOS SDK has and the headers in this tree do not: the files that a
   build generates, and names of frameworks that do not exist yet. Nothing here
   is about corecrypto. */
#pragma once

#include <Availability.h>
#include <sys/cdefs.h>
#undef __DARWIN_ALIAS_STARTING
#define __DARWIN_ALIAS_STARTING(...)
#undef __POSIX_C_DEPRECATED
#define __POSIX_C_DEPRECATED(...)

#include <dispatch/dispatch.h>

#define XPC_RETURNS_RETAINED
#define XPC_MALLOC
#define XPC_WARN_RESULT

#ifdef __OBJC__
#import <Foundation/Foundation.h>
@class NSDate;
#define CFBridgingRetain(object) ((__bridge_retained CFTypeRef)(object))
#define CFBridgingRelease(object) ((__bridge_transfer id)(object))
#endif
