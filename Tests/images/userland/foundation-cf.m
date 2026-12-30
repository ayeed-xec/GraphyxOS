/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * CoreFoundation without Foundation in the process (ADR-314): the bridged classes are
 * NSObject subclasses from libobjc and work through CoreFoundation and messaging.
 * The Foundation program checks the other side, where they take NSString and NSNumber
 * as superclasses at startup.
 */

#include <CoreFoundation/CoreFoundation.h>
#include <objc/NSObject.h>
#include <objc/runtime.h>
#include <string.h>

#include "check.h"

static BOOL isClassNamed(id object, const char *name)
{
    return strcmp(class_getName(object_getClass(object)), name) == 0;
}

int main(void)
{
    /* Foundation is absent from this program's process. */
    CHECK(objc_lookUpClass("NSString") == Nil);
    CHECK(objc_lookUpClass("NSMutableString") == Nil);
    CHECK(objc_lookUpClass("NSNumber") == Nil);
    CHECK(objc_lookUpClass("NSValue") == Nil);

    Class const root = objc_lookUpClass("NSObject");
    CHECK(root != Nil);

    CFStringRef string = CFStringCreateWithCString(kCFAllocatorDefault, "corefoundation-only",
                                                   kCFStringEncodingUTF8);
    CHECK(string != NULL);
    if (string != NULL) {
        CHECK(isClassNamed((id)string, "__NSCFString"));
        CHECK(class_getSuperclass(object_getClass((id)string)) == root);
        CHECK([(NSObject *)(void *)string isKindOfClass:[NSObject class]]);
        CHECK([(NSObject *)(void *)string retain] == (NSObject *)(void *)string);
        CHECK(CFStringGetLength(string) == (CFIndex)strlen("corefoundation-only"));
        CHECK(CFStringCompare(string, CFSTR("corefoundation-only"), 0) == kCFCompareEqualTo);
        [(NSObject *)(void *)string release];
    }

    CFStringRef constant = CFSTR("constant");
    CHECK(isClassNamed((id)constant, "__NSCFConstantString"));
    CHECK(class_getSuperclass(object_getClass((id)constant)) == objc_getClass("__NSCFString"));
    CHECK([(NSObject *)(void *)constant isKindOfClass:[NSObject class]]);
    CHECK(CFStringGetLength(constant) == 8);

    CFStringRef kept =
        CFStringCreateWithCString(kCFAllocatorDefault, "retained", kCFStringEncodingUTF8);
    CHECK(kept != NULL);
    if (kept != NULL) {
        CHECK(CFRetain(kept) == kept);
        CFRelease(kept);
        CHECK(CFStringGetLength(kept) == 8);
        CFRelease(kept);
    }

    CFMutableStringRef mutable = CFStringCreateMutable(kCFAllocatorDefault, 0);
    CHECK(mutable != NULL);
    if (mutable != NULL) {
        CHECK(isClassNamed((id) mutable, "__NSCFString"));
        CHECK(class_getSuperclass(object_getClass((id) mutable)) == root);
        CFStringAppendCString(mutable, "hello world", kCFStringEncodingUTF8);
        CHECK(CFStringGetLength(mutable) == 11);
        CHECK(CFStringHasPrefix(mutable, CFSTR("hello")));
        CFRelease(mutable);
    }

    int value = 42;
    CFNumberRef number = CFNumberCreate(kCFAllocatorDefault, kCFNumberIntType, &value);
    CHECK(number != NULL);
    if (number != NULL) {
        int output = 0;
        CHECK(isClassNamed((id)number, "__NSCFNumber"));
        CHECK(class_getSuperclass(object_getClass((id)number)) == root);
        CHECK([(NSObject *)(void *)number isKindOfClass:[NSObject class]]);
        CHECK(CFNumberGetValue(number, kCFNumberIntType, &output));
        CHECK(output == 42);
        [(NSObject *)(void *)number release];
    }

    CHECK(isClassNamed((id)kCFBooleanTrue, "__NSCFBoolean"));
    CHECK(class_getSuperclass(object_getClass((id)kCFBooleanTrue)) ==
          objc_getClass("__NSCFNumber"));
    CHECK([(NSObject *)(void *)kCFBooleanTrue isKindOfClass:[NSObject class]]);
    CHECK(CFBooleanGetValue(kCFBooleanTrue));
    CFRetain(kCFBooleanTrue);
    CFRelease(kCFBooleanTrue);

    CHECK(isClassNamed((id)kCFNull, "NSNull"));
    CHECK(class_getSuperclass(object_getClass((id)kCFNull)) == root);

    return finish("foundation-cf");
}
