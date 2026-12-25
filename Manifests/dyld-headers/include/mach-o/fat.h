/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */
/*
 * Clean-room <mach-o/fat.h>: the universal (fat) Mach-O file header with
 * both the 32-bit and 64-bit arch entries. xnu's header has the 32-bit
 * entry only; dyld's mach_o code reads and writes fat_arch_64. Written from
 * dyld's own sources as described in Docs/spec/mach-o-fat.md.
 */

#ifndef _MACH_O_FAT_H_
#define _MACH_O_FAT_H_

#include <mach/machine.h>
#include <stdint.h>

#define FAT_MAGIC 0xcafebabe
#define FAT_CIGAM 0xbebafeca
#define FAT_MAGIC_64 0xcafebabf
#define FAT_CIGAM_64 0xbfbafeca

struct fat_header {
    uint32_t magic;     /* FAT_MAGIC or FAT_MAGIC_64 */
    uint32_t nfat_arch; /* number of structs that follow */
};

struct fat_arch {
    cpu_type_t cputype;       /* cpu specifier */
    cpu_subtype_t cpusubtype; /* machine specifier */
    uint32_t offset;          /* file offset to this object file */
    uint32_t size;            /* size of this object file */
    uint32_t align;           /* alignment as a power of 2 */
};

struct fat_arch_64 {
    cpu_type_t cputype;       /* cpu specifier */
    cpu_subtype_t cpusubtype; /* machine specifier */
    uint64_t offset;          /* file offset to this object file */
    uint64_t size;            /* size of this object file */
    uint32_t align;           /* alignment as a power of 2 */
    uint32_t reserved;        /* reserved, zero */
};

#endif /* _MACH_O_FAT_H_ */
