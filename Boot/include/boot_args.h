// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors
#ifndef BOOT_ARGS_H
#define BOOT_ARGS_H

#include <stdint.h>

#define BOOT_ARGS_VERSION 2
// S04: the loader fills KC_hdrs_vaddr and the fields after it, so it reports
// the revision that introduced them (pexpert/pexpert/i386/boot.h:127). The
// riscv64 port still reuses the x86_64 layout as a stand-in, at revision 0.
#if defined(__riscv)
#define BOOT_ARGS_REVISION 0
#else
#define BOOT_ARGS_REVISION 1
#endif
#define BOOT_ARGS_EFIMODE64 64
#define COMMAND_LINE_LENGTH 1024
// pexpert/pexpert/i386/boot.h kBootArgsFlagCSRActiveConfig and
// bsd/sys/csr.h CSR_ALLOW_UNAUTHENTICATED_ROOT.
#define BOOT_ARGS_FLAG_CSR_ACTIVE_CONFIG (1u << 3)
#define CSR_ALLOW_UNAUTHENTICATED_ROOT (1u << 11)
// pexpert/pexpert/boot.h: the display code Video.v_display carries. A
// framebuffer the loader got from the firmware's GOP is GRAPHICS_MODE.
#define VIDEO_GRAPHICS_MODE 1

struct boot_video_v1 {
    uint32_t v_baseAddr;
    uint32_t v_display;
    uint32_t v_rowBytes;
    uint32_t v_width;
    uint32_t v_height;
    uint32_t v_depth;
};

struct boot_video {
    uint32_t v_display;
    uint32_t v_rowBytes;
    uint32_t v_width;
    uint32_t v_height;
    uint32_t v_depth;
    uint8_t v_rotate;
    uint8_t v_resv_byte[3];
    uint32_t v_resv[6];
    uint64_t v_baseAddr;
};

#if defined(__aarch64__)
// pexpert/pexpert/arm64/boot.h:24-64. arm64 has no memory map and no kaddr:
// the kernel takes memory from physBase/memSize and its own data area ends at
// topOfKernelData, which the loader must cover with its own loader data.
// Boot_Video here is six 64-bit words, not the x86_64 Boot_VideoV1.
struct boot_video_a64 {
    uint64_t v_baseAddr;
    uint64_t v_display;
    uint64_t v_rowBytes;
    uint64_t v_width;
    uint64_t v_height;
    uint64_t v_depth;
};

struct xnu_boot_args {
    uint16_t Revision;
    uint16_t Version;
    uint64_t virtBase;
    uint64_t physBase;
    uint64_t memSize;
    uint64_t topOfKernelData;
    struct boot_video_a64 Video;
    uint32_t machineType;
    uint64_t deviceTreeP;
    uint32_t deviceTreeLength;
    char CommandLine[COMMAND_LINE_LENGTH];
    uint64_t bootFlags;
    uint64_t memSizeActual;
};
#else
struct xnu_boot_args {
    uint16_t Revision;
    uint16_t Version;
    uint8_t efiMode;
    uint8_t debugMode;
    uint16_t flags;
    char CommandLine[COMMAND_LINE_LENGTH];
    uint32_t MemoryMap;
    uint32_t MemoryMapSize;
    uint32_t MemoryMapDescriptorSize;
    uint32_t MemoryMapDescriptorVersion;
    struct boot_video_v1 VideoV1;
    uint32_t deviceTreeP;
    uint32_t deviceTreeLength;
    uint32_t kaddr;
    uint32_t ksize;
    uint32_t efiRuntimeServicesPageStart;
    uint32_t efiRuntimeServicesPageCount;
    uint64_t efiRuntimeServicesVirtualPageStart;
    uint32_t efiSystemTable;
    uint32_t kslide;
    uint32_t performanceDataStart;
    uint32_t performanceDataSize;
    uint32_t keyStoreDataStart;
    uint32_t keyStoreDataSize;
    uint64_t bootMemStart;
    uint64_t bootMemSize;
    uint64_t PhysicalMemorySize;
    uint64_t FSBFrequency;
    uint64_t pciConfigSpaceBaseAddress;
    uint32_t pciConfigSpaceStartBusNumber;
    uint32_t pciConfigSpaceEndBusNumber;
    uint32_t csrActiveConfig;
    uint32_t csrCapabilities;
    uint32_t boot_SMC_plimit;
    uint16_t bootProgressMeterStart;
    uint16_t bootProgressMeterEnd;
    struct boot_video Video;
    uint32_t apfsDataStart;
    uint32_t apfsDataSize;
    uint64_t KC_hdrs_vaddr;
    uint64_t arvRootHashStart;
    uint64_t arvRootHashSize;
    uint64_t arvManifestStart;
    uint64_t arvManifestSize;
    uint64_t bsARVRootHashStart;
    uint64_t bsARVRootHashSize;
    uint64_t bsARVManifestStart;
    uint64_t bsARVManifestSize;
    uint32_t __reserved4[692];
};

_Static_assert(sizeof(struct xnu_boot_args) == 4096, "boot_args must be 4096 bytes");
#endif

#endif
