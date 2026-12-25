/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */
/*
 * Host test for libmacho section lookup: runs Libraries/libmacho/src/sect.c
 * on Mach-O files built for GRAPHYX (the libmacho.dylib of each target).
 */
#include <mach-o/getsect.h>
#include <mach-o/swap.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

struct mach_header *_NSGetMachExecuteHeader(void)
{
    return NULL;
}

/* The byte-swapped lookup variants link against swap.c; these files are not
   byte-swapped, so the host test does not call them. */
void swap_segment_command(struct segment_command *sg, enum NXByteOrder order)
{
    (void)sg;
    (void)order;
}

void swap_segment_command_64(struct segment_command_64 *sg, enum NXByteOrder order)
{
    (void)sg;
    (void)order;
}

void swap_section(struct section *s, uint32_t nsects, enum NXByteOrder order)
{
    (void)s;
    (void)nsects;
    (void)order;
}

void swap_section_64(struct section_64 *s, uint32_t nsects, enum NXByteOrder order)
{
    (void)s;
    (void)nsects;
    (void)order;
}

static int check_file(const char *path)
{
    FILE *f = fopen(path, "rb");
    long len;
    unsigned char *buf;
    const struct mach_header_64 *mh;
    const struct section_64 *sp;
    unsigned long size = 0, segsize = 0;
    uint8_t *data, *seg;

    if (f == NULL) {
        fprintf(stderr, "%s: cannot open\n", path);
        return 1;
    }
    fseek(f, 0, SEEK_END);
    len = ftell(f);
    fseek(f, 0, SEEK_SET);
    buf = malloc((size_t)len);
    if (buf == NULL || fread(buf, 1, (size_t)len, f) != (size_t)len) {
        fclose(f);
        free(buf);
        fprintf(stderr, "%s: cannot read\n", path);
        return 1;
    }
    fclose(f);

    mh = (const struct mach_header_64 *)buf;
    if (mh->magic != MH_MAGIC_64) {
        fprintf(stderr, "%s: not a 64-bit Mach-O\n", path);
        free(buf);
        return 1;
    }

    sp = getsectbynamefromheader_64(mh, "__TEXT", "__text");
    if (sp == NULL || sp->size == 0 || sp->offset >= (uint32_t)len) {
        fprintf(stderr, "%s: __TEXT,__text not found\n", path);
        free(buf);
        return 1;
    }
    data = getsectiondata(mh, "__TEXT", "__text", &size);
    if (data == NULL || size != sp->size || data != buf + sp->offset) {
        fprintf(stderr, "%s: getsectiondata mismatch\n", path);
        free(buf);
        return 1;
    }
    if (memcmp(data, buf + sp->offset, size) != 0) {
        fprintf(stderr, "%s: section bytes differ\n", path);
        free(buf);
        return 1;
    }

    seg = getsegmentdata((struct mach_header *)mh, "__TEXT", &segsize);
    if (seg == NULL || segsize == 0 || seg != buf) {
        fprintf(stderr, "%s: getsegmentdata __TEXT mismatch\n", path);
        free(buf);
        return 1;
    }

    size = 12345;
    if (getsectiondata(mh, "__TEXT", "__missing", &size) != NULL || size != 0) {
        fprintf(stderr, "%s: missing section should return NULL and size 0\n", path);
        free(buf);
        return 1;
    }
    if (getsectbynamefromheader_64(mh, "__NOPE", "__text") != NULL) {
        fprintf(stderr, "%s: missing segment should return NULL\n", path);
        free(buf);
        return 1;
    }

    free(buf);
    return 0;
}

int main(int argc, char **argv)
{
    int i, fail = 0;

    if (argc < 2) {
        fprintf(stderr, "usage: host_sect mach-o...\n");
        return 2;
    }
    for (i = 1; i < argc; i++)
        fail |= check_file(argv[i]);
    return fail;
}
