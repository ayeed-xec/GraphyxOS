// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

/*
 * The part of the Mach-O file format the xnu setup tools read and write:
 * constants and field offsets, written from the public format description
 * (Kernel/xnu/EXTERNAL_HEADERS/mach-o/loader.h and nlist.h hold the same
 * numbers). Fields are read and written through byte accessors, so nothing
 * here depends on the host's byte order, alignment or structure layout.
 */

#ifndef XNU_SETUP_MACHO_H
#define XNU_SETUP_MACHO_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define MH_MAGIC 0xfeedfaceu
#define MH_CIGAM 0xcefaedfeu
#define MH_MAGIC_64 0xfeedfacfu
#define MH_CIGAM_64 0xcffaedfeu

#define MH_KEXT_BUNDLE 0xbu
#define MH_INCRLINK 0x2u

#define CPU_ARCH_ABI64 0x01000000u
#define CPU_TYPE_X86_64 0x01000007u
#define CPU_TYPE_ARM 12u
#define CPU_TYPE_ARM64 0x0100000cu

#define LC_SEGMENT 0x1u
#define LC_SYMTAB 0x2u
#define LC_SEGMENT_64 0x19u
#define LC_UUID 0x1bu

#define SG_NORELOC 0x4u
#define VM_PROT_READ 0x1u
#define S_ATTR_DEBUG 0x02000000u

#define N_EXT 0x01u
#define N_UNDF 0x0u
#define N_INDR 0xau
#define N_DESC_DISCARDED 0x0020u

/* Sizes of the fixed structures. */
enum {
    MACH_HEADER_SIZE = 28,
    MACH_HEADER_64_SIZE = 32,
    LOAD_COMMAND_SIZE = 8,
    SEGMENT_COMMAND_SIZE = 56,
    SEGMENT_COMMAND_64_SIZE = 72,
    SECTION_SIZE = 68,
    SECTION_64_SIZE = 80,
    SYMTAB_COMMAND_SIZE = 24,
    UUID_COMMAND_SIZE = 24,
    NLIST_SIZE = 12,
    NLIST_64_SIZE = 16,
    SEGNAME_SIZE = 16,
};

/* Offsets inside those structures. */
enum {
    MH_NCMDS = 16,
    MH_SIZEOFCMDS = 20,
    SEG_NSECTS = 48,   /* struct segment_command */
    SEG64_NSECTS = 64, /* struct segment_command_64 */
    SECT_SEGNAME = 16, /* both section structures: after sectname[16] */
    SECT_FLAGS = 56,   /* struct section */
    SECT64_FLAGS = 64, /* struct section_64 */
    UUID_COMMAND_UUID = 8,
};

static inline uint32_t get32(const uint8_t *p, bool swap)
{
    /* swap is relative to little-endian: a "cigam" file on a little-endian
     * reader, which is to say a big-endian file. */
    if (swap) {
        return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | p[3];
    }
    return ((uint32_t)p[3] << 24) | ((uint32_t)p[2] << 16) | ((uint32_t)p[1] << 8) | p[0];
}

static inline void put16le(uint8_t *p, uint16_t v)
{
    p[0] = (uint8_t)v;
    p[1] = (uint8_t)(v >> 8);
}

static inline void put32le(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)v;
    p[1] = (uint8_t)(v >> 8);
    p[2] = (uint8_t)(v >> 16);
    p[3] = (uint8_t)(v >> 24);
}

static inline void put64le(uint8_t *p, uint64_t v)
{
    put32le(p, (uint32_t)v);
    put32le(p + 4, (uint32_t)(v >> 32));
}

#endif
