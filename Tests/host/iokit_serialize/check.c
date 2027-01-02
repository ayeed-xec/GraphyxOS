// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// IOCFSerialize and IOCFUnserialize as patched: what one writes the other reads,
// the bytes of the binary form, and input that is cut short, nested without end
// or contains itself. Each input is a block of its own size, so that one byte read
// too many stops the test.
#include <CoreFoundation/CoreFoundation.h>
#include <IOKit/IOCFSerialize.h>
#include <IOKit/IOCFUnserialize.h>
#include <System/libkern/OSSerializeBinary.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define END kOSSerializeEndCollecton
#define SIGNATURE 0x000000d3u

static int failures;
#define CHECK(ok)                                                                                  \
    ((ok) ? (void)0 : (void)(failures++, fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #ok)))

static CFTypeRef read_bytes(const void *from, size_t size)
{
    char *copy = malloc(size ? size : 1);
    CFStringRef error = NULL;
    if (!copy)
        abort();
    memcpy(copy, from, size);
    CFTypeRef o = IOCFUnserializeWithSize(copy, size, kCFAllocatorDefault, 0, &error);
    if (o)
        CHECK(!error);
    if (error)
        CFRelease(error);
    free(copy);
    return o;
}

static CFTypeRef read_words(const uint32_t *words, size_t count)
{
    return read_bytes(words, count * sizeof(*words));
}
#define READ(...)                                                                                  \
    read_words((const uint32_t[]){SIGNATURE, __VA_ARGS__},                                         \
               1 + sizeof((const uint32_t[]){__VA_ARGS__}) / 4)
static CFTypeRef read_text(const char *text)
{
    return read_bytes(text, strlen(text) + 1);
}
static CFTypeRef read_cut_text(const char *text)
{
    return read_bytes(text, strlen(text));
}

static void refused(CFTypeRef o, int line)
{
    if (!o)
        return;
    fprintf(stderr, "line %d: was read\n", line);
    failures++;
    CFRelease(o);
}
#define REFUSED(read) refused((read), __LINE__)

static CFStringRef string(const char *text)
{
    return CFStringCreateWithCString(NULL, text, kCFStringEncodingUTF8);
}

static void put(CFMutableDictionaryRef d, const char *key, CFTypeRef value)
{
    CFStringRef k = string(key);
    CFDictionarySetValue(d, k, value);
    CFRelease(k);
    CFRelease(value);
}

static CFNumberRef number(CFNumberType type, const void *value)
{
    return CFNumberCreate(NULL, type, value);
}

// One of everything. The XML form has no real numbers.
static CFMutableDictionaryRef sample(bool reals)
{
    CFMutableDictionaryRef d = CFDictionaryCreateMutable(NULL, 0, &kCFTypeDictionaryKeyCallBacks,
                                                         &kCFTypeDictionaryValueCallBacks);
    CFMutableArrayRef a = CFArrayCreateMutable(NULL, 0, &kCFTypeArrayCallBacks);
    CFMutableSetRef s = CFSetCreateMutable(NULL, 0, &kCFTypeSetCallBacks);
    static const int8_t small = -3;
    static const int16_t middle = -300;
    static const int32_t word = INT32_MIN;
    static const int64_t large = INT64_MIN;
    static const float single = -1.5f;
    static const double twice = 0.1;
    static const struct {
        const char *key;
        CFNumberType type;
        const void *value;
    } numbers[] = {
        {"n8", kCFNumberSInt8Type, &small},       {"n16", kCFNumberSInt16Type, &middle},
        {"n32", kCFNumberSInt32Type, &word},      {"n64", kCFNumberSInt64Type, &large},
        {"float", kCFNumberFloat32Type, &single}, {"double", kCFNumberFloat64Type, &twice},
    };
    for (size_t i = 0; i < (reals ? 6 : 4); i++)
        put(d, numbers[i].key, number(numbers[i].type, numbers[i].value));
    put(d, "yes", kCFBooleanTrue);
    put(d, "no", kCFBooleanFalse);
    put(d, "", string(""));
    put(d, "a<b>&\xc3\xa9", string("x<y>&\xe2\x82\xac"));
    for (CFIndex i = 0; i < 6; i++) {
        char key[] = {'d', (char)('0' + i), 0};
        put(d, key, CFDataCreate(NULL, (const UInt8 *)"\0\xff\x80zz", i));
    }
    CFStringRef member = string("member");
    CFArrayAppendValue(a, member);
    CFArrayAppendValue(a, member);
    CFSetAddValue(s, member);
    CFSetAddValue(s, kCFBooleanTrue);
    CFSetAddValue(s, a);
    CFRelease(member);
    CFRetain(a);
    put(d, "array", a);
    put(d, "again", a);
    put(d, "set", s);
    put(d, "empty array", CFArrayCreateMutable(NULL, 0, &kCFTypeArrayCallBacks));
    put(d, "empty dictionary",
        CFDictionaryCreateMutable(NULL, 0, &kCFTypeDictionaryKeyCallBacks,
                                  &kCFTypeDictionaryValueCallBacks));
    put(d, "last", CFSetCreateMutable(NULL, 0, &kCFTypeSetCallBacks));
    return d;
}

static void both_ways(void)
{
    for (CFOptionFlags form = 0; form < 2; form++) {
        CFDictionaryRef d = sample(form);
        CFDataRef data = IOCFSerialize(d, form);
        CHECK(data);
        size_t size = (size_t)CFDataGetLength(data);
        const char *bytes = (const char *)CFDataGetBytePtr(data);
        CFTypeRef o = read_bytes(bytes, size);
        CHECK(o && CFEqual(o, d));
        if (o)
            CFRelease(o);
        // no part of it is the whole, except XML without the zero
        for (size_t cut = 0; cut < size; cut++) {
            o = read_bytes(bytes, cut);
            CHECK(!o || (form == 0 && cut == size - 1 && CFEqual(o, d)));
            if (o)
                CFRelease(o);
        }
        CFRelease(data);
        CFRelease(d);
    }
}

static void written(CFTypeRef o, const uint32_t *words, size_t count, int line)
{
    CFDataRef data = IOCFSerialize(o, kIOCFSerializeToBinary);
    if (!data || (size_t)CFDataGetLength(data) != count * 4 ||
        memcmp(CFDataGetBytePtr(data), words, count * 4)) {
        fprintf(stderr, "line %d: other bytes\n", line);
        failures++;
    }
    if (data)
        CFRelease(data);
    CFRelease(o);
}
#define WRITTEN(o, ...)                                                                            \
    written((o), (const uint32_t[]){SIGNATURE, __VA_ARGS__},                                       \
            1 + sizeof((const uint32_t[]){__VA_ARGS__}) / 4, __LINE__)

static void layout(void)
{
    WRITTEN(kCFBooleanTrue, END | kOSSerializeBoolean | 1);
    WRITTEN(number(kCFNumberSInt16Type, &(int16_t){-2}), END | kOSSerializeNumber | 16, 0xfffffffe,
            0xffffffff);
    WRITTEN(number(kCFNumberFloat64Type, &(double){1.0}), END | kOSSerializeNumber | 63, 0,
            0x3ff00000);
    WRITTEN(string("abcde"), END | kOSSerializeString | 5, 0x64636261, 0x65);
    WRITTEN(CFDataCreate(NULL, (const UInt8 *)"abcd", 4), END | kOSSerializeData | 4, 0x64636261);
    CFMutableDictionaryRef d = CFDictionaryCreateMutable(NULL, 0, &kCFTypeDictionaryKeyCallBacks,
                                                         &kCFTypeDictionaryValueCallBacks);
    CFMutableArrayRef a = CFArrayCreateMutable(NULL, 0, &kCFTypeArrayCallBacks);
    CFArrayAppendValue(a, kCFBooleanFalse);
    CFRetain(a);
    put(d, "abc", a);
    put(d, "abcd", a);
    WRITTEN(d, END | kOSSerializeDictionary | 2, kOSSerializeSymbol | 4, 0x636261,
            kOSSerializeArray | 1, END | kOSSerializeBoolean, kOSSerializeSymbol | 5, 0x64636261, 0,
            END | kOSSerializeObject | 2);
    // a set has its own count
    CFMutableSetRef s = CFSetCreateMutable(NULL, 0, &kCFTypeSetCallBacks);
    CFSetAddValue(s, kCFBooleanTrue);
    CFSetAddValue(s, kCFBooleanFalse);
    WRITTEN(s, END | kOSSerializeSet | 2, kOSSerializeBoolean | 1, END | kOSSerializeBoolean);
}

static CFTypeRef nested_words(uint32_t levels, bool last)
{
    uint32_t *words = malloc((levels + 3) * 4 * 2);
    size_t n = 0;
    if (!words)
        abort();
    words[n++] = SIGNATURE;
    // either each array is the last member of the one around it, or a value follows it
    for (uint32_t i = 0; i < levels; i++)
        words[n++] = (i == 0 || last ? END : 0) | kOSSerializeArray | (last ? 1 : 2);
    words[n++] = END | kOSSerializeBoolean;
    for (uint32_t i = 1; i < levels && !last; i++)
        words[n++] = END | kOSSerializeBoolean;
    CFTypeRef o = read_words(words, n);
    free(words);
    return o;
}

static CFTypeRef nested_text(size_t levels)
{
    char *text = calloc(levels, 15);
    char *at = text;
    if (!text)
        abort();
    for (size_t i = 0; i < levels; i++, at += 7)
        memcpy(at, "<array>", 7);
    for (size_t i = 0; i < levels; i++, at += 8)
        memcpy(at, "</array>", 8);
    CFTypeRef o = read_bytes(text, levels * 15);
    free(text);
    return o;
}

static void nesting(void)
{
    CFTypeRef o[] = {nested_words(256, false), nested_words(256, true), nested_text(256)};
    for (size_t i = 0; i < 3; i++) {
        CFIndex levels = 0;
        CHECK(o[i]);
        for (CFTypeRef a = o[i]; a && CFGetTypeID(a) == CFArrayGetTypeID(); levels++)
            a = CFArrayGetCount(a) ? CFArrayGetValueAtIndex(a, 0) : NULL;
        CHECK(levels == 256);
        if (o[i])
            CFRelease(o[i]);
    }
    REFUSED(nested_words(257, false));
    REFUSED(nested_words(257, true));
    REFUSED(nested_text(257));
    // one after the other is not one in the other
    char *text = calloc(1000, 15);
    if (!text)
        abort();
    strcpy(text, "<array>");
    for (int i = 0; i < 900; i++)
        strcpy(text + 7 + i * 15, "<array></array>");
    strcpy(text + 7 + 900 * 15, "</array>");
    CFTypeRef many = read_text(text);
    CHECK(many && CFArrayGetCount(many) == 900);
    if (many)
        CFRelease(many);
    free(text);
}

static void binary(void)
{
    const uint32_t array = kOSSerializeArray, set = kOSSerializeSet,
                   dictionary = kOSSerializeDictionary;
    const uint32_t object = kOSSerializeObject, yes = kOSSerializeBoolean | 1,
                   key = kOSSerializeSymbol | 2, a = 0x61;
    CFTypeRef o;

    // in itself: directly, one level down, and as the last member of a last member
    REFUSED(READ(END | array | 1, END | object | 0));
    REFUSED(READ(END | set | 1, END | object | 0));
    REFUSED(READ(END | array | 2, array | 1, END | object | 0, END | yes));
    REFUSED(READ(END | array | 1, END | array | 1, END | object | 0));
    REFUSED(READ(END | array | 1, END | dictionary | 1, key, a, END | object | 0));
    REFUSED(READ(END | dictionary | 1, key, a, END | array | 1, END | object | 0));
    // beside itself is fine, and so is what was complete before
    o = READ(END | array | 2, array | 1, END | yes, END | object | 1);
    CHECK(o && CFArrayGetCount(o) == 2 &&
          CFArrayGetValueAtIndex(o, 0) == CFArrayGetValueAtIndex(o, 1));
    if (o)
        CFRelease(o);
    // A dictionary that names itself: as in the kernel, without that entry.
    o = READ(END | dictionary | 2, key, a, object | 0, key, 0x62, END | yes);
    CHECK(o && CFDictionaryGetCount(o) == 1);
    if (o)
        CFRelease(o);
    // the outermost collection without the mark of a last member, as the kernel reads it
    o = READ(array | 1, END | yes);
    CHECK(o && CFArrayGetCount(o) == 1);
    if (o)
        CFRelease(o);

    REFUSED(READ(END | object | 0));
    REFUSED(READ(END | array | 1, END | object | 2));
    REFUSED(READ(END | dictionary | 1, yes, END | yes));
    REFUSED(READ(END | kOSSerializeNumber | 64, 1));
    REFUSED(READ(END | kOSSerializeString | 5, a));
    REFUSED(READ(END | kOSSerializeString | 0xffffff, a));
    REFUSED(READ(END | kOSSerializeData | 0xfffffd, a));
    REFUSED(READ(END | kOSSerializeSymbol | 0));
    REFUSED(READ(END | kOSSerializeSymbol | 4, 0x61616161));
    REFUSED(READ(END | 0x05000000));
    REFUSED(READ(END | kOSSerializeArray | 0xffffff));
    REFUSED(read_bytes("\xd3\0\0", 3));

    // a collection asks for no more room than the input can fill
    cf_largest_capacity = 0;
    o = READ(END | array | 0xffffff, END | yes);
    CHECK(o && cf_largest_capacity <= 1);
    if (o)
        CFRelease(o);

    // a string that is not UTF-8 is read as MacRoman
    o = READ(END | kOSSerializeString | 1, 0xff);
    CHECK(o && CFStringGetLength(o) == 1);
    if (o)
        CFRelease(o);

    // the indexed form: references name a word, and a collection has one word more
    const uint32_t indexed[] = {kOSSerializeIndexedBinarySignature, END | array | 2, 0, yes,
                                END | object | 3};
    o = read_words(indexed, 5);
    CHECK(o && CFArrayGetCount(o) == 2);
    if (o)
        CFRelease(o);
    for (size_t i = 0; i < 5; i++)
        REFUSED(read_words(indexed, i));
    const uint32_t itself[] = {kOSSerializeIndexedBinarySignature, END | array | 1, 0,
                               END | object | 1};
    REFUSED(read_words(itself, 4));
    const uint32_t nothing[] = {kOSSerializeIndexedBinarySignature, END | array | 1, 0,
                                END | object | 2};
    REFUSED(read_words(nothing, 4));
}

static void same_number(const char *text, int64_t value)
{
    CFTypeRef o = read_text(text);
    CFNumberRef n = number(kCFNumberSInt64Type, &value);
    if (!o || !CFEqual(o, n)) {
        fprintf(stderr, "%s: another number\n", text);
        failures++;
    }
    if (o)
        CFRelease(o);
    CFRelease(n);
}

static void xml(void)
{
    static const char *const cut[] = {
        "<string",
        "<string a",
        "<string a=",
        "<string a=\"",
        "<string a=\"bcd",
        "<?xml",
        "<?xml ?",
        "<?xml ??",
        "<!",
        "<!-",
        "<!--",
        "<!-- -",
        "<!-- --",
        "<!DOCTYPE x",
        "<data>AAA",
        "<data>AAAA",
        "<key>a",
        "<string>&",
        "<string>&l",
        "<string>&am",
        "<string>x</string",
        "<integer>12",
        "<integer>0x",
        "<integer>-",
        "<dict><key>a</key>",
        "<array>",
    };
    for (size_t i = 0; i < sizeof(cut) / sizeof(*cut); i++) {
        REFUSED(read_text(cut[i]));
        REFUSED(read_cut_text(cut[i]));
    }
    static const char *const wrong[] = {
        "<dict>",
        "</dict>",
        "<array></dict>",
        "<dict><string>a</string></dict>",
        "<string>&quot;</string>",
        "<array IDREF=\"0\"/>",
        "<array ID=\"1\"><array IDREF=\"1\"/></array>",
        "<unknown/>",
        "<true>",
    };
    for (size_t i = 0; i < sizeof(wrong) / sizeof(*wrong); i++)
        REFUSED(read_text(wrong[i]));

    same_number("<integer>-12</integer>", -12);
    same_number("<integer size=\"32\">0xffffffffffffffff</integer>", -1);
    same_number("<integer>-9223372036854775808</integer>", INT64_MIN);
    same_number("<integer>0x8000000000000000</integer>", INT64_MIN);
    same_number("<?xml version=\"1.0\"?><!DOCTYPE plist><!-- a - b --><plist version=\"1.0\"> "
                "<integer>7</integer></plist>",
                7);

    CFTypeRef o = read_text("<array><string ID=\"5\">a</string><string IDREF=\"5\"/></array>");
    CHECK(o && CFArrayGetCount(o) == 2 &&
          CFArrayGetValueAtIndex(o, 0) == CFArrayGetValueAtIndex(o, 1));
    if (o)
        CFRelease(o);

    // long data, over several sizes of the buffer
    for (size_t size = 4090; size < 20000; size += 1013) {
        UInt8 *bytes = malloc(size);
        if (!bytes)
            abort();
        for (size_t i = 0; i < size; i++)
            bytes[i] = (UInt8)(i * 7);
        CFDataRef d = CFDataCreate(NULL, bytes, (CFIndex)size), text = IOCFSerialize(d, 0);
        o = read_bytes(CFDataGetBytePtr(text), (size_t)CFDataGetLength(text));
        CHECK(o && CFEqual(o, d));
        if (o)
            CFRelease(o);
        CFRelease(text);
        CFRelease(d);
        free(bytes);
    }
}

// 24 bits of a word are the length
static void lengths(void)
{
    UInt8 *bytes = calloc(1, 0x1000000);
    if (!bytes)
        abort();
    for (CFIndex size = 0xffffff; size <= 0x1000000; size++) {
        CFDataRef d = CFDataCreate(NULL, bytes, size),
                  data = IOCFSerialize(d, kIOCFSerializeToBinary);
        CHECK((data != NULL) == (size == 0xffffff));
        if (data)
            CFRelease(data);
        CFRelease(d);
    }
    free(bytes);
}

// The sample in each form, for the fuzzer to start from.
static bool seeds(const char *folder)
{
    static const struct {
        const char *name;
        CFOptionFlags form;
        bool reals;
    } files[] = {{"binary", kIOCFSerializeToBinary, true}, {"xml", 0, false}};
    for (size_t i = 0; i < sizeof(files) / sizeof(*files); i++) {
        char path[4096];
        CFMutableDictionaryRef from = sample(files[i].reals);
        CFDataRef data = IOCFSerialize(from, files[i].form);
        snprintf(path, sizeof(path), "%s/%s", folder, files[i].name);
        FILE *file = fopen(path, "wb");
        if (!data || !file)
            return false;
        bool ok = fwrite(CFDataGetBytePtr(data), (size_t)CFDataGetLength(data), 1, file) == 1;
        ok = fclose(file) == 0 && ok;
        CFRelease(data);
        CFRelease(from);
        if (!ok)
            return false;
    }
    return true;
}

int main(int argc, char **argv)
{
    if (argc == 2)
        return seeds(argv[1]) ? 0 : 1;
    both_ways();
    layout();
    nesting();
    binary();
    xml();
    lengths();
    CHECK(cf_alive == 0);
    if (failures)
        return 1;
    puts("reader and writer: all right");
    return 0;
}
