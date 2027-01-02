/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#ifndef FOUNDATION_NSOBJCRUNTIME_H
#define FOUNDATION_NSOBJCRUNTIME_H

#include <objc/NSObjCRuntime.h>
#include <objc/objc.h>
#include <os/availability.h>
#include <stdarg.h>

@class NSString;

#ifndef NS_ENUM
#if defined(__cplusplus)
#define NS_ENUM(_type, _name)                                                                      \
    enum _name : _type _name;                                                                      \
    enum _name : _type
#else
#define NS_ENUM(_type, _name)                                                                      \
    _type _name;                                                                                   \
    enum _name : _type
#endif
#endif

#ifndef NS_OPTIONS
#if defined(__cplusplus)
#define NS_OPTIONS(_type, _name)                                                                   \
    enum _name : _type _name;                                                                      \
    enum _name : _type
#else
#define NS_OPTIONS(_type, _name)                                                                   \
    _type _name;                                                                                   \
    enum _name : _type
#endif
#endif

#if defined(__APPLE__) && __has_attribute(availability)
#define NS_AVAILABLE_MAC(_v) __attribute__((availability(macos, introduced = _v)))
#define NS_DEPRECATED_MAC(_v, _d)                                                                  \
    __attribute__((availability(macos, introduced = _v, deprecated = _d)))
#else
#define NS_AVAILABLE_MAC(_v)
#define NS_DEPRECATED_MAC(_v, _d)
#endif

#if defined(__has_feature)
#if __has_feature(objc_arc)
#define NS_AUTOMATED_REFCOUNT_UNAVAILABLE                                                          \
    __attribute__((unavailable("not available in automatic reference counting mode")))
#else
#define NS_AUTOMATED_REFCOUNT_UNAVAILABLE
#endif
#else
#define NS_AUTOMATED_REFCOUNT_UNAVAILABLE
#endif

#if __has_feature(nullability)
#define NS_ASSUME_NONNULL_BEGIN _Pragma("clang assume_nonnull begin")
#define NS_ASSUME_NONNULL_END _Pragma("clang assume_nonnull end")
#define NS_NULLABLE nullable
#else
#define NS_ASSUME_NONNULL_BEGIN
#define NS_ASSUME_NONNULL_END
#define NS_NULLABLE
#endif

#ifndef FOUNDATION_EXPORT
#ifdef __cplusplus
#define FOUNDATION_EXPORT extern "C"
#else
#define FOUNDATION_EXPORT extern
#endif
#endif

#ifndef NS_EXTENSIBLE_STRING_ENUM
#define NS_EXTENSIBLE_STRING_ENUM
#endif

#ifndef NS_TYPED_EXTENSIBLE_ENUM
#define NS_TYPED_EXTENSIBLE_ENUM
#endif

#ifndef NS_SWIFT_UNAVAILABLE
#define NS_SWIFT_UNAVAILABLE(_msg)
#endif

#ifndef NS_RETURNS_RETAINED
#define NS_RETURNS_RETAINED __attribute__((ns_returns_retained))
#endif

#ifndef NS_RETURNS_NOT_RETAINED
#define NS_RETURNS_NOT_RETAINED __attribute__((ns_returns_not_retained))
#endif

#ifndef NS_RETURNS_INNER_POINTER
#define NS_RETURNS_INNER_POINTER __attribute__((objc_returns_inner_pointer))
#endif

#ifndef NS_FORMAT_FUNCTION
#define NS_FORMAT_FUNCTION(_f, _a) __attribute__((format(__NSString__, _f, _a)))
#endif

#ifndef NS_REQUIRES_NIL_TERMINATION
#define NS_REQUIRES_NIL_TERMINATION __attribute__((sentinel(0, 1)))
#endif

#ifndef NS_UNAVAILABLE
#define NS_UNAVAILABLE __attribute__((unavailable))
#endif

#ifndef NS_DESIGNATED_INITIALIZER
#define NS_DESIGNATED_INITIALIZER __attribute__((objc_designated_initializer))
#endif

#ifndef NS_NOESCAPE
#define NS_NOESCAPE __attribute__((noescape))
#endif

#ifndef NS_REQUIRES_SUPER
#define NS_REQUIRES_SUPER __attribute__((objc_requires_super))
#endif

typedef NS_ENUM(NSInteger, NSComparisonResult) {
    NSOrderedAscending = -1L,
    NSOrderedSame = 0,
    NSOrderedDescending = 1L
};

#if __has_feature(blocks)
typedef NSComparisonResult (^NSComparator)(id obj1, id obj2);
#endif

typedef NS_OPTIONS(NSUInteger, NSEnumerationOptions) {
    NSEnumerationConcurrent = 1UL << 0,
    NSEnumerationReverse = 1UL << 1
};

typedef NS_OPTIONS(NSUInteger, NSSortOptions) {
    NSSortConcurrent = 1UL << 0,
    NSSortStable = 1UL << 4
};

static const NSInteger NSNotFound = NSIntegerMax;

/* Each argument once, whatever it does. */
#if !defined(MIN)
#define MIN(A, B)                                                                                  \
    ({                                                                                             \
        __typeof__(A) __min_a = (A);                                                               \
        __typeof__(B) __min_b = (B);                                                               \
        __min_a < __min_b ? __min_a : __min_b;                                                     \
    })
#endif
#if !defined(MAX)
#define MAX(A, B)                                                                                  \
    ({                                                                                             \
        __typeof__(A) __max_a = (A);                                                               \
        __typeof__(B) __max_b = (B);                                                               \
        __max_a < __max_b ? __max_b : __max_a;                                                     \
    })
#endif
#if !defined(ABS)
#define ABS(A)                                                                                     \
    ({                                                                                             \
        __typeof__(A) __abs_a = (A);                                                               \
        __abs_a < 0 ? -__abs_a : __abs_a;                                                          \
    })
#endif

typedef struct _NSZone NSZone;

FOUNDATION_EXPORT void NSLog(NSString *format, ...) NS_FORMAT_FUNCTION(1, 2);
FOUNDATION_EXPORT void NSLogv(NSString *format, va_list args) NS_FORMAT_FUNCTION(1, 0);

/* The names of the runtime's selectors, classes and protocols as strings, and back. A nil or
   NULL argument gives nil or NULL. */
FOUNDATION_EXPORT NSString *NSStringFromSelector(SEL aSelector);
FOUNDATION_EXPORT SEL NSSelectorFromString(NSString *aSelectorName);
FOUNDATION_EXPORT NSString *NSStringFromClass(Class aClass);
FOUNDATION_EXPORT Class NSClassFromString(NSString *aClassName);
FOUNDATION_EXPORT NSString *NSStringFromProtocol(Protocol *proto);
FOUNDATION_EXPORT Protocol *NSProtocolFromString(NSString *namestr);

#endif
