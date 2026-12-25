/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * The CFString literal check: a real compiler's @"..." literals read through our
 * CFString, and the two Foundation keys as real constant-string objects.
 *
 * The framework objects are built against the S13 seam by run-host.sh; this file
 * compiles normally and may use stdio. It links no Foundation library — the
 * objects CFString.o and NSString.o carry everything, which is the point.
 */
#include <CoreFoundation/CFString.h>
#include <Foundation/NSString.h>

#include <stdio.h>
#include <string.h>

/*
 * The two keys are defined by the archived Foundation prototype
 * (Docs/design/archive/c-prototype/Foundation-src/NSString.c), but no public
 * header declares them yet, so the test states the declarations it links
 * against. When Foundation.h grows them, drop these.
 */
extern NSString *const NSDebugDescriptionErrorKey;
extern NSString *const NSKeyedArchiveRootObjectKey;

/* literal.m */
extern const void *cf_string_test_ascii_literal(void);
extern const void *cf_string_test_utf8_literal(void);

/* What clang emits for @"héllo→" on this host (otool -s __DATA __cfstring):
 * the arrow is outside MacRoman, so the literal goes out as UTF-16, flag 0x7d0,
 * not the 8-bit 0x7c8 form "hello" uses. The check asserts the observed truth. */
static const uint32_t kFlagsEightBit = 0x7c8u;
static const uint32_t kFlagsUTF16 = 0x7d0u;

static int passed;

/* One line per check; the first failure prints the count and exits non-zero. */
#define CHECK(condition, what)                                                                     \
    do {                                                                                           \
        if (!(condition)) {                                                                        \
            printf("FAIL - %s\n", (what));                                                         \
            printf("cf-string: %d checks passed, 1 failed\n", passed);                             \
            return 1;                                                                              \
        }                                                                                          \
        passed++;                                                                                  \
        printf("ok   - %s\n", (what));                                                             \
    } while (0)

int main(void)
{
    const CFStringRef ascii = (CFStringRef)cf_string_test_ascii_literal();
    const CFStringRef utf8 = (CFStringRef)cf_string_test_utf8_literal();
    const struct __CFConstString *ascii_raw = (const struct __CFConstString *)ascii;
    const struct __CFConstString *utf8_raw = (const struct __CFConstString *)utf8;
    const struct __CFConstString *debug_raw =
        (const struct __CFConstString *)NSDebugDescriptionErrorKey;
    const struct __CFConstString *root_raw =
        (const struct __CFConstString *)NSKeyedArchiveRootObjectKey;
    char buffer[64];

    /* @"hello": the 8-bit constant form, read through CFString. */
    CHECK(ascii_raw->flags == kFlagsEightBit, "ascii literal uses the 8-bit 0x7c8 form");
    CHECK(CFStringGetLength(ascii) == 5, "ascii literal length is 5");
    CHECK(CFStringGetCString(ascii, buffer, (CFIndex)sizeof buffer, kCFStringEncodingUTF8) &&
              strcmp(buffer, "hello") == 0,
          "ascii literal round-trips to UTF-8 \"hello\"");

    /* @"héllo→": the UTF-16 constant form, 6 units, 9 UTF-8 bytes. */
    CHECK(utf8_raw->flags == kFlagsUTF16, "non-ASCII literal uses the UTF-16 0x7d0 form");
    CHECK(utf8_raw->length == 6 && CFStringGetLength(utf8) == 6,
          "non-ASCII literal length is 6 UTF-16 units");
    {
        static const char expected[] = {'h', (char)0xc3, (char)0xa9, 'l',        'l',
                                        'o', (char)0xe2, (char)0x86, (char)0x92, '\0'};
        CHECK(CFStringGetCString(utf8, buffer, (CFIndex)sizeof buffer, kCFStringEncodingUTF8) &&
                  strlen(buffer) == 9 && memcmp(buffer, expected, sizeof expected) == 0,
              "non-ASCII literal encodes to the expected 9 UTF-8 bytes");
    }

    /* A string built from the same bytes must equal the literal and hash alike. */
    {
        static const char bytes[] = {'h', (char)0xc3, (char)0xa9, 'l',        'l',
                                     'o', (char)0xe2, (char)0x86, (char)0x92, '\0'};
        CFStringRef made = CFStringCreateWithCString(NULL, bytes, kCFStringEncodingUTF8);
        CHECK(made != NULL && CFStringCompare(made, utf8, 0) == kCFCompareEqualTo,
              "created copy of the literal's bytes compares equal");
        CHECK(made != NULL && CFStringHash(made) == CFStringHash(utf8),
              "created copy has the literal's CFStringHash");
    }

    /* Ordering. */
    {
        CFStringRef abc = CFStringCreateWithCString(NULL, "abc", kCFStringEncodingUTF8);
        CFStringRef abd = CFStringCreateWithCString(NULL, "abd", kCFStringEncodingUTF8);
        CHECK(abc != NULL && abd != NULL && CFStringCompare(abc, abd, 0) == kCFCompareLessThan,
              "CFStringCompare orders \"abc\" before \"abd\"");
    }

    /* Liveness: creation raises the count by one, retain does not move it, the
     * last release lowers it back, and a constant never moves it at all. */
    {
        CFIndex before = CFStringGetLiveCount();
        CFStringRef counted = CFStringCreateWithCString(NULL, "counted", kCFStringEncodingUTF8);
        CHECK(counted != NULL && CFStringGetLiveCount() == before + 1,
              "creating a string raises CFStringGetLiveCount by one");
        CFRetain(counted);
        CHECK(CFStringGetLiveCount() == before + 1,
              "CFRetain does not change CFStringGetLiveCount");
        CFRelease(counted);
        CHECK(CFStringGetLiveCount() == before + 1,
              "CFRelease with a reference left keeps the string live");
        CFRelease(counted);
        CHECK(CFStringGetLiveCount() == before,
              "the last CFRelease returns CFStringGetLiveCount to its previous value");

        CFIndex before_constant = CFStringGetLiveCount();
        CFRetain(ascii);
        CFRelease(ascii);
        CFRelease(ascii);
        CHECK(CFStringGetLiveCount() == before_constant,
              "retain and release of a constant never change CFStringGetLiveCount");
    }

    /* The Foundation keys are real 8-bit constant strings, not NULLs. */
    CHECK(NSDebugDescriptionErrorKey != NULL, "NSDebugDescriptionErrorKey is non-NULL");
    CHECK(strlen((const char *)debug_raw->bytes) == 23 && debug_raw->length == 23 &&
              CFStringGetLength((CFStringRef)NSDebugDescriptionErrorKey) == 23 &&
              memcmp(debug_raw->bytes, "NSDebugDescriptionError", 24) == 0,
          "NSDebugDescriptionErrorKey is \"NSDebugDescriptionError\"");
    CHECK(debug_raw->flags == kFlagsEightBit &&
              debug_raw->isa == (const void *)&__CFConstantStringClassReference,
          "NSDebugDescriptionErrorKey is an 8-bit constant with the literal isa");

    CHECK(NSKeyedArchiveRootObjectKey != NULL, "NSKeyedArchiveRootObjectKey is non-NULL");
    CHECK(strlen((const char *)root_raw->bytes) == 5 && root_raw->length == 5 &&
              CFStringGetLength((CFStringRef)NSKeyedArchiveRootObjectKey) == 5 &&
              memcmp(root_raw->bytes, "$root", 6) == 0,
          "NSKeyedArchiveRootObjectKey is \"$root\"");
    CHECK(root_raw->flags == kFlagsEightBit &&
              root_raw->isa == (const void *)&__CFConstantStringClassReference,
          "NSKeyedArchiveRootObjectKey is an 8-bit constant with the literal isa");
    {
        CFStringRef made = CFStringCreateWithCString(NULL, "$root", kCFStringEncodingUTF8);
        CHECK(made != NULL && CFStringCompare(made, (CFStringRef)NSKeyedArchiveRootObjectKey, 0) ==
                                  kCFCompareEqualTo,
              "a created \"$root\" compares equal to NSKeyedArchiveRootObjectKey");
    }

    /* The strong Foundation definition wins the link: had CoreFoundation's weak
     * fallback been used, the class would not be named or subclassed. */
    CHECK(strcmp(__CFConstantStringClassReference.name, "NSConstantString") == 0,
          "__CFConstantStringClassReference.name is \"NSConstantString\"");
    CHECK(__CFConstantStringClassReference.superclass != NULL &&
              strcmp(__CFConstantStringClassReference.superclass->name, "NSString") == 0,
          "its superclass is NSString (the strong Foundation definition)");

    printf("cf-string: %d checks passed\n", passed);
    return 0;
}
