// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors
//
// Host-side tests for parse_elf(): every offset and size in the image is
// attacker-shaped input to a loader that copies with no MMU between it and
// firmware memory, so an image whose ranges wrap, overlap or leave what
// boot_args can describe must be refused before alloc_copy() runs.
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "kernelimg.h"

// Big enough for the ELF header and MAX_SEGMENTS + 1 program headers, so the
// segment-limit tests below run at whatever limit kernelimg.h sets.
// An ELF image holds at most the smaller of the parser's program-header cap and
// the loader's segment table.
#define ELF_LIMIT (MAX_ELF_PHDRS < MAX_SEGMENTS ? MAX_ELF_PHDRS : MAX_SEGMENTS)
#define IMAGE_MIN 8192u
#define IMAGE_NEED (64u + (ELF_LIMIT + 1u) * 56u + 0x1000u)
#define IMAGE_SIZE (IMAGE_NEED > IMAGE_MIN ? IMAGE_NEED : IMAGE_MIN)
#define PHDR_OFF 64u
#define PHDR_SIZE 56u
#define PT_LOAD 1u

// The image starts one program header into the buffer, so a phoff that wraps
// to just before the image still points at memory the test owns.
static uint8_t mem[PHDR_SIZE + IMAGE_SIZE];
static uint8_t *const img = mem + PHDR_SIZE;

static void put16(uint8_t *p, uint16_t v)
{
    p[0] = (uint8_t)(v & 0xff);
    p[1] = (uint8_t)(v >> 8);
}

static void put32(uint8_t *p, uint32_t v)
{
    put16(p, (uint16_t)(v & 0xffffu));
    put16(p + 2, (uint16_t)(v >> 16));
}

static void put64(uint8_t *p, uint64_t v)
{
    put32(p, (uint32_t)(v & 0xffffffffu));
    put32(p + 4, (uint32_t)(v >> 32));
}

// build() lays out an ELF64 executable for ELF_MACHINE whose program headers follow the
// ELF header, phnum of them, initially zero; load() fills one as PT_LOAD.
static void build(uint16_t phnum, uint64_t entry)
{
    memset(mem, 0, sizeof(mem));
    img[0] = 0x7f;
    img[1] = 'E';
    img[2] = 'L';
    img[3] = 'F';
    img[4] = 2;
    img[5] = 1;
    img[6] = 1;
    put16(img + 16, 2);
    put16(img + 18, (uint16_t)ELF_MACHINE);
    put32(img + 20, 1);
    put64(img + 24, entry);
    put64(img + 32, PHDR_OFF);
    put16(img + 52, 64);
    put16(img + 54, PHDR_SIZE);
    put16(img + 56, phnum);
}

static void load_vp(uint8_t *ph, uint64_t offset, uint64_t vaddr, uint64_t paddr, uint64_t filesz,
                    uint64_t memsz)
{
    put32(ph + 0, PT_LOAD);
    put32(ph + 4, 7);
    put64(ph + 8, offset);
    put64(ph + 16, vaddr);
    put64(ph + 24, paddr);
    put64(ph + 32, filesz);
    put64(ph + 40, memsz);
    put64(ph + 48, 0x1000);
}

static void load_at(uint8_t *ph, uint64_t offset, uint64_t paddr, uint64_t filesz, uint64_t memsz)
{
    load_vp(ph, offset, paddr, paddr, filesz, memsz);
}

static void load(uint16_t i, uint64_t offset, uint64_t paddr, uint64_t filesz, uint64_t memsz)
{
    load_at(img + PHDR_OFF + (size_t)i * PHDR_SIZE, offset, paddr, filesz, memsz);
}

static int parse(struct kernel_image *image)
{
    memset(image, 0, sizeof(*image));
    return parse_elf(img, IMAGE_SIZE, image);
}

static int passed;
static int failed;

static void check(int cond, const char *name)
{
    if (cond) {
        passed++;
        printf("ok: %s\n", name);
    }
    else {
        failed++;
        printf("FAIL: %s\n", name);
    }
}

int main(void)
{
    struct kernel_image image;

    // The control: two adjacent segments, the shape of the x86_64 test kernel.
    build(2, 0x100000);
    load(0, 0x1000, 0x100000, 0x800, 0x1000);
    load(1, 0x1800, 0x101000, 0x800, 0x2000);
    check(parse(&image) == 0 && image.segment_count == 2 && image.base_paddr == 0x100000 &&
              image.end_paddr == 0x103000,
          "a valid ELF is accepted and spans both segments");

    // phoff + phnum * phentsize wraps to 0 and passed the old bound, after
    // which the parser read a program header from before the image.
    build(1, 0x100000);
    put64(img + 32, 0ull - PHDR_SIZE);
    load_at(mem, 0x1000, 0x100000, 0x1000, 0x1000);
    check(parse(&image) < 0, "a program header table whose end wraps is refused");

    // p_offset + p_filesz wraps to 0x100: the copy would read 2^64 - 0x100
    // bytes past the start of the file buffer.
    build(1, 0x100000);
    load(0, 0xffffffffffffff00ull, 0x100000, 0x200, 0x1000);
    check(parse(&image) < 0, "a segment whose file range wraps is refused");

    // The second segment's end wraps past 2^64; the old maximum ignored it, so
    // the image passed with a segment that alloc_copy() would clear from
    // 0xfffffffffffff000 on.
    build(2, 0x100000);
    load(0, 0x1000, 0x100000, 0x1000, 0x1000);
    load(1, 0x1000, 0xfffffffffffff000ull, 0x1000, 0x2000);
    check(parse(&image) < 0, "a segment whose memory range wraps is refused");

    // Segments 0x800 apart but 0x1000 long: the second copy overwrites the
    // first.
    build(2, 0x100000);
    load(0, 0x1000, 0x100000, 0x1000, 0x1000);
    load(1, 0x1000, 0x100800, 0x800, 0x1000);
    check(parse(&image) < 0, "overlapping segments are refused");

    // S04 places the x86_64 kernel below 4 GB for boot_args' 32-bit fields;
    // it states no such limit for arm64 or riscv64.
    build(1, 0xfffff000ull);
    load(0, 0x1000, 0xfffff000ull, 0x1000, 0x2000);
    if (ELF_BELOW_4G)
        check(parse(&image) < 0, "x86_64: a segment that ends above 4 GB is refused");
    else
        check(parse(&image) == 0 && image.end_paddr == 0x100001000ull,
              "arm64/riscv64: a segment that ends above 4 GB is accepted");

    build(1, 0xfffff000ull);
    load(0, 0x1000, 0xfffff000ull, 0x1000, 0x1000);
    check(parse(&image) == 0 && image.end_paddr == PHYS_LIMIT_32,
          "a segment that ends exactly at 4 GB is accepted");

    // ELF test kernels link VA = PA. The old check compared the (virtual)
    // entry with the physical range: here VA 0x101000 lands mid-image at PA
    // 0x101000, so the loader would have jumped 4 KB into the code.
    build(1, 0x101000);
    load_vp(img + PHDR_OFF, 0x1000, 0x101000, 0x100000, 0x1000, 0x2000);
    check(parse(&image) < 0,
          "a segment whose physical address differs from its virtual one is refused");

    build(1, 0x100000);
    load_vp(img + PHDR_OFF, 0x1000, 0x100000, 0, 0x1000, 0x1000);
    check(parse(&image) == 0 && image.segments[0].paddr == 0x100000,
          "a segment with p_paddr 0 loads at its virtual address");

    // The entry must be in bytes the file supplies: the old check took any
    // address between the lowest and highest segment.
    build(1, 0x100900);
    load(0, 0x1000, 0x100000, 0x800, 0x1000);
    check(parse(&image) < 0, "an entry in a segment's zero-filled tail is refused");

    build(2, 0x150000);
    load(0, 0x1000, 0x100000, 0x1000, 0x1000);
    load(1, 0x1000, 0x200000, 0x1000, 0x1000);
    check(parse(&image) < 0, "an entry in the gap between two segments is refused");

    build(2, 0x200010);
    load(0, 0x1000, 0x100000, 0x1000, 0x1000);
    load(1, 0x1000, 0x200000, 0x1000, 0x1000);
    check(parse(&image) == 0 && image.entry_paddr == 0x200010,
          "an entry in the second segment is accepted");

    // ET_DYN (3) needs relocating, which this loader does not do.
    build(1, 0x100000);
    load(0, 0x1000, 0x100000, 0x800, 0x1000);
    put16(img + 16, 3);
    check(parse(&image) < 0, "an ELF that is not ET_EXEC is refused");

    // The header's program-header shape: fewer than 56 bytes per entry would
    // make each read overrun into the next, and more than 128 entries is
    // more than any kernel this loader boots carries.
    build(1, 0x100000);
    load(0, 0x1000, 0x100000, 0x800, 0x1000);
    put16(img + 54, 48);
    check(parse(&image) < 0, "a phentsize below 56 is refused");
    build(129, 0x100000);
    load(0, 0x1000, 0x100000, 0x800, 0x1000);
    check(parse(&image) < 0, "more than 128 program headers are refused");

    // p_filesz > p_memsz: the copy would write file bytes past the segment.
    build(1, 0x100000);
    load(0, 0x1000, 0x100000, 0x800, 0x400);
    check(parse(&image) < 0, "a segment larger in the file than in memory is refused");

    // An ELF image may carry ELF_LIMIT PT_LOAD segments; one more PT_LOAD must be refused,
    // not written past it. The spare entry after the image only keeps a broken
    // parser from corrupting the test's stack.
    {
        static struct {
            struct kernel_image image;
            struct image_segment spare[2];
        } wide;
        build(ELF_LIMIT, 0x100000);
        for (uint16_t i = 0; i < ELF_LIMIT; i++)
            load(i, 0x1000, 0x100000 + (uint64_t)i * 0x1000, 0x10, 0x1000);
        memset(&wide, 0, sizeof(wide));
        check(parse_elf(img, IMAGE_SIZE, &wide.image) == 0 && wide.image.segment_count == ELF_LIMIT,
              "ELF_LIMIT PT_LOAD segments are accepted");
        build(ELF_LIMIT + 1, 0x100000);
        for (uint16_t i = 0; i < ELF_LIMIT + 1; i++)
            load(i, 0x1000, 0x100000 + (uint64_t)i * 0x1000, 0x10, 0x1000);
        memset(&wide, 0, sizeof(wide));
        check(parse_elf(img, IMAGE_SIZE, &wide.image) < 0, "one PT_LOAD past ELF_LIMIT is refused");
    }

    // boot_args_range(): what main.c writes into boot_args' 32-bit fields.
    uint32_t kaddr = 0, ksize = 0;
    memset(&image, 0, sizeof(image));
    image.base_paddr = 0x100000;
    image.end_paddr = PHYS_LIMIT_32;
    check(boot_args_range(&image, &kaddr, &ksize) == 0 && kaddr == 0x100000 && ksize == 0xfff00000u,
          "boot_args: an image ending exactly at 4 GB above base 1 MB fits");
    image.base_paddr = 0;
    check(boot_args_range(&image, &kaddr, &ksize) < 0,
          "boot_args: a 4 GB span from base 0 is refused (ksize would be 0)");
    image.base_paddr = PHYS_LIMIT_32;
    image.end_paddr = PHYS_LIMIT_32 + 0x1000;
    check(boot_args_range(&image, &kaddr, &ksize) < 0, "boot_args: a base at 4 GB is refused");

    // phys32(): the efiSystemTable field is 32 bits.
    uint32_t table = 0;
    check(phys32(0xffffffffull, &table) == 0 && table == 0xffffffffu,
          "boot_args: a system table just below 4 GB fits");
    check(phys32(PHYS_LIMIT_32, &table) < 0, "boot_args: a system table at 4 GB is refused");

    printf("elf parse tests (e_machine %u): %d passed, %d failed\n", (unsigned)ELF_MACHINE, passed,
           failed);
    return failed == 0 ? 0 : 1;
}
