/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * A program that links CoreFoundation alone, without -lobjc. CoreFoundation links Foundation upward
 * and gives out libobjc's names, so the program has both (ADR-327). The classes of a string and a
 * number, -hasPrefix: and -stringValue were measured in such a program on macOS 26.3 (arm64).
 */

#include <CoreFoundation/CoreFoundation.h>
#include <mach-o/dyld.h>
#include <objc/NSObject.h>
#include <objc/runtime.h>
#include <string.h>

#include "check.h"

extern void *objc_autoreleasePoolPush(void);
extern void objc_autoreleasePoolPop(void *pool);

/* What Foundation adds, sent without its headers. */
@interface NSObject (Foundation)
- (BOOL)hasPrefix:(CFStringRef)prefix;
- (CFStringRef)stringValue;
- (int)intValue;
- (CFStringRef)domain;
- (CFStringRef)stringByAppendingString:(CFStringRef)other;
+ (CFStringRef)stringWithUTF8String:(const char *)text;
+ (id)indexPathWithIndex:(NSUInteger)index;
- (NSUInteger)length;
@end

/* The object's class and those above it, with a space between the names. */
static BOOL isOfClasses(CFTypeRef object, const char *want)
{
    char names[256] = "";

    for (Class cls = object_getClass((id)object); cls != Nil; cls = class_getSuperclass(cls)) {
        if (names[0] != '\0')
            strlcat(names, " ", sizeof(names));
        strlcat(names, class_getName(cls), sizeof(names));
    }
    if (strcmp(names, want) == 0)
        return YES;
    printf("foundation-cf: got %s\n", names);
    return NO;
}

#define STRING "NSMutableString NSString NSObject"
#define NUMBER "__NSCFNumber NSNumber NSValue NSObject"

/* What a program does with strings, numbers and errors that CoreFoundation made. */
static void objects(void)
{
    CFStringRef const string =
        CFStringCreateWithCString(NULL, "a string of CoreFoundation", kCFStringEncodingUTF8);
    CFMutableStringRef const mutable = CFStringCreateMutableCopy(NULL, 0, string);
    CFStringRef const small = [objc_getClass("NSString") stringWithUTF8String:"small"];
    int const integer = 42;
    double const real = 1.5;
    CFNumberRef const number = CFNumberCreate(NULL, kCFNumberIntType, &integer);
    CFNumberRef const fraction = CFNumberCreate(NULL, kCFNumberDoubleType, &real);
    CFErrorRef const error = CFErrorCreate(NULL, kCFErrorDomainPOSIX, 2, NULL);

    CHECK(isOfClasses(string, "__NSCFString " STRING));
    CHECK([(id)string hasPrefix:CFSTR("a str")]);
    CHECK(![(id)string hasPrefix:CFSTR("b")]);
    CHECK(isOfClasses(mutable, "__NSCFString " STRING));
    CHECK(isOfClasses(CFSTR("constant"), "__NSCFConstantString __NSCFString " STRING));
    CHECK(isOfClasses(small, "NSTaggedPointerString NSString NSObject"));
    CHECK(CFEqual([(id)small stringByAppendingString:CFSTR("er")], CFSTR("smaller")));
    CHECK([(id)string isKindOfClass:objc_getClass("NSString")]);

    CHECK(isOfClasses(number, NUMBER));
    CHECK(isOfClasses(fraction, NUMBER));
    CHECK(CFEqual([(id)number stringValue], CFSTR("42")));
    CHECK([(id)fraction intValue] == 1);
    CHECK(isOfClasses(kCFBooleanTrue, "__NSCFBoolean " NUMBER));
    CHECK([(id)kCFBooleanTrue intValue] == 1);

    CHECK(isOfClasses(error, "__NSCFError NSError NSObject"));
    CHECK(CFEqual([(id)error domain], kCFErrorDomainPOSIX));
    CHECK(isOfClasses(kCFNull, "NSNull NSObject"));

    /* A path of one small index is in the pointer, whose class Foundation tells libobjc. */
    CHECK([[objc_getClass("NSIndexPath") indexPathWithIndex:7] length] == 1);

    CFRelease(error);
    CFRelease(fraction);
    CFRelease(number);
    CFRelease(mutable);
    CFRelease(string);
}

/* dyld runs this before the initializers of a library that is only linked upward. */
__attribute__((constructor)) static void early(void)
{
    void *const pool = objc_autoreleasePoolPush();

    objects();
    objc_autoreleasePoolPop(pool);
}

static BOOL isLoaded(const char *path)
{
    for (uint32_t i = 0; i < _dyld_image_count(); i++)
        if (strcmp(_dyld_get_image_name(i), path) == 0)
            return YES;
    return NO;
}

int main(void)
{
    void *const pool = objc_autoreleasePoolPush();

    CHECK(isLoaded("/System/Library/Frameworks/Foundation.framework/Versions/C/Foundation"));
    objects();
    objc_autoreleasePoolPop(pool);
    return finish("foundation-cf");
}
