/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * CoreFoundation — the type base for the string substrate.
 *
 * This is our own seed, not Apple's CoreFoundation. It exists because ~56
 * Foundation symbols apps link against are `NSString *const` objects
 * (Docs/design/15-foundation.md §5, "Ordering correction"): they cannot land
 * before there is a CFString type for the constant to point at. The surface is
 * deliberately small — constants, strings and reference counting only. There is
 * no allocator, collection, run loop or property list here yet.
 *
 * The object and class layout is Darwin's, not an invention of ours, because
 * clang-compiled string literals in Mac binaries encode it (see CFString.h).
 * The created-object representation is ours and is documented in CFString.c.
 */
#ifndef COREFOUNDATION_CFBASE_H
#define COREFOUNDATION_CFBASE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* CF's scalar types on a 64-bit target (all three targets in this tree). */
typedef long CFIndex;
typedef unsigned long CFTypeID;
typedef unsigned long CFHashCode;
typedef uint32_t CFStringEncoding;

/* CF's Boolean is one byte, not C99's bool. */
typedef unsigned char Boolean;

typedef struct {
    CFIndex location;
    CFIndex length;
} CFRange;

#ifndef CF_TYPE_REF_DEFINED
#define CF_TYPE_REF_DEFINED
typedef const void *CFTypeRef;
#endif

#ifndef CF_STRING_REF_DEFINED
#define CF_STRING_REF_DEFINED
typedef const struct __CFString *CFStringRef;
#endif

typedef const struct __CFAllocator *CFAllocatorRef;

/*
 * Allocators are accepted and ignored: every created object is a single
 * libSystem malloc block (Manifests/libSystem/include/System/surface.h).
 * kCFAllocatorDefault is the only value that works, and NULL means it too.
 */
#define kCFAllocatorDefault ((CFAllocatorRef)0)

static inline CFRange CFRangeMake(CFIndex location, CFIndex length)
{
    CFRange range;

    range.location = location;
    range.length = length;
    return range;
}

/*
 * Constant strings are immortal objects in read-only data, so retain/release on
 * them do nothing. Created strings carry a 32-bit count that is not atomic:
 * this substrate is not thread-safe, and the CF surface that needs sharing
 * arrives with the subsystem that owns locking.
 */
extern CFTypeRef CFRetain(CFTypeRef cf);
extern void CFRelease(CFTypeRef cf);

/* Returns 0 for NULL and for objects this framework does not know. */
extern CFTypeID CFGetTypeID(CFTypeRef cf);

#endif /* COREFOUNDATION_CFBASE_H */
