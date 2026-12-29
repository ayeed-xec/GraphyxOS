/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */
/*
 * libmacho: section and segment lookup in a Mach-O image (ADR-148).
 * Written from Docs/spec/libmacho.md; the API is the one Apple's open-source
 * cctools include/mach-o/getsect.h declares. The main-executable lookups take
 * the header from Libc's _NSGetMachExecuteHeader().
 */
#include <mach-o/getsect.h>
#include <mach-o/swap.h>
#include <stdint.h>
#include <string.h>

extern struct mach_header *_NSGetMachExecuteHeader(void);

static uint32_t swap_word32(uint32_t v)
{
    return (v >> 24) | ((v >> 8) & 0x0000ff00u) | ((v << 8) & 0x00ff0000u) | (v << 24);
}

static int name_eq(const char *a, const char *b, size_t n)
{
    size_t i;

    for (i = 0; i < n; i++) {
        if (a[i] != b[i])
            return 0;
        if (a[i] == '\0')
            return 1;
    }
    return 1;
}

static const struct segment_command *find_seg32(const struct mach_header *mhp, const char *segname)
{
    const struct load_command *lc =
        (const struct load_command *)((const char *)mhp + sizeof(struct mach_header));
    uint32_t i;

    for (i = 0; i < mhp->ncmds; i++) {
        if (lc->cmd == LC_SEGMENT) {
            const struct segment_command *sg = (const struct segment_command *)lc;
            if (name_eq(sg->segname, segname, sizeof(sg->segname)))
                return sg;
        }
        if (lc->cmdsize == 0)
            break;
        lc = (const struct load_command *)((const char *)lc + lc->cmdsize);
    }
    return NULL;
}

static const struct segment_command_64 *find_seg64(const struct mach_header_64 *mhp,
                                                   const char *segname)
{
    const struct load_command *lc =
        (const struct load_command *)((const char *)mhp + sizeof(struct mach_header_64));
    uint32_t i;

    for (i = 0; i < mhp->ncmds; i++) {
        if (lc->cmd == LC_SEGMENT_64) {
            const struct segment_command_64 *sg = (const struct segment_command_64 *)lc;
            if (name_eq(sg->segname, segname, sizeof(sg->segname)))
                return sg;
        }
        if (lc->cmdsize == 0)
            break;
        lc = (const struct load_command *)((const char *)lc + lc->cmdsize);
    }
    return NULL;
}

const struct section *getsectbynamefromheader(const struct mach_header *mhp, const char *segname,
                                              const char *sectname)
{
    const struct load_command *lc;
    uint32_t i, j;

    if (mhp == NULL)
        return NULL;
    lc = (const struct load_command *)((const char *)mhp + sizeof(struct mach_header));
    for (i = 0; i < mhp->ncmds; i++) {
        if (lc->cmd == LC_SEGMENT) {
            const struct segment_command *sg = (const struct segment_command *)lc;
            if (name_eq(sg->segname, segname, sizeof(sg->segname)) || mhp->filetype == MH_OBJECT) {
                const struct section *sp =
                    (const struct section *)((const char *)sg + sizeof(struct segment_command));
                for (j = 0; j < sg->nsects; j++) {
                    if (name_eq(sp->sectname, sectname, sizeof(sp->sectname)) &&
                        name_eq(sp->segname, segname, sizeof(sp->segname)))
                        return sp;
                    sp = (const struct section *)((const char *)sp + sizeof(struct section));
                }
            }
        }
        if (lc->cmdsize == 0)
            break;
        lc = (const struct load_command *)((const char *)lc + lc->cmdsize);
    }
    return NULL;
}

const struct section_64 *getsectbynamefromheader_64(const struct mach_header_64 *mhp,
                                                    const char *segname, const char *sectname)
{
    const struct load_command *lc;
    uint32_t i, j;

    if (mhp == NULL)
        return NULL;
    lc = (const struct load_command *)((const char *)mhp + sizeof(struct mach_header_64));
    for (i = 0; i < mhp->ncmds; i++) {
        if (lc->cmd == LC_SEGMENT_64) {
            const struct segment_command_64 *sg = (const struct segment_command_64 *)lc;
            if (name_eq(sg->segname, segname, sizeof(sg->segname)) || mhp->filetype == MH_OBJECT) {
                const struct section_64 *sp =
                    (const struct section_64 *)((const char *)sg +
                                                sizeof(struct segment_command_64));
                for (j = 0; j < sg->nsects; j++) {
                    if (name_eq(sp->sectname, sectname, sizeof(sp->sectname)) &&
                        name_eq(sp->segname, segname, sizeof(sp->segname)))
                        return sp;
                    sp = (const struct section_64 *)((const char *)sp + sizeof(struct section_64));
                }
            }
        }
        if (lc->cmdsize == 0)
            break;
        lc = (const struct load_command *)((const char *)lc + lc->cmdsize);
    }
    return NULL;
}

/* Swap the file-order commands in place, as cctools does, then look up. */
const struct section *getsectbynamefromheaderwithswap(struct mach_header *mhp, const char *segname,
                                                      const char *sectname, int fSwap)
{
    struct load_command *lc;
    uint32_t i, j;
    enum NXByteOrder bo;

    if (mhp == NULL)
        return NULL;
    bo = (mhp->cputype == CPU_TYPE_POWERPC || mhp->cputype == CPU_TYPE_POWERPC64) ? NX_BigEndian
                                                                                  : NX_LittleEndian;
    lc = (struct load_command *)((char *)mhp + sizeof(struct mach_header));
    for (i = 0; i < mhp->ncmds; i++) {
        uint32_t cmd = fSwap ? swap_word32(lc->cmd) : lc->cmd;
        uint32_t cmdsize = fSwap ? swap_word32(lc->cmdsize) : lc->cmdsize;

        if (cmd == LC_SEGMENT) {
            struct segment_command *sg = (struct segment_command *)lc;
            if (fSwap)
                swap_segment_command(sg, bo);
            if (name_eq(sg->segname, segname, sizeof(sg->segname)) ||
                (fSwap ? swap_word32(mhp->filetype) : mhp->filetype) == MH_OBJECT) {
                struct section *sp =
                    (struct section *)((char *)sg + sizeof(struct segment_command));
                if (fSwap)
                    swap_section(sp, sg->nsects, bo);
                for (j = 0; j < sg->nsects; j++) {
                    if (name_eq(sp->sectname, sectname, sizeof(sp->sectname)) &&
                        name_eq(sp->segname, segname, sizeof(sp->segname)))
                        return sp;
                    sp = (struct section *)((char *)sp + sizeof(struct section));
                }
            }
            cmdsize = sg->cmdsize;
        }
        if (cmdsize == 0)
            break;
        lc = (struct load_command *)((char *)lc + cmdsize);
    }
    return NULL;
}

const struct section_64 *getsectbynamefromheaderwithswap_64(struct mach_header_64 *mhp,
                                                            const char *segname,
                                                            const char *sectname, int fSwap)
{
    struct load_command *lc;
    uint32_t i, j;
    enum NXByteOrder bo;

    if (mhp == NULL)
        return NULL;
    bo = (mhp->cputype == CPU_TYPE_POWERPC || mhp->cputype == CPU_TYPE_POWERPC64) ? NX_BigEndian
                                                                                  : NX_LittleEndian;
    lc = (struct load_command *)((char *)mhp + sizeof(struct mach_header_64));
    for (i = 0; i < mhp->ncmds; i++) {
        uint32_t cmd = fSwap ? swap_word32(lc->cmd) : lc->cmd;
        uint32_t cmdsize = fSwap ? swap_word32(lc->cmdsize) : lc->cmdsize;

        if (cmd == LC_SEGMENT_64) {
            struct segment_command_64 *sg = (struct segment_command_64 *)lc;
            if (fSwap)
                swap_segment_command_64(sg, bo);
            if (name_eq(sg->segname, segname, sizeof(sg->segname)) ||
                (fSwap ? swap_word32(mhp->filetype) : mhp->filetype) == MH_OBJECT) {
                struct section_64 *sp =
                    (struct section_64 *)((char *)sg + sizeof(struct segment_command_64));
                if (fSwap)
                    swap_section_64(sp, sg->nsects, bo);
                for (j = 0; j < sg->nsects; j++) {
                    if (name_eq(sp->sectname, sectname, sizeof(sp->sectname)) &&
                        name_eq(sp->segname, segname, sizeof(sp->segname)))
                        return sp;
                    sp = (struct section_64 *)((char *)sp + sizeof(struct section_64));
                }
            }
            cmdsize = sg->cmdsize;
        }
        if (cmdsize == 0)
            break;
        lc = (struct load_command *)((char *)lc + cmdsize);
    }
    return NULL;
}

const struct segment_command_64 *getsegbyname(const char *segname)
{
    const struct mach_header_64 *mhp = (const struct mach_header_64 *)_NSGetMachExecuteHeader();

    if (mhp == NULL || mhp->magic != MH_MAGIC_64)
        return NULL;
    return find_seg64(mhp, segname);
}

const struct section_64 *getsectbyname(const char *segname, const char *sectname)
{
    const struct mach_header_64 *mhp = (const struct mach_header_64 *)_NSGetMachExecuteHeader();

    if (mhp == NULL || mhp->magic != MH_MAGIC_64)
        return NULL;
    return getsectbynamefromheader_64(mhp, segname, sectname);
}

uint8_t *getsectdatafromheader(const struct mach_header *mhp, const char *segname,
                               const char *sectname, uint32_t *size)
{
    const struct section *sp = getsectbynamefromheader(mhp, segname, sectname);
    const struct segment_command *text;
    uintptr_t slide;

    if (sp == NULL) {
        if (size != NULL)
            *size = 0;
        return NULL;
    }
    if (size != NULL)
        *size = sp->size;
    text = find_seg32(mhp, "__TEXT");
    slide = (text != NULL) ? (uintptr_t)mhp - (uintptr_t)text->vmaddr : 0;
    return (uint8_t *)((uintptr_t)sp->addr + slide);
}

uint8_t *getsectdatafromheader_64(const struct mach_header_64 *mhp, const char *segname,
                                  const char *sectname, uint64_t *size)
{
    const struct section_64 *sp = getsectbynamefromheader_64(mhp, segname, sectname);
    const struct segment_command_64 *text;
    uintptr_t slide;

    if (sp == NULL) {
        if (size != NULL)
            *size = 0;
        return NULL;
    }
    if (size != NULL)
        *size = sp->size;
    text = find_seg64(mhp, "__TEXT");
    slide = (text != NULL) ? (uintptr_t)mhp - (uintptr_t)text->vmaddr : 0;
    return (uint8_t *)((uintptr_t)sp->addr + slide);
}

uint8_t *getsectdata(const char *segname, const char *sectname, uint64_t *size)
{
    const struct mach_header_64 *mhp = (const struct mach_header_64 *)_NSGetMachExecuteHeader();

    if (mhp == NULL || mhp->magic != MH_MAGIC_64) {
        if (size != NULL)
            *size = 0;
        return NULL;
    }
    return getsectdatafromheader_64(mhp, segname, sectname, size);
}

#ifdef __LP64__
uint8_t *getsectiondata(const struct mach_header_64 *mhp, const char *segname, const char *sectname,
                        unsigned long *size)
#else
uint8_t *getsectiondata(const struct mach_header *mhp, const char *segname, const char *sectname,
                        unsigned long *size)
#endif
{
    if (mhp == NULL)
        return NULL;
    if (mhp->magic == MH_MAGIC_64) {
        uint64_t n = 0;
        uint8_t *p =
            getsectdatafromheader_64((const struct mach_header_64 *)mhp, segname, sectname, &n);
        if (size != NULL)
            *size = (unsigned long)n;
        return p;
    }
    else {
        uint32_t n = 0;
        uint8_t *p = getsectdatafromheader((const struct mach_header *)mhp, segname, sectname, &n);
        if (size != NULL)
            *size = (unsigned long)n;
        return p;
    }
}

#ifdef __LP64__
uint8_t *getsegmentdata(const struct mach_header_64 *mhp, const char *segname, unsigned long *size)
#else
uint8_t *getsegmentdata(const struct mach_header *mhp, const char *segname, unsigned long *size)
#endif
{
    uintptr_t slide;

    if (mhp == NULL)
        return NULL;
    if (mhp->magic == MH_MAGIC_64) {
        const struct mach_header_64 *mh = (const struct mach_header_64 *)mhp;
        const struct segment_command_64 *sg = find_seg64(mh, segname);
        const struct segment_command_64 *text = find_seg64(mh, "__TEXT");
        if (sg == NULL)
            return NULL;
        slide = (text != NULL) ? (uintptr_t)mh - (uintptr_t)text->vmaddr : 0;
        if (size != NULL)
            *size = (unsigned long)sg->vmsize;
        return (uint8_t *)((uintptr_t)sg->vmaddr + slide);
    }
    else {
        const struct mach_header *mh = (const struct mach_header *)mhp;
        const struct segment_command *sg = find_seg32(mh, segname);
        const struct segment_command *text = find_seg32(mh, "__TEXT");
        if (sg == NULL)
            return NULL;
        slide = (text != NULL) ? (uintptr_t)mh - (uintptr_t)text->vmaddr : 0;
        if (size != NULL)
            *size = (unsigned long)sg->vmsize;
        return (uint8_t *)((uintptr_t)sg->vmaddr + slide);
    }
}

unsigned long get_end(void)
{
    const struct mach_header_64 *mhp = (const struct mach_header_64 *)_NSGetMachExecuteHeader();
    const struct load_command *lc;
    const struct segment_command_64 *text;
    uintptr_t slide, end = 0;
    uint32_t i;

    if (mhp == NULL || mhp->magic != MH_MAGIC_64)
        return 0;
    text = find_seg64(mhp, "__TEXT");
    slide = (text != NULL) ? (uintptr_t)mhp - (uintptr_t)text->vmaddr : 0;
    lc = (const struct load_command *)((const char *)mhp + sizeof(struct mach_header_64));
    for (i = 0; i < mhp->ncmds; i++) {
        if (lc->cmd == LC_SEGMENT_64) {
            const struct segment_command_64 *sg = (const struct segment_command_64 *)lc;
            if (sg->vmaddr + sg->vmsize > end)
                end = (uintptr_t)(sg->vmaddr + sg->vmsize);
        }
        if (lc->cmdsize == 0)
            break;
        lc = (const struct load_command *)((const char *)lc + lc->cmdsize);
    }
    return (unsigned long)(end + slide);
}

static uintptr_t exec_slide(const struct mach_header_64 *mhp)
{
    const struct segment_command_64 *text = find_seg64(mhp, "__TEXT");

    return (text != NULL) ? (uintptr_t)mhp - (uintptr_t)text->vmaddr : 0;
}

unsigned long get_etext(void)
{
    const struct mach_header_64 *mhp = (const struct mach_header_64 *)_NSGetMachExecuteHeader();
    const struct section_64 *sp;

    if (mhp == NULL || mhp->magic != MH_MAGIC_64)
        return 0;
    sp = getsectbynamefromheader_64(mhp, "__TEXT", "__text");
    if (sp == NULL)
        return 0;
    return (unsigned long)((uintptr_t)sp->addr + sp->size + exec_slide(mhp));
}

unsigned long get_edata(void)
{
    const struct mach_header_64 *mhp = (const struct mach_header_64 *)_NSGetMachExecuteHeader();
    const struct section_64 *sp;

    if (mhp == NULL || mhp->magic != MH_MAGIC_64)
        return 0;
    sp = getsectbynamefromheader_64(mhp, "__DATA", "__data");
    if (sp == NULL)
        return 0;
    return (unsigned long)((uintptr_t)sp->addr + sp->size + exec_slide(mhp));
}
