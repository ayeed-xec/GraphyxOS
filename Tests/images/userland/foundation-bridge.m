/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * Each function of CFString.c that sends a message to a string which is not a CFString, called
 * with a tagged string and with a subclass that has only what NSString asks for. The expected
 * value is the function's own answer for a CFString of the same text.
 */

#include "foundation.h"

#include <stdlib.h>

static CFStringRef plain(NSString *text)
{
    unichar units[256];
    NSRange const all = NSMakeRange(0, [text length]);
    CFMutableStringRef const copy = CFStringCreateMutable(NULL, 0);

    /* A mutable one is not a tagged pointer, however short it is. */
    [text getCharacters:units range:all];
    CFStringAppendCharacters(copy, units, (CFIndex)all.length);
    return (CFStringRef)CFAutorelease(copy);
}

static NSString *subclass(NSString *text)
{
    unichar units[256];
    NSRange const all = NSMakeRange(0, [text length]);

    [text getCharacters:units range:all];
    return [ProbeString stringWithCharacters:units length:all.length];
}

static void reading(NSString *text, NSString *string)
{
    CFStringRef const right = plain(text), other = (CFStringRef)string;
    CFIndex const length = CFStringGetLength(right);
    CFRange const all = CFRangeMake(0, length), part = CFRangeMake(length / 3, length / 2);
    CFStringEncoding const encodings[] = {kCFStringEncodingUTF8, kCFStringEncodingASCII,
                                          kCFStringEncodingISOLatin1, kCFStringEncodingMacRoman,
                                          kCFStringEncodingUTF16LE};
    int const before = failures;

    CHECK(CFStringGetLength(other) == length);
    CHECK(CFGetTypeID(other) == CFStringGetTypeID());
    CHECK(CFEqual(other, right) && CFEqual(right, other));
    CHECK(CFHash(other) == CFHash(right));
    for (CFIndex i = 0; i < length; i++)
        CHECK(CFStringGetCharacterAtIndex(other, i) == CFStringGetCharacterAtIndex(right, i));

    /* The two that give a pointer may always say that there is none. */
    const UniChar *const units = CFStringGetCharactersPtr(other);
    const char *const bytes = CFStringGetCStringPtr(other, kCFStringEncodingUTF8);
    CHECK(units == NULL || units[0] == CFStringGetCharacterAtIndex(right, 0));
    CHECK(bytes == NULL || (CFIndex)strlen(bytes) == length);

    CHECK(CFStringGetSmallestEncoding(other) == CFStringGetSmallestEncoding(right));
    CHECK(CFStringGetFastestEncoding(other) == CFStringGetFastestEncoding(right) ||
          CFStringGetFastestEncoding(other) == kCFStringEncodingUnicode);
    CHECK(CFStringGetIntValue(other) == CFStringGetIntValue(right));
    CHECK(CFStringGetDoubleValue(other) == CFStringGetDoubleValue(right));
    for (size_t i = 0; i < sizeof(encodings) / sizeof(encodings[0]); i++) {
        char one[600], two[600];
        UInt8 first[600], second[600];
        CFIndex used_one = 0, used_two = 0;
        CFStringEncoding const encoding = encodings[i];

        memset(one, 0, sizeof(one));
        memset(two, 0, sizeof(two));
        if (encoding != kCFStringEncodingUTF16LE) {
            CHECK(CFStringGetCString(other, one, sizeof(one), encoding) ==
                  CFStringGetCString(right, two, sizeof(two), encoding));
            CHECK(strcmp(one, two) == 0);
            CHECK(!CFStringGetCString(other, one, length, encoding));
        }
        CHECK(
            CFStringGetBytes(other, part, encoding, '?', false, first, sizeof(first), &used_one) ==
            CFStringGetBytes(right, part, encoding, '?', false, second, sizeof(second), &used_two));
        CHECK(used_one == used_two && memcmp(first, second, (size_t)used_one) == 0);
        CHECK(CFStringGetBytes(other, all, encoding, 0, false, NULL, 0, &used_one) ==
              CFStringGetBytes(right, all, encoding, 0, false, NULL, 0, &used_two));
        CHECK(used_one == used_two);
        CHECK(!!CFStringIsEncodingAvailable(encoding));
    }

    CFStringRef const copy = CFStringCreateCopy(NULL, other);
    CFStringRef const piece = CFStringCreateWithSubstring(NULL, other, part);
    CFStringRef const right_piece = CFStringCreateWithSubstring(NULL, right, part);
    CFMutableStringRef const mutable = CFStringCreateMutableCopy(NULL, 0, other);
    CHECK(CFEqual(copy, right) && CFEqual(piece, right_piece) && CFEqual(mutable, right));
    CFStringAppend(mutable, CFSTR("!"));
    CHECK(CFStringGetLength(mutable) == length + 1);
    CFRelease(copy);
    CFRelease(piece);
    CFRelease(right_piece);
    CFRelease(mutable);

    for (CFIndex i = 0; i <= length; i++) {
        CFIndex one[3] = {-1, -1, -1}, two[3] = {-2, -2, -2};

        CFStringGetLineBounds(other, CFRangeMake(i, 0), &one[0], &one[1], &one[2]);
        CFStringGetLineBounds(right, CFRangeMake(i, 0), &two[0], &two[1], &two[2]);
        CHECK(memcmp(one, two, sizeof(one)) == 0);
        CFStringGetParagraphBounds(other, CFRangeMake(i, 0), &one[0], &one[1], &one[2]);
        CFStringGetParagraphBounds(right, CFRangeMake(i, 0), &two[0], &two[1], &two[2]);
        CHECK(memcmp(one, two, sizeof(one)) == 0);
    }
    CHECK(CFStringCompare(other, right, kCFCompareCaseInsensitive) == kCFCompareEqualTo);
    CHECK(CFStringCompare(other, CFSTR("b"), 0) == CFStringCompare(right, CFSTR("b"), 0));
    CHECK(CFStringFind(other, CFSTR("e"), 0).location ==
          CFStringFind(right, CFSTR("e"), 0).location);
    if (failures != before)
        printf("bridge: %s of class %s\n", [text UTF8String], object_getClassName(string));
}

static CFLocaleRef locale;

/* The functions that change a string, by number. */
static const char *const changes[] = {
    "insert",  "delete",     "replace",   "replace all", "append",     "characters",
    "ascii",   "latin 1",    "find",      "pad",         "cut",        "pad on the left",
    "trim",    "trim space", "lowercase", "uppercase",   "capitalize", "decompose",
    "compose", "format",     "fold"};

static CFIndex change(CFMutableStringRef string, size_t which)
{
    CFIndex const length = CFStringGetLength(string);
    UniChar const units[] = {'x', 0x4E2D, 'y'};

    switch (which) {
    case 0:
        CFStringInsert(string, length / 2, CFSTR("+-+"));
        break;
    case 1:
        CFStringDelete(string, CFRangeMake(length / 3, length / 3));
        break;
    case 2:
        CFStringReplace(string, CFRangeMake(length / 2, length / 3), CFSTR("caf\u00e9"));
        break;
    case 3:
        CFStringReplaceAll(string, CFSTR("all new"));
        break;
    case 4:
        CFStringAppend(string, CFSTR("\u00e9nd"));
        break;
    case 5:
        CFStringAppendCharacters(string, units, 3);
        break;
    case 6:
        CFStringAppendCString(string, "plain", kCFStringEncodingASCII);
        break;
    case 7:
        CFStringAppendCString(string, "caf\xe9", kCFStringEncodingISOLatin1);
        break;
    case 8:
        return CFStringFindAndReplace(string, CFSTR("e"), CFSTR("EE"), CFRangeMake(0, length),
                                      kCFCompareCaseInsensitive);
    case 9:
        CFStringPad(string, CFSTR("ab"), length + 5, 1);
        break;
    case 10:
        CFStringPad(string, NULL, length / 2, 0);
        break;
    case 11:
        CFStringPad(string, CFSTR("."), length + 1, 0);
        break;
    case 12:
        CFStringTrim(string, CFSTR(" "));
        break;
    case 13:
        CFStringTrimWhitespace(string);
        break;
    case 14:
        CFStringLowercase(string, locale);
        break;
    case 15:
        CFStringUppercase(string, locale);
        break;
    case 16:
        CFStringCapitalize(string, locale);
        break;
    case 17:
        CFStringNormalize(string, kCFStringNormalizationFormD);
        break;
    case 18:
        CFStringNormalize(string, kCFStringNormalizationFormC);
        break;
    case 19:
        CFStringAppendFormat(string, NULL, CFSTR("%d %@"), 7, CFSTR("seven"));
        break;
    case 20:
        CFStringFold(string, kCFCompareCaseInsensitive | kCFCompareDiacriticInsensitive, locale);
        break;
    default:
        return 0;
    }
    return 0;
}

static void changing(NSString *text)
{
    for (size_t which = 0; which < sizeof(changes) / sizeof(changes[0]); which++) {
        ProbeText *const other = [[[ProbeText alloc] initWithText:text] autorelease];
        CFMutableStringRef const right =
            (CFMutableStringRef)CFAutorelease(CFStringCreateMutableCopy(NULL, 0, plain(text)));
        int const before = failures;

        CHECK(change((CFMutableStringRef)other, which) == change(right, which));
        CHECK([other length] == (NSUInteger)CFStringGetLength(right));
        CHECK(CFEqual(right, other));
        if (failures != before)
            printf("bridge: %s of \"%s\": \"%s\", not \"%s\"\n", changes[which], [text UTF8String],
                   [other UTF8String], [(NSString *)right UTF8String]);
    }
}

struct tally string_bridge_checks(void)
{
    static NSString *const texts[] = {@"ae", @"hello", @"12", @" 7.5 ", @"a\nb\r\nc"};
    static NSString *const longer[] = {
        @"The quick brown fox\njumps over the lazy dog, 1234567890 times\r\n",
        @"caf\u00e9 \u4e2d\u6587 e\u0301t\u00e9\u2028one\u2029two",
        @"  \U0001F600 stra\u00dfe \u0130 \t "};
    NSAutoreleasePool *pool = [[NSAutoreleasePool alloc] init];

    locale = CFLocaleCreate(NULL, CFSTR("en_US"));
    for (size_t i = 0; i < sizeof(texts) / sizeof(texts[0]); i++) {
        NSString *const tagged = [NSString stringWithUTF8String:[texts[i] UTF8String]];

        CHECK(strcmp(object_getClassName(tagged), "NSTaggedPointerString") == 0);
        reading(texts[i], tagged);
        reading(texts[i], subclass(texts[i]));
        reading(texts[i], [[[ProbeText alloc] initWithText:texts[i]] autorelease]);
        changing(texts[i]);
    }
    for (size_t i = 0; i < sizeof(longer) / sizeof(longer[0]); i++) {
        reading(longer[i], subclass(longer[i]));
        reading(longer[i], [[[ProbeText alloc] initWithText:longer[i]] autorelease]);
        changing(longer[i]);
    }
    CFRelease(locale);
    [pool drain];
    return (struct tally){checks, failures};
}
