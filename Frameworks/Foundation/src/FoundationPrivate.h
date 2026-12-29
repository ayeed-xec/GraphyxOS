/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#ifndef FOUNDATION_PRIVATE_H
#define FOUNDATION_PRIVATE_H

#include <CoreFoundation/CoreFoundation.h>
#include <Foundation/Foundation.h>
#include <objc/objc-internal.h>
#include <objc/runtime.h>

CF_EXPORT CFStringRef _CFTaggedStringCreate(const uint8_t *bytes, CFIndex length);
CF_EXPORT id _CFTaggedNumberCreate(int64_t value);
CF_EXPORT Boolean _CFStringIsMutable(CFStringRef str);
CF_EXPORT Boolean _CFNonObjCEqual(CFTypeRef first, CFTypeRef second);
CF_EXPORT CFHashCode _CFNonObjCHash(CFTypeRef cf);

/* A new CoreFoundation string holding the characters of any NSString. */
FOUNDATION_EXPORT CFStringRef _NSCreateCFString(NSString *string);

/* An immutable or mutable string of the given characters. */
FOUNDATION_EXPORT NSString *_NSStringCreateWithCharacters(const unichar *characters,
                                                          NSUInteger length, BOOL mutable);

/* Raises an exception in Foundation's own name. */
FOUNDATION_EXPORT void _NSRaise(NSString *name, NSString *format, ...) NS_FORMAT_FUNCTION(2, 3);

FOUNDATION_EXPORT void _NSRaiseRange(NSString *receiver, SEL selector, NSRange range,
                                     NSUInteger length);

#endif /* FOUNDATION_PRIVATE_H */
