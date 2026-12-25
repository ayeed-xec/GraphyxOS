/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */
/*
 * Host test of getsectiondata() (Manifests/libdyld/getsectiondata.c): real
 * images with a non-zero __TEXT vmaddr and dylib-style images (vmaddr 0), and
 * malformed headers that must return NULL without a read past the buffer.
 * Docs/spec/getsectiondata.md.
 */
#include <mach-o/getsect.h>
#include <mach-o/loader.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int checks;
static int failed;

#define CHECK(cond)                                                                                \
    do {                                                                                           \
        checks++;                                                                                  \
        if (!(cond)) {                                                                             \
            fprintf(stderr, "FAIL line %d: %s\n", __LINE__, #cond);                                \
            failed++;                                                                              \
        }                                                                                          \
    } while (0)

static void set_name(char field[16], const char *name)
{
    memset(field, 0, 16);
    memcpy(field, name, strlen(name));
}

static struct segment_command_64 *add_segment(char *base, uint32_t *ncmds, uint32_t *sizeofcmds,
                                              const char *segname, uint64_t vmaddr, uint32_t nsects)
{
    struct segment_command_64 *seg =
        (struct segment_command_64 *)(base + sizeof(struct mach_header_64) + *sizeofcmds);

    memset(seg, 0, sizeof(*seg));
    seg->cmd = LC_SEGMENT_64;
    seg->cmdsize = (uint32_t)(sizeof(*seg) + nsects * sizeof(struct section_64));
    set_name(seg->segname, segname);
    seg->vmaddr = vmaddr;
    seg->vmsize = 0x10000;
    seg->nsects = nsects;
    *ncmds += 1;
    *sizeofcmds += seg->cmdsize;
    return seg;
}

static void add_section(struct segment_command_64 *seg, uint32_t index, const char *segname,
                        const char *sectname, uint64_t addr, uint64_t size)
{
    struct section_64 *sect = (struct section_64 *)((char *)seg + sizeof(*seg)) + index;

    memset(sect, 0, sizeof(*sect));
    set_name(sect->sectname, sectname);
    set_name(sect->segname, segname);
    sect->addr = addr;
    sect->size = size;
}

/* A __TEXT at 0x04000000, a __DATA at 0x04002000 with __data and __bss, and a
 * __OS_LOG segment holding __os_log_redirect. The caller frees the header. */
static char *build_image(uint32_t *ncmds, uint32_t *sizeofcmds)
{
    size_t size = sizeof(struct mach_header_64) +
                  3 * (sizeof(struct segment_command_64) + 2 * sizeof(struct section_64));
    char *image = calloc(1, size);
    struct mach_header_64 *mh;
    struct segment_command_64 *text, *data, *log;

    if (image == NULL)
        return NULL;
    mh = (struct mach_header_64 *)image;
    mh->magic = MH_MAGIC_64;
    mh->filetype = 2; /* MH_EXECUTE */
    *ncmds = 0;
    *sizeofcmds = 0;
    text = add_segment(image, ncmds, sizeofcmds, "__TEXT", 0x04000000, 2);
    add_section(text, 0, "__TEXT", "__text", 0x04000100, 0x40);
    add_section(text, 1, "__TEXT", "__cstring", 0x04000200, 0x20);
    data = add_segment(image, ncmds, sizeofcmds, "__DATA", 0x04002000, 2);
    add_section(data, 0, "__DATA", "__data", 0x04002000, 0x10);
    add_section(data, 1, "__DATA", "__bss", 0x04002010, 0x80);
    log = add_segment(image, ncmds, sizeofcmds, "__OS_LOG", 0x04003000, 1);
    add_section(log, 0, "__OS_LOG", "__os_log_redirect", 0x04003000, 0x18);
    mh->ncmds = *ncmds;
    mh->sizeofcmds = *sizeofcmds;
    return image;
}

static void test_found_sections(void)
{
    uint32_t ncmds, sizeofcmds;
    char *image = build_image(&ncmds, &sizeofcmds);
    const struct mach_header_64 *mh = (const struct mach_header_64 *)image;
    unsigned long size = 12345;

    CHECK(image != NULL);
    if (image == NULL)
        return;
    CHECK(getsectiondata(mh, "__DATA", "__data", &size) ==
          (uint8_t *)image + (0x04002000 - 0x04000000));
    CHECK(size == 0x10);
    CHECK(getsectiondata(mh, "__DATA", "__bss", &size) ==
          (uint8_t *)image + (0x04002010 - 0x04000000));
    CHECK(size == 0x80);
    CHECK(getsectiondata(mh, "__OS_LOG", "__os_log_redirect", &size) ==
          (uint8_t *)image + (0x04003000 - 0x04000000));
    CHECK(size == 0x18);
    CHECK(getsectiondata(mh, "__TEXT", "__text", &size) == (uint8_t *)image + 0x100);
    CHECK(size == 0x40);
    free(image);
}

static void test_misses(void)
{
    uint32_t ncmds, sizeofcmds;
    char *image = build_image(&ncmds, &sizeofcmds);
    const struct mach_header_64 *mh = (const struct mach_header_64 *)image;
    unsigned long size = 99;

    CHECK(image != NULL);
    if (image == NULL)
        return;
    CHECK(getsectiondata(mh, "__DATA", "__missing", &size) == NULL);
    CHECK(size == 0);
    size = 99;
    CHECK(getsectiondata(mh, "__MISSING", "__data", &size) == NULL);
    CHECK(size == 0);
    size = 99;
    CHECK(getsectiondata(mh, "__TEXT", "__data", &size) == NULL);
    CHECK(size == 0);
    CHECK(getsectiondata(mh, "__DATA", "__data", NULL) ==
          (uint8_t *)image + (0x04002000 - 0x04000000));
    CHECK(getsectiondata(NULL, "__DATA", "__data", &size) == NULL);
    CHECK(size == 0);
    CHECK(getsectiondata(mh, NULL, "__data", &size) == NULL);
    CHECK(getsectiondata(mh, "__DATA", NULL, &size) == NULL);
    free(image);
}

static void test_dylib_and_missing_text(void)
{
    size_t size = sizeof(struct mach_header_64) + 2 * sizeof(struct segment_command_64) +
                  sizeof(struct section_64);
    char *image = calloc(1, size);
    struct mach_header_64 *mh = (struct mach_header_64 *)image;
    struct segment_command_64 *seg;
    unsigned long out = 99;

    CHECK(image != NULL);
    if (image == NULL)
        return;
    mh->magic = MH_MAGIC_64;
    mh->filetype = 6; /* MH_DYLIB */
    seg = add_segment(image, &mh->ncmds, &mh->sizeofcmds, "__DATA", 0, 1);
    add_section(seg, 0, "__DATA", "__data", 0x2000, 0x8);
    CHECK(getsectiondata(mh, "__DATA", "__data", &out) == (uint8_t *)image + 0x2000);
    CHECK(out == 0x8);
    /* No __TEXT: the slide is the header pointer itself (vmaddr 0). */
    out = 99;
    CHECK(getsectiondata(mh, "__DATA", "__bss", &out) == NULL);
    CHECK(out == 0);
    free(image);
}

static void test_wrong_magic(void)
{
    uint32_t ncmds, sizeofcmds;
    char *image = build_image(&ncmds, &sizeofcmds);
    struct mach_header_64 *mh = (struct mach_header_64 *)image;
    unsigned long out = 99;

    CHECK(image != NULL);
    if (image == NULL)
        return;
    mh->magic = 0;
    CHECK(getsectiondata(mh, "__DATA", "__data", &out) == NULL);
    CHECK(out == 0);
    free(image);
}

/* A header whose sizeofcmds says it holds one segment; the segment's fields
 * are set by the caller. Exactly sized so ASan catches any read past it. */
static char *build_malformed(uint32_t ncmds, uint32_t sizeofcmds, int64_t seg_cmdsize,
                             int64_t nsects)
{
    size_t total = sizeof(struct mach_header_64) + sizeof(struct segment_command_64);

    if (seg_cmdsize > (int64_t)sizeof(struct segment_command_64) && (size_t)seg_cmdsize < 0x1000)
        total = sizeof(struct mach_header_64) + (size_t)seg_cmdsize;
    char *image = calloc(1, total);
    struct mach_header_64 *mh = (struct mach_header_64 *)image;
    struct segment_command_64 *seg;

    if (image == NULL)
        return NULL;
    mh->magic = MH_MAGIC_64;
    mh->ncmds = ncmds;
    mh->sizeofcmds = sizeofcmds;
    seg = (struct segment_command_64 *)(image + sizeof(struct mach_header_64));
    seg->cmd = LC_SEGMENT_64;
    seg->cmdsize = (uint32_t)seg_cmdsize;
    set_name(seg->segname, "__DATA");
    seg->nsects = (uint32_t)nsects;
    seg->vmaddr = 0;
    return image;
}

static void test_malformed(void)
{
    char *image;
    unsigned long out = 99;

    /* cmdsize zero: the walk must not spin on it. */
    image = build_malformed(1, sizeof(struct segment_command_64), 0, 1);
    CHECK(image != NULL);
    if (image != NULL) {
        CHECK(getsectiondata((struct mach_header_64 *)image, "__DATA", "__data", &out) == NULL);
        CHECK(out == 0);
        free(image);
    }
    /* cmdsize shorter than a load_command. */
    image = build_malformed(1, sizeof(struct segment_command_64), 4, 1);
    CHECK(image != NULL);
    if (image != NULL) {
        CHECK(getsectiondata((struct mach_header_64 *)image, "__DATA", "__data", &out) == NULL);
        free(image);
    }
    /* cmdsize shorter than a segment header. */
    image = build_malformed(1, sizeof(struct segment_command_64), 16, 1);
    CHECK(image != NULL);
    if (image != NULL) {
        CHECK(getsectiondata((struct mach_header_64 *)image, "__DATA", "__data", &out) == NULL);
        free(image);
    }
    /* cmdsize past sizeofcmds. */
    image = build_malformed(1, 16, (int64_t)sizeof(struct segment_command_64), 1);
    CHECK(image != NULL);
    if (image != NULL) {
        CHECK(getsectiondata((struct mach_header_64 *)image, "__DATA", "__data", &out) == NULL);
        free(image);
    }
    /* sizeofcmds zero. */
    image = build_malformed(1, 0, (int64_t)sizeof(struct segment_command_64), 1);
    CHECK(image != NULL);
    if (image != NULL) {
        CHECK(getsectiondata((struct mach_header_64 *)image, "__DATA", "__data", &out) == NULL);
        free(image);
    }
    /* nsects larger than cmdsize can hold. */
    image = build_malformed(1, (uint32_t)sizeof(struct segment_command_64),
                            (int64_t)sizeof(struct segment_command_64), 0xffffffffu);
    CHECK(image != NULL);
    if (image != NULL) {
        CHECK(getsectiondata((struct mach_header_64 *)image, "__DATA", "__data", &out) == NULL);
        CHECK(out == 0);
        free(image);
    }
    /* ncmds larger than the commands present. */
    image = build_malformed(100, (uint32_t)sizeof(struct segment_command_64),
                            (int64_t)sizeof(struct segment_command_64), 1);
    CHECK(image != NULL);
    if (image != NULL) {
        CHECK(getsectiondata((struct mach_header_64 *)image, "__DATA", "__data", &out) == NULL);
        free(image);
    }
}

int main(void)
{
    test_found_sections();
    test_misses();
    test_dylib_and_missing_text();
    test_wrong_magic();
    test_malformed();
    printf("getsectiondata: %d passed, %d failed\n", checks - failed, failed);
    return failed != 0;
}
