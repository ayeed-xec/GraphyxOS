/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * NSString — the Objective-C side of the string bridge.
 *
 * HONEST STATE: this is structure without a runtime. The class objects below
 * have the classic objc2 class_t shape (isa/metaclass, superclass, name,
 * version, info, instance size, method list with selector names), and the
 * method IMPs are real C functions over CFString, but there is no objc4 here to
 * register them and nothing sends messages through them. Until B-A lands the
 * Objective-C runtime, an app can only reach a string through the C API
 * (CoreFoundation) and through the two constants Foundation exports. The layout
 * is recorded so objc4 can adopt it rather than replace it.
 *
 * A compiled @"..." literal's isa points at __CFConstantStringClassReference.
 * CoreFoundation defines that symbol weakly so a CoreFoundation-only link
 * resolves; this file defines it strongly as the NSConstantString-style
 * subclass, so in every Foundation program the literal's isa really is this
 * class object. Foundation's NSString is its superclass. Darwin's live chain is
 * __NSCFConstantString -> __NSCFString -> NSMutableString -> NSString; we have
 * no NSMutableString or __NSCFString class object yet, so the chain stops at
 * NSString and the class is named NSConstantString.
 *
 * A real objc4 class_t is not this layout: it is {isa, superclass, cache_t,
 * class_data_bits_t} and the fields below move into class_rw_t. B-A has to copy
 * this metadata into that form; do not mistake this for a binary-compatible
 * objc4 class.
 */
#ifndef FOUNDATION_NSSTRING_H
#define FOUNDATION_NSSTRING_H

#include <stdbool.h>
#include <stddef.h>

/*
 * CoreFoundation owns the CFString typedef. Foundation.h is includable without
 * CoreFoundation.h in the framework seam, so make the same typedef here with a
 * shared guard; C11 would allow the duplicate, but the guard keeps the two
 * headers honest when either order is included.
 */
#ifndef CF_STRING_REF_DEFINED
#define CF_STRING_REF_DEFINED
typedef const struct __CFString *CFStringRef;
#endif

typedef struct NSString NSString;

/*
 * One method table entry. `types` is the Objective-C type encoding a runtime
 * would register, recorded for the future objc4 wiring and not interpreted
 * here. The union keeps each IMP at its real signature (no function-pointer
 * casts): a runtime reads `generic` and dispatches, while the typed members
 * document what the implementation expects.
 */
typedef union objc_imp {
    void (*generic)(void);
    long (*length)(const void *self);
    const char *(*utf8_string)(const void *self);
    bool (*is_equal_to_string)(const void *self, const void *selector, const void *other);
    unsigned long (*hash)(const void *self);
} objc_imp;

typedef struct objc_method {
    const char *name;
    const char *types;
    objc_imp imp;
} objc_method;

typedef struct objc_method_list {
    const struct objc_method_list *next;
    int count;
    objc_method methods[4];
} objc_method_list;

/*
 * The classic objc2 class_t shape, 80 bytes on a 64-bit target. Kept identical
 * to CoreFoundation's private copy in CFString.c; each defines it locally to
 * keep the framework dependency one-way (Foundation may use CoreFoundation,
 * never the reverse). The static assertions in both files pin the offsets.
 */
typedef struct objc_class {
    const struct objc_class *isa;
    const struct objc_class *superclass;
    const char *name;
    long version;
    unsigned long info;
    long instance_size;
    void *ivars;
    const struct objc_method_list *methods;
    void *cache;
    void *protocols;
} objc_class;

extern objc_class NSStringClass;

/*
 * The strong definition of the literal-isa target. A program that links
 * Foundation gets this object; CoreFoundation's weak fallback is discarded by
 * the linker.
 */
extern objc_class __CFConstantStringClassReference;

/*
 * Toll-free: the returned NSString is the CFString pointer itself, and no
 * retain is added. Returns NULL for NULL. This is all the fill list needs until
 * objc4 can make the types interchangeable at every call site.
 */
extern NSString *NSStringFromCFString(CFStringRef string);

#endif /* FOUNDATION_NSSTRING_H */
