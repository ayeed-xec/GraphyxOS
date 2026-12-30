// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// windowserver/interface: the names SkyLight and CoreGraphics export, sorted into C,
// C++, Objective-C and Swift, and which of them a public SDK header mentions. The
// names come from each image's export trie. Headers are only searched for the names;
// nothing else of them is printed. public=own is a header of the same framework,
// public=other a header of another public framework, public=no none.

#import <Foundation/Foundation.h>
#include <ctype.h>
#import <objc/runtime.h>

#include "../macho.h"

#include "../../probe.h"

enum lang { LANG_C, LANG_CXX, LANG_OBJC, LANG_SWIFT, LANG_COUNT };
static const char *const lang_name[LANG_COUNT] = {"C", "C++", "Objective-C", "Swift"};

static enum lang language(const char *name)
{
    if (strncmp(name, "__Z", 3) == 0 || strncmp(name, "___Z", 4) == 0)
        return LANG_CXX;
    if (strncmp(name, "_OBJC_", 6) == 0 || strncmp(name, ".objc_", 6) == 0)
        return LANG_OBJC;
    if (strncmp(name, "_$s", 3) == 0 || strncmp(name, "_$S", 3) == 0 ||
        strncmp(name, "_$e", 3) == 0 || strncmp(name, "__swift_", 8) == 0 ||
        strncmp(name, "_symbolic ", 10) == 0)
        return LANG_SWIFT;
    return LANG_C;
}

// The spelling a header would use, or nil when none could.
static NSString *source_name(const char *name)
{
    if (strncmp(name, "_OBJC_", 6) == 0) {
        const char *dollar = strstr(name, "$_");
        if (dollar == NULL || strncmp(name, "_OBJC_IVAR_", 11) == 0)
            return nil;
        return @(dollar + 2);
    }
    if (language(name) != LANG_C || name[0] != '_')
        return nil;
    return @(name + 1);
}

// name -> set of public frameworks whose headers use the identifier outside comments.
static NSMutableDictionary<NSString *, NSMutableSet *> *wanted;

static void scan_header(NSData *data, NSString *framework)
{
    const char *p = data.bytes;
    const char *end = p + data.length;
    while (p < end) {
        if (p + 1 < end && p[0] == '/' && p[1] == '/') {
            while (p < end && *p != '\n')
                p++;
        }
        else if (p + 1 < end && p[0] == '/' && p[1] == '*') {
            p += 2;
            while (p + 1 < end && !(p[0] == '*' && p[1] == '/'))
                p++;
            p += 2;
        }
        else if (isalpha((unsigned char)*p) || *p == '_') {
            const char *start = p;
            while (p < end && (isalnum((unsigned char)*p) || *p == '_'))
                p++;
            CFStringRef word =
                CFStringCreateWithBytesNoCopy(NULL, (const UInt8 *)start, p - start,
                                              kCFStringEncodingASCII, false, kCFAllocatorNull);
            if (word != NULL) {
                [wanted[(__bridge NSString *)word] addObject:framework];
                CFRelease(word);
            }
        }
        else {
            p++;
        }
    }
}

static void scan_sdk(void)
{
    char path[1024] = "";
    FILE *pipe = popen("/usr/bin/xcrun --show-sdk-path 2>/dev/null", "r");
    must(pipe != NULL, "xcrun");
    char *got = fgets(path, sizeof(path), pipe);
    pclose(pipe);
    must(got != NULL, "sdk path");
    path[strcspn(path, "\n")] = '\0';
    NSString *root = [@(path) stringByAppendingPathComponent:@"System/Library/Frameworks"];
    NSDirectoryEnumerator *walk = [[NSFileManager defaultManager] enumeratorAtPath:root];
    unsigned files = 0;
    for (NSString *item in walk) {
        @autoreleasepool {
            if (![item hasSuffix:@".h"])
                continue;
            // The innermost framework owns the header, so an umbrella's part is named.
            NSString *framework = nil;
            for (NSString *part in item.pathComponents) {
                if ([part hasSuffix:@".framework"])
                    framework = part.stringByDeletingPathExtension;
            }
            NSData *data =
                [NSData dataWithContentsOfFile:[root stringByAppendingPathComponent:item]];
            if (framework != nil && data != nil) {
                scan_header(data, framework);
                files++;
            }
        }
    }
    probe_note("sdk-headers", "files=%u", files);
}

// The capital-letter family a C name starts with: SLSNewWindow gives SLS.
static NSString *family(const char *name)
{
    const char *p = name + 1;
    while (*p == '_')
        p++;
    if (*p == 'k' && isupper((unsigned char)p[1]))
        p++;
    size_t n = 0;
    while (isupper((unsigned char)p[n]) || isdigit((unsigned char)p[n]))
        n++;
    if (n > 1 && islower((unsigned char)p[n]))
        n--;
    if (n == 0)
        return @"lower-case";
    return [[NSString alloc] initWithBytes:p length:n encoding:NSASCIIStringEncoding];
}

struct export_entry {
    char *name;
    char *imported;
    uint64_t flags;
    uint64_t ordinal;
};

static struct export_entry *entries[2];
static size_t entry_count[2];
static const char *const image_name[2] = {"SkyLight", "CoreGraphics"};
static const char *const image_path[2] = {
    "/System/Library/PrivateFrameworks/SkyLight.framework/Versions/A/SkyLight",
    "/System/Library/Frameworks/CoreGraphics.framework/Versions/A/CoreGraphics"};

static int by_name(const void *a, const void *b)
{
    return strcmp(((const struct export_entry *)a)->name, ((const struct export_entry *)b)->name);
}

static void collect(int which)
{
    intptr_t slide = 0;
    const struct mach_header_64 *mh = macho_image(image_path[which], &slide);
    must(mh != NULL, image_name[which]);
    __block size_t capacity = 0;
    bool ok = macho_exports(
        mh, slide, ^(const char *name, uint64_t flags, uint64_t ordinal, const char *imported) {
          if (entry_count[which] == capacity) {
              capacity = capacity ? capacity * 2 : 4096;
              entries[which] = realloc(entries[which], capacity * sizeof(struct export_entry));
              must(entries[which] != NULL, "realloc");
          }
          entries[which][entry_count[which]++] =
              (struct export_entry){strdup(name), strdup(imported), flags, ordinal};
          NSString *source = source_name(name);
          if (source != nil && wanted[source] == nil)
              wanted[source] = [NSMutableSet set];
        });
    must(ok, "export trie");
    qsort(entries[which], entry_count[which], sizeof(struct export_entry), by_name);
}

static NSString *library_at(int which, uint64_t ordinal)
{
    intptr_t slide = 0;
    const struct mach_header_64 *mh = macho_image(image_path[which], &slide);
    __block uint64_t index = 0;
    __block NSString *result = @"-";
    macho_dylibs(mh, ^(const char *kind, const char *name, uint32_t current, uint32_t compat) {
      (void)current;
      (void)compat;
      if (strcmp(kind, "id") != 0 && ++index == ordinal)
          result = @(name).lastPathComponent;
    });
    return result;
}

static void report(int which)
{
    int total[LANG_COUNT] = {0};
    int own[LANG_COUNT] = {0};
    int other[LANG_COUNT] = {0};
    int reexports = 0;
    NSCountedSet *families = [NSCountedSet set];
    NSCountedSet *targets = [NSCountedSet set];
    NSString *me = @(image_name[which]);
    for (size_t i = 0; i < entry_count[which]; i++) {
        const struct export_entry *e = &entries[which][i];
        enum lang l = language(e->name);
        NSString *source = source_name(e->name);
        NSSet *users = source ? wanted[source] : nil;
        const char *visibility = "no";
        total[l]++;
        if ([users containsObject:me]) {
            visibility = "own";
            own[l]++;
        }
        else if (users.count > 0) {
            visibility = "other";
            other[l]++;
        }
        if (l == LANG_C)
            [families addObject:family(e->name)];
        NSString *headers = users.count
                                ? [[users.allObjects sortedArrayUsingSelector:@selector(compare:)]
                                      componentsJoinedByString:@","]
                                : @"-";
        if ((e->flags & EXPORT_SYMBOL_FLAGS_REEXPORT) != 0) {
            NSString *library = library_at(which, e->ordinal);
            [targets addObject:library];
            reexports++;
            probe_note("export", "image=%s lang=%s public=%s headers=%s reexport=%s:%s name=%s",
                       image_name[which], lang_name[l], visibility, headers.UTF8String,
                       library.UTF8String, e->imported[0] ? e->imported : "same", e->name);
        }
        else {
            probe_note("export", "image=%s lang=%s public=%s headers=%s name=%s", image_name[which],
                       lang_name[l], visibility, headers.UTF8String, e->name);
        }
    }
    for (int l = 0; l < LANG_COUNT; l++)
        probe_note("export-count", "image=%s lang=%s count=%d public-own=%d public-other=%d",
                   image_name[which], lang_name[l], total[l], own[l], other[l]);
    probe_note("export-total", "image=%s count=%zu reexports=%d", image_name[which],
               entry_count[which], reexports);
    for (NSString *t in targets)
        probe_note("reexport-count", "image=%s from=%s count=%lu", image_name[which], t.UTF8String,
                   (unsigned long)[targets countForObject:t]);
    for (NSString *f in [families.allObjects sortedArrayUsingSelector:@selector(compare:)]) {
        if ([families countForObject:f] >= 5)
            probe_note("family", "image=%s prefix=%s count=%lu", image_name[which], f.UTF8String,
                       (unsigned long)[families countForObject:f]);
    }
}

static int by_string(const void *a, const void *b)
{
    return strcmp(*(const char *const *)a, *(const char *const *)b);
}

static void classes(int which)
{
    unsigned count = 0;
    const char **names = objc_copyClassNamesForImage(image_path[which], &count);
    if (names != NULL)
        qsort(names, count, sizeof(*names), by_string);
    unsigned swift = 0;
    for (unsigned i = 0; i < count; i++) {
        bool is_swift = strncmp(names[i], "_Tt", 3) == 0 || strchr(names[i], '.') != NULL;
        swift += is_swift;
        probe_note("class", "image=%s runtime=%s name=%s", image_name[which],
                   is_swift ? "Swift" : "Objective-C", names[i]);
    }
    probe_note("class-count", "image=%s count=%u swift-named=%u", image_name[which], count, swift);
    free(names);
}

int main(int argc, char **argv)
{
    probe_enter(argc, argv);
    alarm(120);
    @autoreleasepool {
        wanted = [NSMutableDictionary dictionary];
        collect(0);
        collect(1);
        scan_sdk();
        report(0);
        classes(0);
        report(1);
        classes(1);
    }
    return 0;
}
