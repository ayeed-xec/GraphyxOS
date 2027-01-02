/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * For each file of Security. CoreFoundation is the one for Linux; to Security this is
 * macOS, so the conditions change between the two.
 */
#include <arpa/inet.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include <Availability.h>
#include <AvailabilityMacros.h>
#include <CoreFoundation/CoreFoundation.h>
#include <dispatch/dispatch.h>
#include <mach/kern_return.h>

#undef TARGET_OS_MAC
#define TARGET_OS_MAC 1
#undef TARGET_OS_OSX
#define TARGET_OS_OSX 1

/* After glibc's headers, where __nonnull takes an argument. */
#define __nullable _Nullable
#undef __nonnull
#define __nonnull _Nonnull
#define __null_unspecified _Null_unspecified
#define __deprecated
#define __deprecated_msg(text)
#define nil NULL
#ifndef CF_CONSUMED
#define CF_CONSUMED
#endif
#ifndef CF_RETURNS_RETAINED
#define CF_RETURNS_RETAINED
#endif

#ifdef __cplusplus
extern "C"
#endif
    char *
    strnstr(const char *text, const char *wanted, size_t size);
