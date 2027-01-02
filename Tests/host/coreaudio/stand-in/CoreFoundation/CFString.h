// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// Strings that are only bytes of UTF-8. See CFBase.h.

#ifndef STAND_IN_CFSTRING_H
#define STAND_IN_CFSTRING_H

#include <CoreFoundation/CFBase.h>

typedef long CFIndex;
typedef unsigned long CFTypeID;
typedef const struct stand_in_allocator *CFAllocatorRef;
typedef UInt32 CFStringEncoding;
enum { kCFStringEncodingUTF8 = 0x08000100 };

CFTypeRef CFRetain(CFTypeRef object);
void CFRelease(CFTypeRef object);
CFTypeID CFGetTypeID(CFTypeRef object);
CFTypeID CFStringGetTypeID(void);
CFStringRef CFStringCreateWithBytes(CFAllocatorRef allocator, const UInt8 *bytes, CFIndex length,
                                    CFStringEncoding encoding, Boolean external);
Boolean CFStringGetCString(CFStringRef string, char *bytes, CFIndex size,
                           CFStringEncoding encoding);

#endif
