// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// Reads two public facts of a Mach-O image, the libraries it links and the names it
// exports, from its load commands. No instruction bytes are read. Shared by
// windowserver/structure and windowserver/interface.

#ifndef WINDOWSERVER_MACHO_H
#define WINDOWSERVER_MACHO_H

#include <dlfcn.h>
#include <mach-o/dyld.h>
#include <mach-o/fat.h>
#include <mach-o/loader.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

typedef void (^macho_dylib_block)(const char *kind, const char *name, uint32_t current,
                                  uint32_t compatibility);
typedef void (^macho_export_block)(const char *name, uint64_t flags, uint64_t ordinal,
                                   const char *imported);

// The loaded image whose install path is `path`, loading it when needed.
static inline const struct mach_header_64 *macho_image(const char *path, intptr_t *slide)
{
    if (dlopen(path, RTLD_LAZY) == NULL)
        return NULL;
    for (uint32_t i = 0; i < _dyld_image_count(); i++) {
        const char *name = _dyld_get_image_name(i);
        if (name != NULL && strcmp(name, path) == 0) {
            *slide = _dyld_get_image_vmaddr_slide(i);
            return (const struct mach_header_64 *)_dyld_get_image_header(i);
        }
    }
    return NULL;
}

static inline void macho_dylibs(const struct mach_header_64 *mh, macho_dylib_block block)
{
    const uint8_t *p = (const uint8_t *)(mh + 1);
    for (uint32_t i = 0; i < mh->ncmds; i++) {
        const struct load_command *lc = (const struct load_command *)p;
        const char *kind = NULL;
        switch (lc->cmd) {
        case LC_ID_DYLIB:
            kind = "id";
            break;
        case LC_LOAD_DYLIB:
            kind = "load";
            break;
        case LC_LOAD_WEAK_DYLIB:
            kind = "weak";
            break;
        case LC_REEXPORT_DYLIB:
            kind = "reexport";
            break;
        case LC_LOAD_UPWARD_DYLIB:
            kind = "upward";
            break;
        default:
            break;
        }
        if (kind != NULL) {
            const struct dylib_command *dc = (const struct dylib_command *)p;
            block(kind, (const char *)p + dc->dylib.name.offset, dc->dylib.current_version,
                  dc->dylib.compatibility_version);
        }
        p += lc->cmdsize;
    }
}

static inline uint64_t macho_uleb(const uint8_t **p, const uint8_t *end)
{
    uint64_t value = 0;
    unsigned shift = 0;
    while (*p < end) {
        uint8_t byte = *(*p)++;
        if (shift < 64)
            value |= (uint64_t)(byte & 0x7f) << shift;
        shift += 7;
        if ((byte & 0x80) == 0)
            break;
    }
    return value;
}

static inline void macho_trie(const uint8_t *start, const uint8_t *end, uint64_t offset, char *name,
                              size_t length, size_t capacity, unsigned depth,
                              macho_export_block block)
{
    if (depth > 512 || offset >= (uint64_t)(end - start))
        return;
    const uint8_t *p = start + offset;
    uint64_t terminal = macho_uleb(&p, end);
    const uint8_t *children = p + terminal;
    if (terminal != 0) {
        uint64_t flags = macho_uleb(&p, end);
        uint64_t ordinal = 0;
        const char *imported = "";
        if ((flags & EXPORT_SYMBOL_FLAGS_REEXPORT) != 0) {
            ordinal = macho_uleb(&p, end);
            imported = (const char *)p;
        }
        block(name, flags, ordinal, imported);
    }
    if (children >= end)
        return;
    p = children;
    unsigned count = *p++;
    for (unsigned i = 0; i < count && p < end; i++) {
        size_t edge = strnlen((const char *)p, (size_t)(end - p));
        if (length + edge + 1 > capacity)
            return;
        memcpy(name + length, p, edge);
        name[length + edge] = '\0';
        p += edge + 1;
        uint64_t child = macho_uleb(&p, end);
        macho_trie(start, end, child, name, length + edge, capacity, depth + 1, block);
        name[length] = '\0';
    }
}

// Calls block for each name in the export trie of a loaded image.
static inline bool macho_exports(const struct mach_header_64 *mh, intptr_t slide,
                                 macho_export_block block)
{
    const struct segment_command_64 *linkedit = NULL;
    uint32_t offset = 0;
    uint32_t size = 0;
    const uint8_t *p = (const uint8_t *)(mh + 1);
    for (uint32_t i = 0; i < mh->ncmds; i++) {
        const struct load_command *lc = (const struct load_command *)p;
        if (lc->cmd == LC_SEGMENT_64) {
            const struct segment_command_64 *seg = (const struct segment_command_64 *)p;
            if (strcmp(seg->segname, SEG_LINKEDIT) == 0)
                linkedit = seg;
        }
        else if (lc->cmd == LC_DYLD_EXPORTS_TRIE) {
            const struct linkedit_data_command *data = (const struct linkedit_data_command *)p;
            offset = data->dataoff;
            size = data->datasize;
        }
        else if (lc->cmd == LC_DYLD_INFO_ONLY || lc->cmd == LC_DYLD_INFO) {
            const struct dyld_info_command *info = (const struct dyld_info_command *)p;
            offset = info->export_off;
            size = info->export_size;
        }
        p += lc->cmdsize;
    }
    if (linkedit == NULL || size == 0)
        return false;
    const uint8_t *trie = (const uint8_t *)(uintptr_t)(linkedit->vmaddr + (uint64_t)slide) +
                          (offset - linkedit->fileoff);
    static char name[65536];
    name[0] = '\0';
    macho_trie(trie, trie + size, 0, name, 0, sizeof(name), 0, block);
    return true;
}

#endif
