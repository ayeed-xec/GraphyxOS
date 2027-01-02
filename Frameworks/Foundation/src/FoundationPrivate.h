/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#ifndef FOUNDATION_PRIVATE_H
#define FOUNDATION_PRIVATE_H

#include <CoreFoundation/CFNumber_Private.h>
#include <CoreFoundation/CFPriv.h>
#include <CoreFoundation/CoreFoundation.h>
#include <CoreFoundation/ForFoundationOnly.h>
#include <Foundation/Foundation.h>
#include <objc/objc-internal.h>
#include <objc/runtime.h>

#pragma GCC visibility push(hidden)

/* A string that does not change any more, with the characters of any NSString. It may be a
   tagged pointer. The caller releases it. */
extern CFStringRef _NSCreateCFString(NSString *string);

/* The text of a format, with the numbers of `locale` if there is one. An object in it gives its
   -description. The caller releases the text. */
extern CFStringRef _NSCreateStringWithFormat(NSString *format, CFLocaleRef locale,
                                             va_list arguments);

/* Raises an exception in Foundation's own name. */
extern void _NSRaise(NSString *name, NSString *format, ...) NS_FORMAT_FUNCTION(2, 3)
    __attribute__((noreturn));

extern void _NSRaiseRange(NSString *receiver, SEL selector, NSRange range, NSUInteger length)
    __attribute__((noreturn));

/* An object of the class with a reference for the caller. Raises when there is no memory. */
extern id _NSCreateInstance(Class cls, SEL selector) NS_RETURNS_RETAINED;

/* An initializer of a class cluster, sent to an object of a subclass that does not have it. */
extern void _NSRaiseNotConcrete(id receiver, SEL selector) __attribute__((noreturn));

extern BOOL _NSGetDecimalSeparator(id locale, CFTypeRef *separator);

#pragma GCC visibility pop

/* The number that a text is, as key-value coding's @sum and @avg read a member that is a
   string. Not in the public headers, as on macOS. */
@interface NSString (NSDecimalNumberExtensions)
- (NSDecimal)decimalValue;
@end

#endif /* FOUNDATION_PRIVATE_H */
