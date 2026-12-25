/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */
/*
 * Clean-room declarations for libmacho (Docs/spec/libmacho.md, ADR-148).
 * Apple's open-source cctools header include/mach-o/arch.h declares this API;
 * the implementation here is our own.
 */
#ifndef MACH_O_ARCH_H
#define MACH_O_ARCH_H

#include <architecture/byte_order.h>
#include <mach-o/fat.h>
#include <mach-o/loader.h>
#include <mach/machine.h>
#include <stdint.h>

struct NXArchInfo {
    const char *name;
    cpu_type_t cputype;
    cpu_subtype_t cpusubtype;
    enum NXByteOrder byteorder;
    const char *description;
};
typedef struct NXArchInfo NXArchInfo;

const NXArchInfo *NXGetAllArchInfos(void);
const NXArchInfo *NXGetLocalArchInfo(void);
const NXArchInfo *NXGetArchInfoFromName(const char *name);
const NXArchInfo *NXGetArchInfoFromCpuType(cpu_type_t cputype, cpu_subtype_t cpusubtype);
void NXFreeArchInfo(const NXArchInfo *x);
struct fat_arch *NXFindBestFatArch(cpu_type_t cputype, cpu_subtype_t cpusubtype,
                                   struct fat_arch *fat_archs, uint32_t nfat_archs);
cpu_subtype_t NXCombineCpuSubtypes(cpu_type_t cputype, cpu_subtype_t cpusubtype1,
                                   cpu_subtype_t cpusubtype2);

#endif
