// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// What the files of the stand-in share. Not for the suites that use it.
#ifndef STANDIN_H
#define STANDIN_H

#include <CoreFoundation/CFRuntime.h>
#include <CoreFoundation/CFString.h>
#include <limits.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

// Type IDs of the built-in classes, as in the real runtime. The compiler writes the one of CFString
// into every constant string, so that one is not a choice.
enum {
    TYPE_ALLOCATOR = 2,
    TYPE_STRING = 7,
    TYPE_NULL = 16,
    TYPE_DICTIONARY = 18,
    TYPE_ARRAY = 19,
    TYPE_DATA = 20,
    TYPE_BOOLEAN = 21,
    TYPE_NUMBER = 22,
    TYPE_URL = 29,
    TYPE_FIRST_REGISTERED = 70,
};

// The info word of an object: the retain count from bit 32, the type ID from bit 8, and bit 7 for
// an object that is never freed. The compiler's constant strings use the same places.
#define INFO_STATIC 0x80u
#define INFO_TYPE_SHIFT 8
#define INFO_TYPE_MASK 0x3ffu
#define INFO_COUNT_SHIFT 32

// The first word of an object says what it is. A freed object keeps MARK_FREED until malloc gives
// the memory out again.
#define MARK_LIVE ((uintptr_t)0x4c49564543464f42u)
#define MARK_STATIC ((uintptr_t)0x5354415443464f42u)
#define MARK_FREED ((uintptr_t)0x4652454443464f42u)

// The header of an object that exists at load time.
#define STATIC_BASE(type)                                                                          \
    {                                                                                              \
        ._cfisa = MARK_STATIC, ._cfinfoa = ((uint64_t)(type) << INFO_TYPE_SHIFT) | INFO_STATIC     \
    }

extern const CFRuntimeClass string_class, data_class, array_class, dictionary_class;
extern const CFRuntimeClass number_class, boolean_class, url_class;

// Prints "corefoundation stand-in: ..." and aborts.
_Noreturn void standin_die(const char *format, ...) __attribute__((format(printf, 1, 2)));

// Aborts unless cf is a live object of this type. `function` is the public function it was given
// to.
void standin_check(CFTypeRef cf, CFTypeID type, const char *function);

// malloc, realloc that abort instead of failing; a size of 0 gives a pointer that can be freed.
void *standin_alloc(size_t size);
void *standin_realloc(void *old, size_t size);

// The capacity to grow to for `needed` items when `capacity` is too small.
CFIndex standin_grow(CFIndex capacity, CFIndex needed);

// True if location and length lie inside 0..count.
bool standin_range_ok(CFRange range, CFIndex count);

// The string as NUL-terminated UTF-8 for free(), or NULL if it holds half a surrogate pair.
char *string_copy_utf8(CFStringRef string, size_t *length);

// True if the class of this object is the compiler's constant string class.
bool string_is_compiler_constant(const CFRuntimeBase *base);

#endif
