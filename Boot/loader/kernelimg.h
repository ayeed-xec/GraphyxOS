// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors
#ifndef LOADER_KERNELIMG_H
#define LOADER_KERNELIMG_H

#include <stdint.h>

#define MAX_SEGMENTS 256
// parse_elf() refuses an ELF image with more program headers than this.
#define MAX_ELF_PHDRS 128

// boot_args holds kaddr and ksize in 32-bit fields, and S04 places the x86_64
// kernel below 4 GB: an image the parsers bound for that ends at or below this
// physical address.
#define PHYS_LIMIT_32 0x100000000ull

// S04's VA-to-PA rule: PA = VA - base, bounded below 4 GB. The bases are the
// kernels' VM_MIN_KERNEL_ADDRESS (osfmk/mach/i386/vm_param.h and
// osfmk/mach/arm/vm_param.h); the arithmetic lives here so the host test can
// check both architectures on either host.
#define KERNEL_BASE_X86_64 0xffffff8000000000ull
// arm64 (design-arm64-board.md D-8): VM_MIN_KERNEL_ADDRESS maps to 0x60000000,
// 512 MiB into QEMU virt's RAM (which starts at 0x40000000), past what AAVMF
// allocates for itself low in RAM and below what it keeps at the top. It is a
// multiple of the 32 MiB L2 block, so the kernel's link address
// 0xfffffe0007004000 lands at 0x67004000 and VA and PA stay congruent modulo
// the block, as start.s's bootstrap mapping needs.
#define KERNEL_VMIN_ARM64 0xfffffe0000000000ull
#define KERNEL_PHYS_ARM64 0x60000000ull
#define KERNEL_BASE_ARM64 (KERNEL_VMIN_ARM64 - KERNEL_PHYS_ARM64)

// 0 on success, -1 when [vaddr, vaddr + size) breaks the rule.
static inline int kernel_slide(uint64_t vaddr, uint64_t size, uint64_t base, uint64_t *paddr)
{
    if (vaddr < base)
        return -1;
    uint64_t pa = vaddr - base;
    if (pa >= PHYS_LIMIT_32 || size > PHYS_LIMIT_32 - pa)
        return -1;
    *paddr = pa;
    return 0;
}

// The ELF test kernel's e_machine, and whether its image must end at or below
// 4 GB, which S04 states for x86_64 only. The host test overrides both to
// check the other architectures' rules.
static inline int arm64_phys(uint64_t vaddr, uint64_t size, uint64_t *paddr)
{
    if (vaddr < KERNEL_VMIN_ARM64)
        return -1;
    return kernel_slide(vaddr, size, KERNEL_BASE_ARM64, paddr);
}

#ifndef ELF_MACHINE
#if defined(__x86_64__)
#define ELF_MACHINE 62u
#elif defined(__riscv)
#define ELF_MACHINE 243u
#else
#define ELF_MACHINE 183u
#endif
#endif
#ifndef ELF_BELOW_4G
#if defined(__x86_64__)
#define ELF_BELOW_4G 1
#else
#define ELF_BELOW_4G 0
#endif
#endif

// mach-o/loader.h: the header fields this loader checks and the cputype of the
// image it can run. The host-side parser test uses the same constants.
#define MACHO_FILETYPE_EXEC 2u
// A kernel collection (S04, WP1.10): one file whose members are whole Mach-O
// images, the kernel found through its LC_FILESET_ENTRY id.
#define MACHO_FILETYPE_FILESET 0xcu
#if defined(__x86_64__)
#define MACHO_CPU_HOST 0x01000007u
#elif defined(__riscv)
#define MACHO_CPU_HOST 0u
#else
#define MACHO_CPU_HOST 0x0100000cu
#endif

enum kernel_kind { KERNEL_ELF = 1, KERNEL_MACHO = 2 };

struct image_segment {
    uint64_t paddr;
    uint64_t file_offset;
    uint64_t file_size;
    uint64_t mem_size;
};

struct kernel_image {
    int kind;
    // Set when the kernel came out of a collection's fileset entry, so the
    // loader can say which path it took.
    int from_fileset;
    // Kexts the collection carried next to the kernel.
    uint32_t fileset_kexts;
    // Members of the collection, the kernel included, and the physical
    // address of its MH_FILESET header (boot_args KC_hdrs_vaddr).
    uint32_t fileset_members;
    uint64_t kc_hdrs_paddr;
    // Top-level __PRELINK_INFO and __LINKEDIT regions of the collection.
    uint64_t prelink_paddr;
    uint64_t prelink_size;
    uint64_t linkedit_paddr;
    uint64_t linkedit_size;
    uint64_t entry_paddr;
    uint64_t base_paddr;
    uint64_t base_vaddr;
    uint64_t end_paddr;
    // The kernel's own relocation records (LC_DYSYMTAB's local ones), by
    // which the loader moves it (slide.h): where they are in the file, how
    // many, and the address their places count from. can_slide says that the
    // whole image can run at another address, and slide where it has been
    // moved to: base_vaddr stays the address the image was linked for.
    uint64_t records_offset;
    uint32_t records_count;
    uint64_t records_base;
    int can_slide;
    uint64_t slide;
    uint32_t segment_count;
    struct image_segment segments[MAX_SEGMENTS];
};

int parse_elf(const uint8_t *data, uint64_t size, struct kernel_image *image);
int parse_macho(const uint8_t *data, uint64_t size, struct kernel_image *image);

// A physical address boot_args can carry in a 32-bit field, or -1.
static inline int phys32(uint64_t pa, uint32_t *out)
{
    if (pa > UINT32_MAX)
        return -1;
    *out = (uint32_t)pa;
    return 0;
}

// The kaddr and ksize that boot_args reports for the image, or -1 when the
// 32-bit fields cannot hold them: a base at or above 4 GB, or a span of 4 GB
// or more (base 0 and end exactly 4 GB would otherwise give ksize 0).
static inline int boot_args_range(const struct kernel_image *image, uint32_t *kaddr,
                                  uint32_t *ksize)
{
    if (image->base_paddr > UINT32_MAX || image->end_paddr < image->base_paddr ||
        image->end_paddr - image->base_paddr > UINT32_MAX)
        return -1;
    *kaddr = (uint32_t)image->base_paddr;
    *ksize = (uint32_t)(image->end_paddr - image->base_paddr);
    return 0;
}

#endif
