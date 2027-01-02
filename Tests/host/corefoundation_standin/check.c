// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// The stand-in for the Core Foundation runtime against what the Core Foundation headers and
// reference document. On macOS the same file is also built against the real framework
// (REAL_COREFOUNDATION), which proves the expectations themselves. Checks of the stand-in's own
// promises (aborts, live counts, chosen details) are left out there.
#include <CoreFoundation/CFCGTypes.h>
#include <CoreFoundation/CFRuntime.h>
#include <CoreFoundation/CoreFoundation.h>

#include <pthread.h>
#include <stdatomic.h>
#include <sys/wait.h>
#include <unistd.h>

#ifndef REAL_COREFOUNDATION
#include "cf_standin.h"
#endif

static int checks, failures;

static void check_at(bool ok, int line, const char *what)
{
    checks++;
    if (!ok) {
        failures++;
        printf("check.c:%d: failed: %s\n", line, what);
    }
}

#define CHECK(condition) check_at((condition), __LINE__, #condition)

// True if the string holds exactly this UTF-8 text.
static bool holds(CFStringRef string, const char *expected)
{
    char buffer[512];

    return string != NULL &&
           CFStringGetCString(string, buffer, sizeof buffer, kCFStringEncodingUTF8) &&
           strcmp(buffer, expected) == 0;
}

// The same for a string that the caller owns: it is released.
static bool gives(CFStringRef string, const char *expected)
{
    bool ok = holds(string, expected);

    if (string != NULL)
        CFRelease(string);
    return ok;
}

static CFStringRef make(const char *text)
{
    return CFStringCreateWithCString(NULL, text, kCFStringEncodingUTF8);
}

// A class of our own, as a framework registers one

struct box {
    CFRuntimeBase base;
    int value;
    unsigned char rest[100];
};

static int inits;
static atomic_int finalizes;
static CFTypeID box_type;

static void box_init(CFTypeRef cf)
{
    // CFRuntime.h: these work on the instance when init is called.
    if (CFGetTypeID(cf) == box_type && CFGetRetainCount(cf) >= 1)
        inits++;
}

static void box_finalize(CFTypeRef cf)
{
    (void)cf;
    atomic_fetch_add(&finalizes, 1);
}

static Boolean box_equal(CFTypeRef a, CFTypeRef b)
{
    return ((const struct box *)a)->value == ((const struct box *)b)->value;
}

static CFHashCode box_hash(CFTypeRef cf)
{
    return (CFHashCode)((const struct box *)cf)->value;
}

static CFStringRef box_format(CFTypeRef cf, CFDictionaryRef options)
{
    (void)options;
    return CFStringCreateWithFormat(NULL, NULL, CFSTR("box of %d"),
                                    ((const struct box *)cf)->value);
}

static CFStringRef box_describe(CFTypeRef cf)
{
    return CFStringCreateWithFormat(NULL, NULL, CFSTR("<Box %d>"), ((const struct box *)cf)->value);
}

static const CFRuntimeClass box_class = {.className = "Box",
                                         .init = box_init,
                                         .finalize = box_finalize,
                                         .equal = box_equal,
                                         .hash = box_hash,
                                         .copyFormattingDesc = box_format,
                                         .copyDebugDesc = box_describe};
static const CFRuntimeClass plain_class = {.className = "Plain"};

static struct box *box_create(int value)
{
    struct box *box = (struct box *)(uintptr_t)_CFRuntimeCreateInstance(
        NULL, box_type, sizeof(struct box) - sizeof(CFRuntimeBase), NULL);

    box->value = value;
    return box;
}

static void check_runtime(void)
{
    CFTypeID plain_type = _CFRuntimeRegisterClass(&plain_class);

    box_type = _CFRuntimeRegisterClass(&box_class);
    CHECK(box_type != _kCFRuntimeNotATypeID && plain_type != _kCFRuntimeNotATypeID);
    CHECK(box_type != plain_type);
    CHECK(_CFRuntimeGetClassWithTypeID(box_type) == &box_class);
    CHECK(gives(CFCopyTypeIDDescription(box_type), "Box"));
    CHECK(gives(CFCopyTypeIDDescription(CFStringGetTypeID()), "CFString"));

    struct box *a = box_create(7), *b = box_create(7), *c = box_create(8);
    bool zeroed = true;

    for (size_t i = 0; i < sizeof a->rest; i++)
        zeroed = zeroed && a->rest[i] == 0;
    CHECK(zeroed);
    CHECK(inits == 3);
    CHECK(CFGetTypeID(a) == box_type);
    CHECK(CFGetAllocator(a) == kCFAllocatorSystemDefault);

    CHECK(CFGetRetainCount(a) == 1);
    CHECK(CFRetain(a) == a);
    CHECK(CFGetRetainCount(a) == 2);
    CFRelease(a);
    CHECK(CFGetRetainCount(a) == 1);

    CHECK(CFEqual(a, a) && CFEqual(a, b) && !CFEqual(a, c));
    CHECK(CFHash(a) == 7 && CFHash(a) == CFHash(b));
    CHECK(gives(CFCopyDescription(a), "<Box 7>"));
    CHECK(gives(CFStringCreateWithFormat(NULL, NULL, CFSTR("%@!"), (CFTypeRef)a), "box of 7!"));

    atomic_store(&finalizes, 0);
    CFRelease(a);
    CHECK(atomic_load(&finalizes) == 1);
    CFRelease(b);
    CFRelease(c);
    CHECK(atomic_load(&finalizes) == 3);

    // Without functions: identity, the pointer as hash, a simple description.
    CFTypeRef p = _CFRuntimeCreateInstance(NULL, plain_type, 0, NULL);
    CFTypeRef q = _CFRuntimeCreateInstance(kCFAllocatorDefault, plain_type, 0, NULL);
    char text[100] = "";
    CFStringRef description = CFCopyDescription(p);

    CHECK(CFEqual(p, p) && !CFEqual(p, q));
    CHECK(CFHash(p) == (CFHashCode)(uintptr_t)p);
    CFStringGetCString(description, text, sizeof text, kCFStringEncodingUTF8);
    CHECK(strncmp(text, "<Plain 0x", 9) == 0);
    CFRelease(description);
    CFRelease(p);
    CFRelease(q);

    // An unknown type, and an allocator that gives no memory.
    CHECK(_CFRuntimeCreateInstance(NULL, 1000, 0, NULL) == NULL);
    CHECK(_CFRuntimeCreateInstance(kCFAllocatorNull, box_type, 0, NULL) == NULL);

    // A static instance can be released for ever.
    static struct box fixed;

    _CFRuntimeInitStaticInstance(&fixed, box_type);
    CHECK(inits == 4);
    CHECK(CFGetTypeID(&fixed) == box_type);
    for (int i = 0; i < 5; i++)
        CFRelease(&fixed);
    CHECK(CFRetain(&fixed) == &fixed && atomic_load(&finalizes) == 3);
}

static void check_constants(void)
{
    CHECK(kCFAllocatorDefault == NULL);
    CHECK(CFGetTypeID(kCFAllocatorNull) == CFAllocatorGetTypeID());
    CHECK(CFAllocatorGetDefault() == kCFAllocatorSystemDefault);
    CHECK(_CFAllocatorIsSystemDefault(NULL) && !_CFAllocatorIsSystemDefault(kCFAllocatorNull));
    CHECK(CFAllocatorAllocate(kCFAllocatorNull, 16, 0) == NULL);
    CHECK(CFAllocatorAllocate(NULL, 0, 0) == NULL);

    char *memory = CFAllocatorAllocate(NULL, 16, 0);

    CHECK(memory != NULL);
    memset(memory, 1, 16);
    CFAllocatorDeallocate(kCFAllocatorNull, memory);
    CHECK(memory[15] == 1);
    CFAllocatorDeallocate(NULL, memory);

    CHECK(CFGetTypeID(kCFNull) == CFNullGetTypeID());
    CHECK(CFGetTypeID(kCFBooleanTrue) == CFBooleanGetTypeID());
    CHECK(CFBooleanGetValue(kCFBooleanTrue) && !CFBooleanGetValue(kCFBooleanFalse));
    CHECK(CFEqual(kCFBooleanTrue, kCFBooleanTrue) && !CFEqual(kCFBooleanTrue, kCFBooleanFalse));
    CHECK(!CFEqual(kCFNull, kCFBooleanFalse));
    CFRelease(kCFNull);
    CFRelease(kCFBooleanTrue);
    CHECK(CFRetain(kCFBooleanTrue) == kCFBooleanTrue);

    CGRect rect = {{1, 2}, {3, 4}};

    CHECK(sizeof(CGFloat) == 8 && sizeof rect == 32 && rect.origin.y == 2 && rect.size.width == 3);
}

static void check_strings(void)
{
    CFStringRef constant = CFSTR("hello"), made = make("hello");

    CHECK(CFGetTypeID(constant) == CFStringGetTypeID());
    CHECK(CFStringGetLength(constant) == 5 && CFStringGetLength(CFSTR("")) == 0);
    CHECK(holds(constant, "hello") && holds(CFSTR(""), ""));
    CHECK(CFEqual(constant, made) && CFEqual(made, constant));
    CHECK(CFHash(constant) == CFHash(made));
    for (int i = 0; i < 5; i++)
        CFRelease(constant);
    CHECK(holds(constant, "hello"));
    CHECK(!CFEqual(constant, CFSTR("hellO")) && !CFEqual(constant, CFSTR("hell")));

    // U+00E9, U+20AC, U+1F600: 2, 3 and 4 bytes of UTF-8; the last is two UTF-16 units.
    const char *wide = "\303\251\342\202\254\360\237\230\200";
    CFStringRef wide_made = make(wide),
                wide_constant = CFSTR("\303\251\342\202\254\360\237\230\200");

    CHECK(CFStringGetLength(wide_made) == 4 && holds(wide_made, wide));
    CHECK(CFStringGetLength(wide_constant) == 4 && holds(wide_constant, wide));
    CHECK(CFEqual(wide_made, wide_constant) && CFHash(wide_made) == CFHash(wide_constant));

    // RFC 3629: an overlong form, a surrogate, beyond U+10FFFF, a cut sequence, a lone trail byte.
    static const char *const invalid[] = {"\300\200",
                                          "\340\200\200",
                                          "\360\200\200\200",
                                          "\355\240\200",
                                          "\364\220\200\200",
                                          "\342\202",
                                          "\342\202x",
                                          "\200",
                                          "\377"};

    for (size_t i = 0; i < sizeof invalid / sizeof *invalid; i++)
        CHECK(make(invalid[i]) == NULL);

    // The buffer needs room for the NUL.
    char buffer[16];

    CHECK(!CFStringGetCString(constant, buffer, 5, kCFStringEncodingUTF8));
    CHECK(CFStringGetCString(constant, buffer, 6, kCFStringEncodingASCII));
    CHECK(strcmp(buffer, "hello") == 0);
    CHECK(!CFStringGetCString(wide_made, buffer, 9, kCFStringEncodingUTF8));
    CHECK(CFStringGetCString(wide_made, buffer, 10, kCFStringEncodingUTF8));
    CHECK(!CFStringGetCString(wide_made, buffer, 16, kCFStringEncodingASCII));
    CHECK(!CFStringGetCString(wide_made, buffer, 16, kCFStringEncodingISOLatin1));

    CFStringRef latin = CFStringCreateWithCString(NULL, "\351", kCFStringEncodingISOLatin1);

    CHECK(holds(latin, "\303\251"));
    CHECK(CFStringGetCString(latin, buffer, 2, kCFStringEncodingISOLatin1));
    CHECK(strcmp(buffer, "\351") == 0);
    CFRelease(latin);

    const char *direct = CFStringGetCStringPtr(constant, kCFStringEncodingUTF8);

    CHECK(direct == NULL || strcmp(direct, "hello") == 0);
    CHECK(CFStringGetCStringPtr(wide_made, kCFStringEncodingASCII) == NULL);

    CHECK(CFStringGetMaximumSizeForEncoding(10, kCFStringEncodingASCII) >= 10);
    CHECK(CFStringGetMaximumSizeForEncoding(4, kCFStringEncodingUTF8) >= 9);
    CHECK(CFStringGetMaximumSizeForEncoding(LONG_MAX, kCFStringEncodingUTF8) == kCFNotFound);

    CHECK(CFStringCompare(CFSTR("a"), CFSTR("b"), 0) == kCFCompareLessThan);
    CHECK(CFStringCompare(CFSTR("b"), CFSTR("a"), 0) == kCFCompareGreaterThan);
    CHECK(CFStringCompare(constant, made, 0) == kCFCompareEqualTo);
    CHECK(CFStringCompare(CFSTR("ab"), CFSTR("abc"), 0) == kCFCompareLessThan);
    CHECK(CFStringCompare(CFSTR("abc"), CFSTR("ab"), 0) == kCFCompareGreaterThan);
    CHECK(CFStringCompare(CFSTR("ABC"), CFSTR("abc"), 0) == kCFCompareLessThan);
    CHECK(CFStringCompare(CFSTR("ABC"), CFSTR("abc"), kCFCompareCaseInsensitive) ==
          kCFCompareEqualTo);

    CHECK(gives(CFStringCreateCopy(NULL, wide_made), wide));
    CHECK(gives(CFStringCreateCopy(NULL, constant), "hello"));
    CFRelease(wide_made);
    CFRelease(made);
}

static void check_formats(void)
{
#define FORMAT(expected, ...)                                                                      \
    CHECK(gives(CFStringCreateWithFormat(NULL, NULL, __VA_ARGS__), expected))
    FORMAT("plain", CFSTR("plain"));
    FORMAT("100%", CFSTR("%d%%"), 100);
    FORMAT("a-b", CFSTR("%s-%s"), "a", "b");
    FORMAT("-5 2147483647", CFSTR("%d %d"), -5, INT_MAX);
    FORMAT("-9223372036854775808", CFSTR("%ld"), LONG_MIN);
    FORMAT("18446744073709551615", CFSTR("%lu"), ULONG_MAX);
    FORMAT("0.5 1e+20 3", CFSTR("%g %g %g"), 0.5, 1e20, 3.0);
    FORMAT("0x0 0x1f", CFSTR("%p %p"), (void *)0, (void *)0x1f);
    FORMAT("[  42] [42  ] [0042]", CFSTR("[%4d] [%-4d] [%04d]"), 42, 42, 42);
    FORMAT("3.14 ff +1", CFSTR("%.2f %x %+d"), 3.14159, 255U, 1);
    FORMAT("   ab", CFSTR("%*s"), 5, "ab");
    FORMAT("ab", CFSTR("%.2s"), "abc");
    FORMAT("x=y", CFSTR("%@=%@"), CFSTR("x"), CFSTR("y"));
    FORMAT("(null)", CFSTR("%@"), (CFTypeRef)NULL);
    FORMAT("\303\251 z", CFSTR("%@ %c"), CFSTR("\303\251"), 'z');

    CFMutableStringRef string = CFStringCreateMutable(NULL, 0);
    static const UniChar units[] = {'u', 0x20ac};

    CHECK(CFStringGetLength(string) == 0 && CFGetTypeID(string) == CFStringGetTypeID());
    CFStringAppend(string, CFSTR("ab"));
    CFStringAppendCString(string, "cd", kCFStringEncodingASCII);
    CFStringAppendCharacters(string, units, 2);
    CFStringAppendFormat(string, NULL, CFSTR("%d%@"), 7, CFSTR("e"));
    CHECK(holds(string, "abcdu\342\202\2547e"));
    CHECK(CFStringGetLength(string) == 8);

    // The copy does not change with the original.
    CFStringRef copy = CFStringCreateCopy(NULL, string);
    CFMutableStringRef other = CFStringCreateMutableCopy(NULL, 0, CFSTR("ab"));

    CHECK(CFEqual(copy, string) && CFHash(copy) == CFHash(string));
    CFStringAppend(string, CFSTR("!"));
    CHECK(holds(copy, "abcdu\342\202\2547e") && !CFEqual(copy, string));
    CFStringAppend(other, other);
    CHECK(holds(other, "abab"));
    CFRelease(other);
    CFRelease(copy);
    CFRelease(string);
}

// Counts of the calls that an allocator gets: retain, release, deallocate.
static const void *lender_retain(const void *info)
{
    ((int *)(uintptr_t)info)[0]++;
    return info;
}

static void lender_release(const void *info)
{
    ((int *)(uintptr_t)info)[1]++;
}

static void lender_take_back(void *bytes, void *info)
{
    (void)bytes;
    ((int *)info)[2]++;
}

static void check_data(void)
{
    static const UInt8 bytes[] = {1, 2, 3, 4, 5};
    UInt8 out[8] = {0};
    CFDataRef data = CFDataCreate(NULL, bytes, 5), same = CFDataCreate(NULL, bytes, 5);
    CFDataRef shorter = CFDataCreate(NULL, bytes, 4), empty = CFDataCreate(NULL, NULL, 0);

    CHECK(CFGetTypeID(data) == CFDataGetTypeID());
    CHECK(CFDataGetLength(data) == 5 && CFDataGetLength(empty) == 0);
    CHECK(CFDataGetBytePtr(data) != bytes && memcmp(CFDataGetBytePtr(data), bytes, 5) == 0);
    CHECK(CFEqual(data, same) && CFHash(data) == CFHash(same) && !CFEqual(data, shorter));
    CFDataGetBytes(data, CFRangeMake(1, 3), out);
    CHECK(out[0] == 2 && out[2] == 4 && out[3] == 0);

    CFDataRef copy = CFDataCreateCopy(NULL, data);

    CHECK(CFEqual(copy, data));
    CFRelease(copy);
    CFRelease(data);
    CFRelease(shorter);
    CFRelease(empty);

    // No copy: the same pointer; kCFAllocatorNull does not free it, kCFAllocatorMalloc does.
    data = CFDataCreateWithBytesNoCopy(NULL, bytes, 5, kCFAllocatorNull);
    CHECK(CFDataGetBytePtr(data) == bytes && CFEqual(data, same));
    copy = CFDataCreateCopy(NULL, data);
    CHECK(CFEqual(copy, data));
    CFRelease(copy);
    CFRelease(data);

    UInt8 *owned = malloc(3);

    memcpy(owned, bytes, 3);
    data = CFDataCreateWithBytesNoCopy(NULL, owned, 3, kCFAllocatorMalloc);
    CHECK(CFDataGetBytePtr(data) == owned);
    CFRelease(data);

    // An allocator of the caller: the data keeps it, and it gets the bytes back once.
    int counts[3] = {0, 0, 0};
    CFAllocatorContext context = {.info = counts,
                                  .retain = lender_retain,
                                  .release = lender_release,
                                  .deallocate = lender_take_back};
    CFAllocatorRef lender = CFAllocatorCreate(NULL, &context);

    CHECK(CFGetTypeID(lender) == CFAllocatorGetTypeID() && counts[0] == 1);
    data = CFDataCreateWithBytesNoCopy(NULL, bytes, 5, lender);
    CFRelease(lender);
    CHECK(CFDataGetBytePtr(data) == bytes && counts[1] == 0 && counts[2] == 0);
    CFRelease(data);
    CHECK(counts[0] == 1 && counts[1] == 1 && counts[2] == 1);

    CFMutableDataRef grown = CFDataCreateMutable(NULL, 0);

    CHECK(CFDataGetLength(grown) == 0);
    CFDataAppendBytes(grown, bytes, 5);
    CHECK(CFEqual(grown, same));
    CFDataDeleteBytes(grown, CFRangeMake(1, 2));
    CHECK(CFDataGetLength(grown) == 3 && memcmp(CFDataGetBytePtr(grown), "\1\4\5", 3) == 0);
    CFDataSetLength(grown, 1);
    CFDataSetLength(grown, 3);
    CHECK(memcmp(CFDataGetBytePtr(grown), "\1\0\0", 3) == 0);
    CFDataIncreaseLength(grown, 1000);
    CHECK(CFDataGetLength(grown) == 1003 && CFDataGetBytePtr(grown)[1002] == 0);
    CFDataGetMutableBytePtr(grown)[1002] = 9;
    CHECK(CFDataGetBytePtr(grown)[1002] == 9);
    CFDataSetLength(grown, 0);
    for (int i = 0; i < 1000; i++)
        CFDataAppendBytes(grown, bytes, 5);
    CHECK(CFDataGetLength(grown) == 5000 && CFDataGetBytePtr(grown)[4999] == 5);

    CFMutableDataRef fixed = CFDataCreateMutableCopy(NULL, 8, same);

    CFDataAppendBytes(fixed, bytes, 3);
    CHECK(CFDataGetLength(fixed) == 8 && memcmp(CFDataGetBytePtr(fixed) + 4, "\5\1\2\3", 4) == 0);
    CHECK(CFDataGetLength(same) == 5);
    CFRelease(fixed);
    CFRelease(grown);
    CFRelease(same);
}

static void add_length(const void *value, void *context)
{
    *(CFIndex *)context += CFStringGetLength(value);
}

static void check_arrays(void)
{
    struct box *box = box_create(1);
    const void *values[] = {CFSTR("a"), box, CFSTR("ccc")}, *out[2];
    CFArrayRef array = CFArrayCreate(NULL, values, 3, &kCFTypeArrayCallBacks);

    CHECK(CFGetTypeID(array) == CFArrayGetTypeID() && CFArrayGetCount(array) == 3);
    CHECK(CFGetRetainCount(box) == 2);
    CHECK(CFArrayGetValueAtIndex(array, 1) == box);
    CFArrayGetValues(array, CFRangeMake(1, 2), out);
    CHECK(out[0] == box && CFEqual(out[1], CFSTR("ccc")));

    CFStringRef ccc = make("ccc");
    CFRange all = CFRangeMake(0, 3);

    CHECK(CFArrayContainsValue(array, all, ccc));
    CHECK(CFArrayGetFirstIndexOfValue(array, all, ccc) == 2);
    CHECK(CFArrayGetFirstIndexOfValue(array, CFRangeMake(0, 2), ccc) == kCFNotFound);
    CFRelease(ccc);

    CFMutableArrayRef changed = CFArrayCreateMutableCopy(NULL, 0, array);

    CHECK(CFEqual(changed, array) && CFHash(changed) == CFHash(array));
    CHECK(CFGetRetainCount(box) == 3);
    CFArraySetValueAtIndex(changed, 1, CFSTR("bb"));
    CHECK(CFGetRetainCount(box) == 2 && !CFEqual(changed, array));

    CFIndex total = 0;

    CFArrayApplyFunction(changed, all, add_length, &total);
    CHECK(total == 6);
    CFArrayInsertValueAtIndex(changed, 0, box);
    CFArrayAppendValue(changed, box);
    CHECK(CFArrayGetCount(changed) == 5 && CFGetRetainCount(box) == 4);
    CHECK(CFArrayGetValueAtIndex(changed, 0) == box && CFArrayGetValueAtIndex(changed, 4) == box);
    CFArrayRemoveValueAtIndex(changed, 0);
    CHECK(CFArrayGetCount(changed) == 4 && CFGetRetainCount(box) == 3);
    CHECK(CFEqual(CFArrayGetValueAtIndex(changed, 0), CFSTR("a")));
    CFArrayAppendArray(changed, array, CFRangeMake(1, 2));
    CHECK(CFArrayGetCount(changed) == 6 && CFGetRetainCount(box) == 4);
    CFArrayRemoveAllValues(changed);
    CHECK(CFArrayGetCount(changed) == 0 && CFGetRetainCount(box) == 2);
    for (int i = 0; i < 100; i++)
        CFArrayAppendValue(changed, box);
    CHECK(CFArrayGetCount(changed) == 100 && CFGetRetainCount(box) == 102);
    CFRelease(changed);
    CHECK(CFGetRetainCount(box) == 2);

    CFArrayRef copy = CFArrayCreateCopy(NULL, array);

    CHECK(CFEqual(copy, array));
    CFRelease(copy);
    CFRelease(array);
    CHECK(CFGetRetainCount(box) == 1);

    // NULL callbacks: plain pointers, compared as pointers and never retained.
    values[0] = (const void *)1;
    values[1] = NULL;
    values[2] = box;
    array = CFArrayCreate(NULL, values, 3, NULL);
    CHECK(CFGetRetainCount(box) == 1);
    CHECK(CFArrayGetValueAtIndex(array, 0) == (const void *)1);
    CHECK(CFArrayGetFirstIndexOfValue(array, all, NULL) == 1);
    CFRelease(array);
    CFRelease(box);
}

static void add_value(const void *key, const void *value, void *context)
{
    (void)key;
    *(int *)context += ((const struct box *)value)->value;
}

static void check_dictionaries(void)
{
    struct box *one = box_create(1), *two = box_create(2);
    const void *keys[] = {CFSTR("one"), CFSTR("two")}, *values[] = {one, two}, *found = NULL;
    CFDictionaryRef dictionary = CFDictionaryCreate(
        NULL, keys, values, 2, &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks);
    CFStringRef key = make("two"), missing = CFSTR("three");

    CHECK(CFGetTypeID(dictionary) == CFDictionaryGetTypeID());
    CHECK(CFDictionaryGetCount(dictionary) == 2 && CFGetRetainCount(one) == 2);
    CHECK(CFDictionaryGetValue(dictionary, key) == two);
    CHECK(CFDictionaryGetValue(dictionary, missing) == NULL);
    CHECK(CFDictionaryGetValueIfPresent(dictionary, key, &found) && found == two);
    CHECK(!CFDictionaryGetValueIfPresent(dictionary, missing, &found));
    CHECK(CFDictionaryGetValueIfPresent(dictionary, key, NULL));
    CHECK(CFDictionaryContainsKey(dictionary, key) &&
          !CFDictionaryContainsKey(dictionary, missing));
    CHECK(CFDictionaryContainsValue(dictionary, one) &&
          !CFDictionaryContainsValue(dictionary, key));

    const void *all_keys[2], *all_values[2];
    bool pairs = true;
    int sum = 0;

    CFDictionaryGetKeysAndValues(dictionary, all_keys, all_values);
    for (int i = 0; i < 2; i++)
        pairs = pairs && CFDictionaryGetValue(dictionary, all_keys[i]) == all_values[i];
    CHECK(pairs && !CFEqual(all_keys[0], all_keys[1]));
    CFDictionaryGetKeysAndValues(dictionary, NULL, NULL);
    CFDictionaryApplyFunction(dictionary, add_value, &sum);
    CHECK(sum == 3);

    CFMutableDictionaryRef changed = CFDictionaryCreateMutableCopy(NULL, 0, dictionary);

    CHECK(CFEqual(changed, dictionary) && CFHash(changed) == CFHash(dictionary));
    CFDictionaryAddValue(changed, key, one); // there already: nothing happens
    CHECK(CFDictionaryGetValue(changed, key) == two && CFEqual(changed, dictionary));
    CFDictionaryReplaceValue(changed, missing, one); // not there: nothing happens
    CHECK(CFDictionaryGetCount(changed) == 2);
    CFDictionaryReplaceValue(changed, key, one);
    CHECK(CFDictionaryGetValue(changed, key) == one && CFGetRetainCount(two) == 2);
    CHECK(!CFEqual(changed, dictionary));
    CFDictionarySetValue(changed, missing, two);
    CFDictionarySetValue(changed, key, two);
    CHECK(CFDictionaryGetCount(changed) == 3 && CFDictionaryGetValue(changed, key) == two);
    CFDictionaryRemoveValue(changed, CFSTR("one"));
    CFDictionaryRemoveValue(changed, CFSTR("one"));
    CHECK(CFDictionaryGetCount(changed) == 2 && CFGetRetainCount(one) == 2);
    CFDictionaryRemoveAllValues(changed);
    CHECK(CFDictionaryGetCount(changed) == 0 && CFGetRetainCount(two) == 2);
    CFRelease(changed);

    CFDictionaryRef copy = CFDictionaryCreateCopy(NULL, dictionary);

    CHECK(CFEqual(copy, dictionary));
    CFRelease(copy);
    CFRelease(dictionary);
    CFRelease(key);
    CHECK(CFGetRetainCount(one) == 1 && CFGetRetainCount(two) == 1);

    // NULL callbacks: pointers as keys, 0 included.
    changed = CFDictionaryCreateMutable(NULL, 0, NULL, NULL);
    CFDictionarySetValue(changed, NULL, one);
    for (uintptr_t i = 1; i < 200; i++)
        CFDictionarySetValue(changed, (const void *)i, (const void *)(i * i));
    CHECK(CFDictionaryGetCount(changed) == 200 && CFGetRetainCount(one) == 1);
    CHECK(CFDictionaryGetValue(changed, (const void *)9) == (const void *)81);
    CHECK(CFDictionaryGetValueIfPresent(changed, NULL, &found) && found == one);
    CFRelease(changed);
    CFRelease(one);
    CFRelease(two);
}

static void check_numbers(void)
{
#define ROUND_TRIP(type, name, value, is_same_kind)                                                \
    do {                                                                                           \
        type in = (value), back = 0;                                                               \
        CFNumberRef n = CFNumberCreate(NULL, name, &in);                                           \
        CHECK(CFGetTypeID(n) == CFNumberGetTypeID());                                              \
        CHECK(CFNumberGetValue(n, name, &back) && back == in);                                     \
        CHECK(CFNumberGetType(n) == (is_same_kind));                                               \
        CFRelease(n);                                                                              \
    } while (0)
    ROUND_TRIP(int8_t, kCFNumberSInt8Type, -128, kCFNumberSInt8Type);
    ROUND_TRIP(int16_t, kCFNumberSInt16Type, INT16_MIN, kCFNumberSInt16Type);
    ROUND_TRIP(int32_t, kCFNumberSInt32Type, INT32_MIN, kCFNumberSInt32Type);
    ROUND_TRIP(int64_t, kCFNumberSInt64Type, INT64_MIN, kCFNumberSInt64Type);
    ROUND_TRIP(float, kCFNumberFloat32Type, 0.1F, kCFNumberFloat32Type);
    ROUND_TRIP(double, kCFNumberFloat64Type, 0.1, kCFNumberFloat64Type);
    ROUND_TRIP(char, kCFNumberCharType, 100, kCFNumberSInt8Type);
    ROUND_TRIP(short, kCFNumberShortType, 1000, kCFNumberSInt16Type);
    ROUND_TRIP(int, kCFNumberIntType, INT_MAX, kCFNumberSInt32Type);
    ROUND_TRIP(long, kCFNumberLongType, LONG_MAX, kCFNumberSInt64Type);
    ROUND_TRIP(long long, kCFNumberLongLongType, LLONG_MAX, kCFNumberSInt64Type);
    ROUND_TRIP(float, kCFNumberFloatType, FLT_MAX, kCFNumberFloat32Type);
    ROUND_TRIP(double, kCFNumberDoubleType, DBL_MAX, kCFNumberFloat64Type);
    ROUND_TRIP(CFIndex, kCFNumberCFIndexType, -77, kCFNumberSInt64Type);
    ROUND_TRIP(long, kCFNumberNSIntegerType, 77, kCFNumberSInt64Type);
    ROUND_TRIP(CGFloat, kCFNumberCGFloatType, 1e300, kCFNumberFloat64Type);

    // Conversions: true when nothing is lost, false when something is.
    int64_t big = (1LL << 53) + 1, wide = 0, hundred = 100;
    double half = 2.5, whole = -3, huge = 1e300, real = 0;
    int32_t narrow = 0;
    int8_t tiny = 0;
    float single = 0;
    CFNumberRef n = CFNumberCreate(NULL, kCFNumberSInt64Type, &big);

    CHECK(!CFNumberGetValue(n, kCFNumberDoubleType, &real) && real == 0x1p53);
    CHECK(!CFNumberGetValue(n, kCFNumberSInt32Type, &narrow));
    CHECK(!CFNumberGetValue(n, kCFNumberFloat32Type, &single));
    CFRelease(n);
    n = CFNumberCreate(NULL, kCFNumberSInt64Type, &hundred);
    CHECK(CFNumberGetValue(n, kCFNumberSInt8Type, &tiny) && tiny == 100);
    CHECK(CFNumberGetValue(n, kCFNumberDoubleType, &real) && real == 100);
    CHECK(CFNumberGetValue(n, kCFNumberFloatType, &single) && single == 100);
    CFRelease(n);

    CFNumberRef halves = CFNumberCreate(NULL, kCFNumberDoubleType, &half);

    CHECK(!CFNumberGetValue(halves, kCFNumberIntType, &narrow) && narrow == 2);
    CHECK(CFNumberGetValue(halves, kCFNumberFloatType, &single) && single == 2.5F);
    CHECK(gives(CFStringCreateWithFormat(NULL, NULL, CFSTR("%@"), halves), "2.5"));
    CFRelease(halves);
    n = CFNumberCreate(NULL, kCFNumberDoubleType, &whole);
    CHECK(CFNumberGetValue(n, kCFNumberSInt64Type, &wide) && wide == -3);

    // Equal by value, whatever the type, and then with equal hashes.
    int32_t minus_three = -3;
    CFNumberRef integer = CFNumberCreate(NULL, kCFNumberIntType, &minus_three);

    CHECK(CFEqual(n, integer) && CFEqual(integer, n) && CFHash(n) == CFHash(integer));
    CHECK(gives(CFStringCreateWithFormat(NULL, NULL, CFSTR("%@"), integer), "-3"));
    CFRelease(integer);
    CFRelease(n);

    n = CFNumberCreate(NULL, kCFNumberDoubleType, &huge);
    CHECK(!CFNumberGetValue(n, kCFNumberSInt64Type, &wide));
    CHECK(!CFNumberGetValue(n, kCFNumberFloat32Type, &single) && isinf(single));
    CFRelease(n);

    // CFNumber.h: the infinities and NaN are well-defined objects.
    double infinite = INFINITY, minus = -INFINITY, nan_value = NAN;

    n = CFNumberCreate(NULL, kCFNumberDoubleType, &infinite);
    CHECK(n == kCFNumberPositiveInfinity);
    CFRelease(n);
    n = CFNumberCreate(NULL, kCFNumberDoubleType, &minus);
    CHECK(n == kCFNumberNegativeInfinity);
    CHECK(CFNumberGetValue(n, kCFNumberDoubleType, &real) && real < 0 && isinf(real));
    CFRelease(n);
    n = CFNumberCreate(NULL, kCFNumberDoubleType, &nan_value);
    CHECK(n == kCFNumberNaN && CFEqual(n, kCFNumberNaN));
    CFRelease(n);
}

static CFURLRef url_of(const char *path, bool is_directory)
{
    return CFURLCreateFromFileSystemRepresentation(NULL, (const UInt8 *)path, (CFIndex)strlen(path),
                                                   is_directory);
}

static void check_urls(void)
{
    UInt8 path[PATH_MAX];
    CFURLRef url = url_of("/tmp/a b#\303\251%.txt", false);

    // RFC 3986: the space, #, % and bytes outside ASCII are escaped.
    CHECK(CFGetTypeID(url) == CFURLGetTypeID());
    CHECK(holds(CFURLGetString(url), "file:///tmp/a%20b%23%C3%A9%25.txt"));
    CHECK(CFURLGetFileSystemRepresentation(url, true, path, sizeof path));
    CHECK(strcmp((char *)path, "/tmp/a b#\303\251%.txt") == 0);
    CHECK(!CFURLGetFileSystemRepresentation(url, true, path, 16));
    CHECK(CFURLGetFileSystemRepresentation(url, true, path, 17));

    CFStringRef text = make("/tmp/a b#\303\251%.txt");
    CFURLRef same = CFURLCreateWithFileSystemPath(NULL, text, kCFURLPOSIXPathStyle, false);

    CHECK(CFEqual(url, same) && CFHash(url) == CFHash(same));
    CFRelease(text);
    CFRelease(same);
    CFRelease(url);

    // A directory has a slash at the end of the string, not of the path.
    url = url_of("/usr/lib", true);
    CHECK(holds(CFURLGetString(url), "file:///usr/lib/"));
    CHECK(CFURLGetFileSystemRepresentation(url, false, path, sizeof path));
    CHECK(strcmp((char *)path, "/usr/lib") == 0);
    CFRelease(url);
    url = url_of("/", true);
    CHECK(holds(CFURLGetString(url), "file:///"));
    CHECK(CFURLGetFileSystemRepresentation(url, true, path, sizeof path));
    CHECK(strcmp((char *)path, "/") == 0);
    CFRelease(url);

    // A relative path is taken from the current directory.
    char expected[PATH_MAX + 8];

    url = url_of("x/y", false);
    CHECK(holds(CFURLGetString(url), "x/y"));
    CHECK(CFURLGetFileSystemRepresentation(url, false, path, sizeof path));
    CHECK(strcmp((char *)path, "x/y") == 0);
    CHECK(getcwd(expected, PATH_MAX) != NULL);
    if (strcmp(expected, "/") != 0)
        strcat(expected, "/");
    strcat(expected, "x/y");
    CHECK(CFURLGetFileSystemRepresentation(url, true, path, sizeof path));
    CHECK(strcmp((char *)path, expected) == 0);
    CFRelease(url);
    CHECK(url_of("", false) == NULL);
}

// Threads

enum { THREADS = 8, ROUNDS = 20000 };

struct shared {
    struct box *box;
    CFArrayRef array;
    atomic_int ready;
    atomic_int wrong;
};

static void *use_objects(void *argument)
{
    struct shared *shared = argument;

    // All at once, so that the calls meet.
    atomic_fetch_add(&shared->ready, 1);
    while (atomic_load(&shared->ready) < THREADS) {
    }
    for (int i = 0; i < ROUNDS; i++) {
        CFRetain(shared->box);
        if (i % 100 == 0) {
            CFArrayRef copy = CFArrayCreateCopy(NULL, shared->array);

            if (!CFEqual(copy, shared->array) || !holds(CFSTR("shared literal"), "shared literal"))
                atomic_fetch_add(&shared->wrong, 1);
            CFRelease(copy);
        }
        CFRelease(shared->box);
    }
    // Each thread owns one reference; whichever comes last finalizes the box.
    shared->box->rest[0] |= 0;
    CFRelease(shared->box);
    return NULL;
}

static void check_threads(void)
{
    struct shared shared = {.box = box_create(5)};
    const void *values[] = {CFSTR("v"), kCFNull};
    pthread_t threads[THREADS];
    bool started = true;

    shared.array = CFArrayCreate(NULL, values, 2, &kCFTypeArrayCallBacks);
    atomic_store(&finalizes, 0);
    for (int i = 0; i < THREADS - 1; i++)
        CFRetain(shared.box);
    for (int i = 0; i < THREADS; i++)
        started = started && pthread_create(&threads[i], NULL, use_objects, &shared) == 0;
    CHECK(started);
    for (int i = 0; i < THREADS; i++)
        pthread_join(threads[i], NULL);
    CHECK(atomic_load(&finalizes) == 1);
    CHECK(atomic_load(&shared.wrong) == 0);
    CHECK(CFGetRetainCount(shared.array) == 1);
    CFRelease(shared.array);
}

#ifndef REAL_COREFOUNDATION

// What the stand-in promises beyond the documentation

static void die_retain_null(void)
{
    CFRetain(NULL);
}

static void die_over_release(void)
{
    struct box *box = box_create(1);

    CFRelease(box);
    CFRelease(box);
}

static void die_use_freed(void)
{
    struct box *box = box_create(1);

    CFRelease(box);
    CFGetTypeID(box);
}

static void resurrect(CFTypeRef cf)
{
    CFRetain(cf);
}

static void die_retain_in_finalize(void)
{
    static const CFRuntimeClass zombie = {.className = "Zombie", .finalize = resurrect};

    CFRelease(_CFRuntimeCreateInstance(NULL, _CFRuntimeRegisterClass(&zombie), 0, NULL));
}

static void die_not_an_object(void)
{
    static const uint64_t words[4] = {1, 2, 3, 4};

    CFRetain(words);
}

static void die_wrong_type(void)
{
    CFDataGetLength((CFDataRef)(const void *)CFSTR("x"));
}
static void die_array_index(void)
{
    CFArrayGetValueAtIndex(CFArrayCreate(NULL, NULL, 0, NULL), 0);
}

static void die_immutable_data(void)
{
    CFDataSetLength((CFMutableDataRef)(uintptr_t)CFDataCreate(NULL, (const UInt8 *)"x", 1), 0);
}

static void die_immutable_string(void)
{
    CFStringAppend((CFMutableStringRef)(uintptr_t)CFSTR("x"), CFSTR("y"));
}

static void die_full_data(void)
{
    CFDataAppendBytes(CFDataCreateMutable(NULL, 2), (const UInt8 *)"abc", 3);
}

static void die_data_range(void)
{
    UInt8 out[4];

    CFDataGetBytes(CFDataCreate(NULL, (const UInt8 *)"abc", 3), CFRangeMake(2, 2), out);
}

static void die_class_version(void)
{
    static const CFRuntimeClass custom = {.version = _kCFRuntimeCustomRefCount, .className = "C"};

    _CFRuntimeRegisterClass(&custom);
}

static void die_format(void)
{
    CFStringRef format = CFSTR("%S");

    CFStringCreateWithFormat(NULL, NULL, format, "x");
}

// Runs the function in a child, which must die and say one of the two texts.
static bool dies(void (*function)(void), const char *says, const char *or_says)
{
    char text[65536];
    size_t length = 0;
    ssize_t count;
    int pipes[2], status = 0;

    fflush(stdout);
    if (pipe(pipes) != 0)
        return false;

    pid_t child = fork();

    if (child == 0) {
        dup2(pipes[1], STDERR_FILENO);
        close(pipes[0]);
        close(pipes[1]);
        function();
        _exit(0);
    }
    close(pipes[1]);
    while (length < sizeof text - 1 &&
           (count = read(pipes[0], text + length, sizeof text - 1 - length)) > 0)
        length += (size_t)count;
    close(pipes[0]);
    text[length] = '\0';
    if (child < 0 || waitpid(child, &status, 0) != child)
        return false;
    return !(WIFEXITED(status) && WEXITSTATUS(status) == 0) &&
           (strstr(text, says) != NULL || strstr(text, or_says) != NULL);
}

#if defined(__SANITIZE_ADDRESS__)
#define HAS_ASAN 1
#elif defined(__has_feature)
#if __has_feature(address_sanitizer)
#define HAS_ASAN 1
#endif
#endif

#ifdef HAS_ASAN
static volatile UInt8 sink;

static void die_past_instance(void)
{
    struct box *box = (struct box *)(uintptr_t)_CFRuntimeCreateInstance(NULL, box_type, 4, NULL);

    ((volatile unsigned char *)box)[sizeof(CFRuntimeBase) + 4] = 1;
}

static void die_past_data(void)
{
    sink = CFDataGetBytePtr(CFDataCreate(NULL, (const UInt8 *)"abc", 3))[3];
}

static void die_past_mutable_data(void)
{
    CFMutableDataRef data = CFDataCreateMutable(NULL, 0);

    CFDataAppendBytes(data, (const UInt8 *)"abc", 3);
    sink = CFDataGetBytePtr(data)[3];
}
#endif

static void check_standin(void)
{
    // A freed object: the address sanitizer speaks first when it is there.
    const char *freed = "heap-use-after-free";

    CHECK(dies(die_retain_null, "CFRetain: called with NULL", "\1"));
    CHECK(dies(die_over_release, "CFRelease: object", freed));
    CHECK(dies(die_use_freed, "already freed", freed));
    CHECK(dies(die_retain_in_finalize, "is being finalized", "\1"));
    CHECK(dies(die_not_an_object, "is not an object", "\1"));
    CHECK(dies(die_wrong_type, "is a CFString, not a CFData", "\1"));
    CHECK(dies(die_array_index, "index 0 in an array of 0", "\1"));
    CHECK(dies(die_immutable_data, "is immutable", "\1"));
    CHECK(dies(die_immutable_string, "is immutable", "\1"));
    CHECK(dies(die_full_data, "3 bytes in data that holds at most 2", "\1"));
    CHECK(dies(die_data_range, "range {2, 2} in data of 3 bytes", "\1"));
    CHECK(dies(die_class_version, "only 0 is supported", "\1"));
    CHECK(dies(die_format, "is not supported", "\1"));
#ifdef HAS_ASAN
    CHECK(dies(die_past_instance, "heap-buffer-overflow", "\1"));
    CHECK(dies(die_past_data, "heap-buffer-overflow", "\1"));
    CHECK(dies(die_past_mutable_data, "use-after-poison", "\1"));
#endif

    // The counts see a leak and its end.
    long before = cf_live_objects(CFDataGetTypeID()), total = cf_live_objects_total();
    CFDataRef data = CFDataCreate(NULL, NULL, 0);

    CFRetain(data);
    CHECK(cf_live_objects(CFDataGetTypeID()) == before + 1);
    CHECK(cf_live_objects_total() == total + 1);
    CFRelease(data);
    CHECK(cf_live_objects(CFDataGetTypeID()) == before + 1);
    CFRelease(data);
    CHECK(cf_live_objects(CFDataGetTypeID()) == before);

    // Chosen details: see the headers of the source files.
    int32_t over = 200;
    int8_t tiny = 0;
    CFNumberRef n = CFNumberCreate(NULL, kCFNumberIntType, &over);

    CHECK(!CFNumberGetValue(n, kCFNumberSInt8Type, &tiny) && tiny == -56);
    CFRelease(n);
    CHECK(gives(CFStringCreateWithFormat(NULL, NULL, CFSTR("%@ %@"), kCFBooleanTrue, kCFNull),
                "true null"));
    CHECK(strcmp(CFStringGetCStringPtr(CFSTR("abc"), kCFStringEncodingUTF8), "abc") == 0);
}
#endif

int main(void)
{
    check_runtime();
    check_constants();
    check_strings();
    check_formats();
    check_data();
    check_arrays();
    check_dictionaries();
    check_numbers();
    check_urls();
    check_threads();
#ifndef REAL_COREFOUNDATION
    check_standin();
    // Everything above was released.
    if (cf_live_objects_total() != 0)
        cf_print_live_objects(stdout);
    CHECK(cf_live_objects_total() == 0);
    printf("corefoundation_standin: %d checks, %d failed\n", checks, failures);
#else
    printf("real CoreFoundation: %d checks, %d failed\n", checks, failures);
#endif
    return failures == 0 ? 0 : 1;
}
