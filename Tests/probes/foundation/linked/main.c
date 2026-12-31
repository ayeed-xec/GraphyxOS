// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// What a program has that links CoreFoundation alone: which libraries CoreFoundation links and how,
// whether Foundation is there before main() and in an initializer, and which classes the objects
// that CoreFoundation makes have. libobjc is not named either: that this links at all shows that
// CoreFoundation gives out its names.

#include <CoreFoundation/CoreFoundation.h>
#include <objc/message.h>
#include <objc/runtime.h>

#include "../../probe.h"
#include "../../windowserver/macho.h"

// run.sh gives a C probe no libraries, so the object asks for this one itself.
__asm__(".linker_option \"-framework\", \"CoreFoundation\"");

static const char foundation[] = "/Foundation.framework/Versions/C/Foundation";
static const char corefoundation[] = "/CoreFoundation.framework/Versions/A/CoreFoundation";

static const struct mach_header_64 *image(const char *end)
{
    for (uint32_t i = 0; i < _dyld_image_count(); i++) {
        const char *const name = _dyld_get_image_name(i);
        size_t const length = strlen(name), wanted = strlen(end);

        if (length >= wanted && strcmp(name + length - wanted, end) == 0)
            return (const struct mach_header_64 *)_dyld_get_image_header(i);
    }
    return NULL;
}

static void links(void)
{
    const struct mach_header_64 *const header = image(corefoundation);

    if (header == NULL)
        exit(1);
    macho_dylibs(header,
                 ^(const char *kind, const char *name, uint32_t current, uint32_t compatibility) {
                   (void)current;
                   (void)compatibility;
                   printf("link kind=%s name=%s\n", kind, name);
                 });
}

static void object(const char *when, const char *what, CFTypeRef made)
{
    printf("object when=%s case=%s classes=", when, what);
    for (Class cls = object_getClass((id)made); cls != Nil; cls = class_getSuperclass(cls))
        printf("%s%s", class_getName(cls), class_getSuperclass(cls) != Nil ? "," : "\n");
}

static void objects(const char *when)
{
    int const integer = 42;
    CFStringRef const string =
        CFStringCreateWithCString(NULL, "a string of CoreFoundation", kCFStringEncodingUTF8);
    CFStringRef const small = CFStringCreateWithCString(NULL, "small", kCFStringEncodingUTF8);

    printf("foundation when=%s loaded=%d\n", when, image(foundation) != NULL);
    object(when, "string", string);
    object(when, "string-small", small);
    object(when, "string-constant", CFSTR("constant"));
    object(when, "number", CFNumberCreate(NULL, kCFNumberIntType, &integer));
    object(when, "boolean", kCFBooleanTrue);
    object(when, "error", CFErrorCreate(NULL, kCFErrorDomainPOSIX, 2, NULL));
    object(when, "null", kCFNull);
    object(when, "array", CFArrayCreateMutable(NULL, 0, &kCFTypeArrayCallBacks));
    object(when, "date", CFDateCreate(NULL, 0));
    printf("message when=%s hasPrefix=%d hasPrefix-empty=%d hasSuffix-empty=%d\n", when,
           ((BOOL(*)(CFTypeRef, SEL, CFStringRef))objc_msgSend)(
               string, sel_registerName("hasPrefix:"), CFSTR("a str")),
           ((BOOL(*)(CFTypeRef, SEL, CFStringRef))objc_msgSend)(
               string, sel_registerName("hasPrefix:"), CFSTR("")),
           ((BOOL(*)(CFTypeRef, SEL, CFStringRef))objc_msgSend)(
               string, sel_registerName("hasSuffix:"), CFSTR("")));
    fflush(stdout);
}

__attribute__((constructor)) static void early(void)
{
    quiet_signals();
    objects("initializer");
}

int main(void)
{
    objects("main");
    links();
    return 0;
}
