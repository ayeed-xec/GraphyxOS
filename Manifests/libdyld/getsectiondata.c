/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */
/*
 * getsectiondata(): section lookup by segment and section name, exported by
 * libdyld for libsystem_c and libsystem_pthread. Docs/spec/getsectiondata.md.
 */
#include <mach-o/getsect.h>
#include <mach-o/loader.h>
#include <stdint.h>
#include <string.h>

#if __LP64__
typedef struct mach_header_64 native_mach_header;
typedef struct segment_command_64 image_segment;
typedef struct section_64 native_section;
#define NATIVE_MH_MAGIC MH_MAGIC_64
#define MACHO_LC_SEGMENT LC_SEGMENT_64
#else
typedef struct mach_header native_mach_header;
typedef struct segment_command image_segment;
typedef struct section native_section;
#define NATIVE_MH_MAGIC MH_MAGIC
#define MACHO_LC_SEGMENT LC_SEGMENT
#endif

static const image_segment *segment_named(const native_mach_header *mh, const char *want)
{
    const char *p = (const char *)mh + sizeof(*mh);
    const char *end = p + mh->sizeofcmds;
    uint32_t left = mh->ncmds;

    while (left-- > 0 && (size_t)(end - p) >= sizeof(struct load_command)) {
        const struct load_command *lc = (const struct load_command *)p;

        if (lc->cmdsize < sizeof(*lc) || lc->cmdsize > (uintptr_t)(end - p))
            return NULL;
        if (lc->cmd == MACHO_LC_SEGMENT && lc->cmdsize >= sizeof(image_segment)) {
            const image_segment *seg = (const image_segment *)lc;

            if (strncmp(seg->segname, want, sizeof(seg->segname)) == 0)
                return seg;
        }
        p += lc->cmdsize;
    }
    return NULL;
}

uint8_t *getsectiondata(const native_mach_header *mhp, const char *segname, const char *sectname,
                        unsigned long *size)
{
    const native_mach_header *mh = (const native_mach_header *)mhp;
    const image_segment *text, *seg;
    const native_section *sect;
    uintptr_t slide;
    uint32_t i;

    if (size != NULL)
        *size = 0;
    if (mhp == NULL || segname == NULL || sectname == NULL || mh->magic != NATIVE_MH_MAGIC)
        return NULL;

    text = segment_named(mh, "__TEXT");
    slide = (uintptr_t)mh - (text != NULL ? (uintptr_t)text->vmaddr : 0);

    seg = segment_named(mh, segname);
    if (seg == NULL || seg->nsects == 0)
        return NULL;
    if (seg->nsects > ((uintptr_t)seg->cmdsize - sizeof(*seg)) / sizeof(*sect))
        return NULL;

    sect = (const native_section *)((const char *)seg + sizeof(*seg));
    for (i = 0; i < seg->nsects; i++) {
        if (strncmp(sect[i].sectname, sectname, sizeof(sect[i].sectname)) == 0 &&
            strncmp(sect[i].segname, segname, sizeof(sect[i].segname)) == 0) {
            if (size != NULL)
                *size = (unsigned long)sect[i].size;
            return (uint8_t *)(sect[i].addr + slide);
        }
    }
    return NULL;
}
