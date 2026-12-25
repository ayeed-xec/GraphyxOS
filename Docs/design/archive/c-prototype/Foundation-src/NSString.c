/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * NSString.c — the Objective-C class object a @"..." literal points at, and the
 * first NSString *const keys Foundation exports.
 *
 * CoreFoundation defines __CFConstantStringClassReference weakly so a
 * CoreFoundation-only program links; this file defines it strongly, so in every
 * Foundation program the literal's isa is this object and its superclass is
 * NSStringClass. That is the whole of the bridge today: the class objects
 * carry the classic objc2 metadata and real IMPs written against CFString, and
 * nothing dispatches through them until objc4 lands (Foundation/objc4/). They
 * are laid out so objc4 copies this metadata into class_rw_t rather than
 * replacing it.
 *
 * The keys are the census's two most-linked NSString *const symbols. Each is a
 * real 32-byte __cfstring object — the same shape a compiled literal has — not
 * a char *: an app compares them by pointer or by -isEqualToString:, and a
 * char * would crash the first comparison instead of failing to link.
 */
#include <Foundation/Foundation.h>

#include <CoreFoundation/CFString.h>

/* The IMPs. Each takes the receiver as its first argument, which is what the
 * method table records; the argument types follow NSString's own encoding. */
static long ns_length(const void *self)
{
    return (long)CFStringGetLength((CFStringRef)self);
}

static const char *ns_utf8_string(const void *self)
{
    return CFStringGetCStringPtr((CFStringRef)self, kCFStringEncodingUTF8);
}

static bool ns_is_equal_to_string(const void *self, const void *selector, const void *other)
{
    (void)selector;
    return CFStringCompare((CFStringRef)self, (CFStringRef)other, 0) == kCFCompareEqualTo;
}

static unsigned long ns_hash(const void *self)
{
    return (unsigned long)CFStringHash((CFStringRef)self);
}

/* NSString's method list. The type encodings are the ones the Darwin runtime
 * records for these selectors; a runtime that registers them can be checked
 * against a real binary's.-[NSString length] is "q16@0:8" on a 64-bit target. */
static const objc_method_list ns_methods = {
    .next = 0,
    .count = 4,
    .methods =
        {
            {"length", "q16@0:8", {.length = ns_length}},
            {"UTF8String", "*16@0:8", {.utf8_string = ns_utf8_string}},
            {"isEqualToString:", "c24@0:8@16", {.is_equal_to_string = ns_is_equal_to_string}},
            {"hash", "Q16@0:8", {.hash = ns_hash}},
        },
};

/* A class object needs a metaclass to be a class at all: objc4 reads
 * isa->isa to find the class methods, and a null isa is a crash in
 * objc_msgSend, not a warning. The metaclass's isa is the root metaclass, and
 * the root metaclass's isa is itself, which is the one cycle the runtime
 * expects. */
static objc_class NSStringMeta = {
    .isa = &NSStringMeta,
    .superclass = 0,
    .name = "NSString",
    .version = 0,
    .info = 0,
    .instance_size = 0,
    .ivars = 0,
    .methods = &ns_methods,
    .cache = 0,
    .protocols = 0,
};

objc_class NSStringClass = {
    .isa = &NSStringMeta,
    .superclass = 0,
    .name = "NSString",
    .version = 0,
    .info = 0,
    .instance_size = 0,
    .ivars = 0,
    .methods = &ns_methods,
    .cache = 0,
    .protocols = 0,
};

/* The strong definition: a linked Foundation program's literals point here. The
 * name records what the object is (a constant string whose superclass is
 * NSString), and the runtime will rename it to __NSCFConstantString when the
 * __NSCFString layer lands; the Darwin class is private and apps never name it. */
objc_class __CFConstantStringClassReference = {
    .isa = &NSStringMeta,
    .superclass = &NSStringClass,
    .name = "NSConstantString",
    .version = 0,
    .info = 0,
    .instance_size = 0,
    .ivars = 0,
    .methods = &ns_methods,
    .cache = 0,
    .protocols = 0,
};

NSString *NSStringFromCFString(CFStringRef string)
{
    /* Toll-free: the same pointer. No retain is added, because the CFString is
     * already owned by the caller and NSString is not a second owner. */
    return (NSString *)(const void *)string;
}

/*
 * The two keys, as constant-string objects of the compiled-literal shape. They
 * are static and const: no runtime writes to a constant string, and putting them
 * in read-only data turns a stray write into a fault at the writer instead of a
 * corrupt comparison in every later lookup.
 *
 * The bytes are spelled out with an explicit length rather than sizeof - 1 so
 * the object is right even if a compiler ever stops NUL-terminating a string
 * literal in a const initialiser; CF reads length, never strlen.
 */
static const struct __CFConstString ns_key_debug_description_error = {
    .isa = &__CFConstantStringClassReference,
    .flags = kCFConstStringFlagsEightBit,
    .reserved = 0,
    .bytes = "NSDebugDescriptionError",
    .length = 23,
};

static const struct __CFConstString ns_key_keyed_archive_root_object = {
    .isa = &__CFConstantStringClassReference,
    .flags = kCFConstStringFlagsEightBit,
    .reserved = 0,
    .bytes = "$root",
    .length = 5,
};

NSString *const NSDebugDescriptionErrorKey =
    (NSString *)(const void *)&ns_key_debug_description_error;
NSString *const NSKeyedArchiveRootObjectKey =
    (NSString *)(const void *)&ns_key_keyed_archive_root_object;
