// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// Shared by the CoreText probes: how a CoreFoundation value, a font and a font descriptor
// are written on a check line, and the temporary files a probe registers fonts from.
//
// A line is "<check> key=value ...". A string is written in double quotes, a number that
// holds a float with %.17g, any other number as an integer, a dictionary as {key=value,...}
// with its keys sorted, an array as [value,...], and a value of any other type as
// type(<what CFCopyTypeIDDescription says>). For Apple's fonts the probes write names,
// traits and which font a call chose, and nothing of the font's tables.
//
// A probe is one short process: it does not release the objects it creates.

#ifndef CORETEXT_DESCRIBE_H
#define CORETEXT_DESCRIBE_H

#include <CoreFoundation/CoreFoundation.h>
#include <CoreGraphics/CoreGraphics.h>
#include <CoreText/CoreText.h>
#include <limits.h>
#include <stdbool.h>
#include <sys/stat.h>

#include "../probe.h"

static inline void put_value(CFTypeRef value, int depth);

// text_of copies a string out as UTF-8. The caller frees it.
static inline char *text_of(CFStringRef string)
{
    CFIndex const size =
        CFStringGetMaximumSizeForEncoding(CFStringGetLength(string), kCFStringEncodingUTF8) + 1;
    char *const text = malloc((size_t)size);

    must(text != NULL, "malloc");
    if (!CFStringGetCString(string, text, size, kCFStringEncodingUTF8))
        snprintf(text, (size_t)size, "?");
    return text;
}

static inline void put_quoted(const char *text)
{
    putchar('"');
    for (const char *p = text; *p; p++) {
        if (*p == '\n')
            fputs("\\n", stdout);
        else if (*p == '\r')
            fputs("\\r", stdout);
        else if (*p == '"' || *p == '\\')
            printf("\\%c", *p);
        else
            putchar(*p);
    }
    putchar('"');
}

static inline void put_text(CFStringRef string)
{
    if (string == NULL) {
        fputs("null", stdout);
        return;
    }
    char *const text = text_of(string);

    put_quoted(text);
    free(text);
}

// A font under /System or /Library is Apple's and the same on every Mac, so its path is
// written whole. Any other path holds a user or temporary directory name, and only the
// file's name is written.
static inline void put_url(CFURLRef url)
{
    CFStringRef const path = CFURLCopyFileSystemPath(url, kCFURLPOSIXPathStyle);

    if (path != NULL &&
        (CFStringHasPrefix(path, CFSTR("/System/")) || CFStringHasPrefix(path, CFSTR("/Library/"))))
        put_text(path);
    else {
        fputs("file:", stdout);
        put_text(CFURLCopyLastPathComponent(url));
    }
}

static inline void put_type(CFTypeRef value)
{
    char *const text = text_of(CFCopyTypeIDDescription(CFGetTypeID(value)));

    printf("type(%s)", text);
    free(text);
}

// label_of is the text a dictionary key is sorted and written by.
static inline char *label_of(CFTypeRef key)
{
    if (CFGetTypeID(key) == CFStringGetTypeID())
        return text_of(key);
    if (CFGetTypeID(key) == CFNumberGetTypeID()) {
        long long number = 0;
        char *const text = malloc(32);

        must(text != NULL, "malloc");
        CFNumberGetValue(key, kCFNumberLongLongType, &number);
        snprintf(text, 32, "%lld", number);
        return text;
    }
    return text_of(CFCopyTypeIDDescription(CFGetTypeID(key)));
}

struct described_pair {
    char *label;
    CFTypeRef value;
};

static inline int by_label(const void *one, const void *two)
{
    return strcmp(((const struct described_pair *)one)->label,
                  ((const struct described_pair *)two)->label);
}

// sorted_pairs is a dictionary's entries in the order of their keys. The caller frees
// each label and the array.
static inline struct described_pair *sorted_pairs(CFDictionaryRef dictionary)
{
    size_t const count = (size_t)CFDictionaryGetCount(dictionary);
    const void **const keys = calloc(count + 1, sizeof(*keys));
    const void **const values = calloc(count + 1, sizeof(*values));
    struct described_pair *const pairs = calloc(count + 1, sizeof(*pairs));

    must(keys != NULL && values != NULL && pairs != NULL, "calloc");
    CFDictionaryGetKeysAndValues(dictionary, keys, values);
    for (size_t i = 0; i < count; i++) {
        pairs[i].label = label_of(keys[i]);
        pairs[i].value = values[i];
    }
    qsort(pairs, count, sizeof(*pairs), by_label);
    free(values);
    free(keys);
    return pairs;
}

// put_pairs writes a dictionary's entries as key=value with the given separator between
// them.
static inline void put_pairs(CFDictionaryRef dictionary, char separator, int depth)
{
    struct described_pair *const pairs = sorted_pairs(dictionary);

    for (CFIndex i = 0; i < CFDictionaryGetCount(dictionary); i++) {
        if (i > 0)
            putchar(separator);
        printf("%s=", pairs[i].label);
        put_value(pairs[i].value, depth);
        free(pairs[i].label);
    }
    free(pairs);
}

// put_keys writes only a dictionary's keys, as [key,...], or null for no dictionary.
static inline void put_keys(CFDictionaryRef dictionary)
{
    if (dictionary == NULL) {
        fputs("null", stdout);
        return;
    }
    struct described_pair *const pairs = sorted_pairs(dictionary);

    putchar('[');
    for (CFIndex i = 0; i < CFDictionaryGetCount(dictionary); i++) {
        printf("%s%s", i > 0 ? "," : "", pairs[i].label);
        free(pairs[i].label);
    }
    putchar(']');
    free(pairs);
}

// name_of is a descriptor's PostScript name, or its family name as "family:<name>" when
// it has no PostScript name, or "?" when it has neither. The caller frees it.
static inline char *name_of(CTFontDescriptorRef descriptor)
{
    CFStringRef const name = CTFontDescriptorCopyAttribute(descriptor, kCTFontNameAttribute);
    CFStringRef const family =
        CTFontDescriptorCopyAttribute(descriptor, kCTFontFamilyNameAttribute);

    if (name != NULL)
        return text_of(name);
    if (family != NULL) {
        char *const text = text_of(family);
        size_t const size = strlen(text) + sizeof("family:");
        char *const label = malloc(size);

        must(label != NULL, "malloc");
        snprintf(label, size, "family:%s", text);
        free(text);
        return label;
    }
    return strdup("?");
}

// put_value writes one value. depth is how many levels of dictionary and array are still
// written out; below that only the kind and the count are.
static inline void put_value(CFTypeRef value, int depth)
{
    if (value == NULL) {
        fputs("null", stdout);
        return;
    }
    CFTypeID const type = CFGetTypeID(value);

    if (type == CFStringGetTypeID())
        put_text(value);
    else if (type == CFBooleanGetTypeID())
        fputs(CFBooleanGetValue(value) ? "true" : "false", stdout);
    else if (type == CFNumberGetTypeID() && CFNumberIsFloatType(value)) {
        double number = 0;

        CFNumberGetValue(value, kCFNumberDoubleType, &number);
        printf("%.17g", number);
    }
    else if (type == CFNumberGetTypeID()) {
        long long number = 0;

        CFNumberGetValue(value, kCFNumberLongLongType, &number);
        printf("%lld", number);
    }
    else if (type == CFURLGetTypeID())
        put_url(value);
    else if (type == CFDataGetTypeID())
        printf("data(%ld)", (long)CFDataGetLength(value));
    else if (type == CTFontDescriptorGetTypeID()) {
        char *const name = name_of(value);

        printf("descriptor(%s)", name);
        free(name);
    }
    else if (type == CFDictionaryGetTypeID() && depth > 0) {
        putchar('{');
        put_pairs(value, ',', depth - 1);
        putchar('}');
    }
    else if (type == CFDictionaryGetTypeID())
        printf("dictionary(%ld)", (long)CFDictionaryGetCount(value));
    else if (type == CFArrayGetTypeID() && depth > 0) {
        putchar('[');
        for (CFIndex i = 0; i < CFArrayGetCount(value); i++) {
            if (i > 0)
                putchar(',');
            put_value(CFArrayGetValueAtIndex(value, i), depth - 1);
        }
        putchar(']');
    }
    else if (type == CFArrayGetTypeID())
        printf("array(%ld)", (long)CFArrayGetCount(value));
    else
        put_type(value);
}

// The parts of a line. line_begin writes the check name, each put_ function writes one
// " key=value", and line_end closes the line.
static inline void line_begin(const char *check)
{
    fputs(check, stdout);
}

static inline void line_end(void)
{
    putchar('\n');
    fflush(stdout);
}

static inline void put_word(const char *key, const char *word)
{
    printf(" %s=%s", key, word);
}

static inline void put_long(const char *key, long number)
{
    printf(" %s=%ld", key, number);
}

static inline void put_double(const char *key, double number)
{
    printf(" %s=%.17g", key, number);
}

static inline void put_string(const char *key, CFStringRef string)
{
    printf(" %s=", key);
    put_text(string);
}

static inline void put_keyed(const char *key, CFTypeRef value)
{
    printf(" %s=", key);
    put_value(value, 2);
}

// put_font writes which font a call gave: its names, its size and its symbolic traits.
static inline void put_font(CTFontRef font)
{
    if (font == NULL) {
        put_word("font", "null");
        return;
    }
    put_string("ps", CTFontCopyPostScriptName(font));
    put_string("family", CTFontCopyFamilyName(font));
    put_string("style", CTFontCopyName(font, kCTFontStyleNameKey));
    put_string("full", CTFontCopyFullName(font));
    put_double("size", CTFontGetSize(font));
    printf(" traits=0x%08x", (unsigned)CTFontGetSymbolicTraits(font));
}

// put_descriptor writes which font a descriptor names: its names and its traits.
static inline void put_descriptor(CTFontDescriptorRef descriptor)
{
    if (descriptor == NULL) {
        put_word("descriptor", "null");
        return;
    }
    put_keyed("ps", CTFontDescriptorCopyAttribute(descriptor, kCTFontNameAttribute));
    put_keyed("family", CTFontDescriptorCopyAttribute(descriptor, kCTFontFamilyNameAttribute));
    put_keyed("style", CTFontDescriptorCopyAttribute(descriptor, kCTFontStyleNameAttribute));
    put_keyed("traits", CTFontDescriptorCopyAttribute(descriptor, kCTFontTraitsAttribute));
}

// put_names writes how many descriptors an array holds and the names of the first `limit`
// of them, in the array's order.
static inline void put_names(CFArrayRef descriptors, CFIndex limit)
{
    if (descriptors == NULL) {
        put_word("count", "null");
        return;
    }
    CFIndex const count = CFArrayGetCount(descriptors);

    put_long("count", (long)count);
    fputs(" names=", stdout);
    for (CFIndex i = 0; i < count && i < limit; i++) {
        char *const name = name_of(CFArrayGetValueAtIndex(descriptors, i));

        printf("%s%s", i > 0 ? "," : "", name);
        free(name);
    }
    if (count > limit)
        fputs(",...", stdout);
}

// put_error writes a CFError as its domain, its code and the keys of its userInfo. The
// values are left out: a description holds the path of a temporary file.
static inline void put_error(CFErrorRef error)
{
    if (error == NULL) {
        put_word("error", "null");
        return;
    }
    put_string("domain", CFErrorGetDomain(error));
    put_long("code", (long)CFErrorGetCode(error));
    fputs(" info=", stdout);
    put_keys(CFErrorCopyUserInfo(error));
}

static inline CFNumberRef number_of(double value)
{
    return CFNumberCreate(NULL, kCFNumberDoubleType, &value);
}

static inline CFNumberRef integer_of(int value)
{
    return CFNumberCreate(NULL, kCFNumberIntType, &value);
}

static inline CFDictionaryRef dictionary_of(const void **keys, const void **values, CFIndex count)
{
    return CFDictionaryCreate(NULL, keys, values, count, &kCFTypeDictionaryKeyCallBacks,
                              &kCFTypeDictionaryValueCallBacks);
}

static inline CFArrayRef array_of(const void **values, CFIndex count)
{
    return CFArrayCreate(NULL, values, count, &kCFTypeArrayCallBacks);
}

static inline bool holds_string(CFArrayRef strings, CFStringRef wanted)
{
    return strings != NULL &&
           CFArrayContainsValue(strings, CFRangeMake(0, CFArrayGetCount(strings)), wanted);
}

// The files a probe makes. They live in a fresh directory under $TMPDIR, and
// scratch_close removes every one of them and the directory, so the Mac is left as it
// was found.
struct scratch {
    char directory[PATH_MAX];
    char paths[16][PATH_MAX];
    bool is_directory[16];
    size_t count;
};

static inline void scratch_open(struct scratch *scratch)
{
    const char *const base = getenv("TMPDIR");

    must(base != NULL && base[0] == '/', "TMPDIR");
    scratch->count = 0;
    must(snprintf(scratch->directory, sizeof(scratch->directory), "%s/coretext-probe.XXXXXX",
                  base) < (int)sizeof(scratch->directory),
         "TMPDIR length");
    must(mkdtemp(scratch->directory) != NULL, "mkdtemp");
}

// scratch_path names a file in the directory without creating it, and remembers it for
// scratch_close.
static inline const char *scratch_path(struct scratch *scratch, const char *name)
{
    must(scratch->count < sizeof(scratch->paths) / sizeof(scratch->paths[0]), "scratch files");
    char *const path = scratch->paths[scratch->count];

    must(snprintf(path, PATH_MAX, "%s/%s", scratch->directory, name) < PATH_MAX, "path length");
    scratch->is_directory[scratch->count] = false;
    scratch->count++;
    return path;
}

static inline CFURLRef url_of(const char *path, bool is_directory)
{
    return CFURLCreateFromFileSystemRepresentation(NULL, (const UInt8 *)path, (CFIndex)strlen(path),
                                                   is_directory);
}

static inline CFURLRef scratch_file(struct scratch *scratch, const char *name, const void *bytes,
                                    size_t length)
{
    const char *const path = scratch_path(scratch, name);
    FILE *const file = fopen(path, "wb");

    must(file != NULL, "fopen");
    must(fwrite(bytes, 1, length, file) == length, "fwrite");
    must(fclose(file) == 0, "fclose");
    return url_of(path, false);
}

static inline CFURLRef scratch_directory(struct scratch *scratch, const char *name)
{
    const char *const path = scratch_path(scratch, name);

    must(mkdir(path, 0700) == 0, "mkdir");
    scratch->is_directory[scratch->count - 1] = true;
    return url_of(path, true);
}

static inline void scratch_close(struct scratch *scratch)
{
    for (size_t i = scratch->count; i > 0; i--) {
        if (scratch->is_directory[i - 1])
            rmdir(scratch->paths[i - 1]);
        else
            unlink(scratch->paths[i - 1]);
    }
    must(rmdir(scratch->directory) == 0, "rmdir scratch directory");
}

#endif
