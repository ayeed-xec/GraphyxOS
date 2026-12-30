// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

#include "../../probe.h"
#include "../../windowserver/macho.h"

#include <CommonCrypto/CommonDigest.h>

static const char *const libraries[] = {
    "Core",
    "SwiftOnoneSupport",
    "_Concurrency",
    "_StringProcessing",
    "_RegexParser",
    "RegexBuilder",
    "Synchronization",
    "Observation",
    "Distributed",
    "Runtime",
    "_Volatile",
    "_Builtin_float",
    "_DarwinFoundation1",
    "_DarwinFoundation2",
    "_DarwinFoundation3",
    "_errno",
    "_math",
    "_signal",
    "_stdio",
    "_time",
    "sys_time",
    "unistd",
    "Darwin",
    "ObjectiveC",
    "Dispatch",
    "CoreFoundation",
    "Foundation",
    "System",
    "XPC",
    "IOKit",
    "os",
    "Demangle",
    "RemoteMirror",
};

struct names {
    char **list;
    size_t count;
    size_t capacity;
};

static int compare(const void *a, const void *b)
{
    return strcmp(*(char *const *)a, *(char *const *)b);
}

static void add(struct names *names, const char *name)
{
    if (names->count == names->capacity) {
        names->capacity = names->capacity ? names->capacity * 2 : 1024;
        names->list = realloc(names->list, names->capacity * sizeof(char *));
        must(names->list != NULL, "realloc");
    }
    names->list[names->count] = strdup(name);
    must(names->list[names->count] != NULL, "strdup");
    names->count++;
}

static void digest(struct names *names, char out[2 * CC_SHA256_DIGEST_LENGTH + 1])
{
    CC_SHA256_CTX context;
    unsigned char bytes[CC_SHA256_DIGEST_LENGTH];
    if (names->count != 0)
        qsort(names->list, names->count, sizeof(char *), compare);
    CC_SHA256_Init(&context);
    for (size_t i = 0; i < names->count; i++) {
        CC_SHA256_Update(&context, names->list[i], (CC_LONG)strlen(names->list[i]));
        CC_SHA256_Update(&context, "\n", 1);
    }
    CC_SHA256_Final(bytes, &context);
    for (size_t i = 0; i < sizeof(bytes); i++)
        snprintf(out + 2 * i, 3, "%02x", bytes[i]);
}

static void version(char out[16], uint32_t value)
{
    snprintf(out, 16, "%u.%u.%u", value >> 16, (value >> 8) & 0xff, value & 0xff);
}

int main(int argc, char **argv)
{
    probe_enter(argc, argv);
    for (size_t i = 0; i < sizeof(libraries) / sizeof(libraries[0]); i++) {
        char path[128];
        snprintf(path, sizeof(path), "/usr/lib/swift/libswift%s.dylib", libraries[i]);
        void *handle = dlopen(path, RTLD_LAZY);
        if (handle == NULL) {
            probe_note("library", "path=%s loaded=no", path);
            continue;
        }
        intptr_t slide = 0;
        const struct mach_header_64 *mh = macho_image(path, &slide);
        if (mh == NULL) {
            probe_note("library", "path=%s loaded=under-another-name", path);
            continue;
        }
        macho_dylibs(mh, ^(const char *kind, const char *name, uint32_t current, uint32_t compat) {
          char c[16], k[16];
          version(c, current);
          version(k, compat);
          probe_note("link", "of=%s kind=%s name=%s current=%s compatibility=%s", libraries[i],
                     kind, name, c, k);
        });
        __block struct names names = {0};
        __block unsigned reexported = 0;
        macho_exports(mh, slide,
                      ^(const char *name, uint64_t flags, uint64_t ordinal, const char *imported) {
                        (void)ordinal;
                        (void)imported;
                        if ((flags & EXPORT_SYMBOL_FLAGS_REEXPORT) != 0)
                            reexported++;
                        add(&names, name);
                      });
        char hash[2 * CC_SHA256_DIGEST_LENGTH + 1];
        digest(&names, hash);
        probe_note("exports", "of=%s count=%zu reexported=%u sha256=%s", libraries[i], names.count,
                   reexported, hash);
        for (size_t n = 0; n < names.count; n++)
            free(names.list[n]);
        free(names.list);
    }
    return 0;
}
