// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors
//
// The few names of CoreFoundation that the headers for sound use, for tests on Linux.

#ifndef STAND_IN_CFBASE_H
#define STAND_IN_CFBASE_H

#include <MacTypes.h>

#ifndef __clang__
#define _Nullable
#define _Nonnull
#define CF_ASSUME_NONNULL_BEGIN
#define CF_ASSUME_NONNULL_END
#else
#define CF_ASSUME_NONNULL_BEGIN _Pragma("clang assume_nonnull begin")
#define CF_ASSUME_NONNULL_END _Pragma("clang assume_nonnull end")
#endif

#ifdef __cplusplus
#define CF_EXTERN_C_BEGIN extern "C" {
#define CF_EXTERN_C_END }
#else
#define CF_EXTERN_C_BEGIN
#define CF_EXTERN_C_END
#endif

typedef const void *CFTypeRef;
typedef const struct stand_in_string *CFStringRef;
typedef const struct stand_in_array *CFArrayRef;
typedef const struct stand_in_dictionary *CFDictionaryRef;
typedef const struct stand_in_url *CFURLRef;
typedef struct stand_in_source *CFRunLoopSourceRef;

#endif
