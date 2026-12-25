// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors
//
// S04: Boot/include/boot_args.h is the loader's and the test kernel's copy of
// XNU's boot_args. Every field must sit at XNU's offset with XNU's size, or the
// kernel reads the wrong bytes; the compiler checks each with _Static_assert,
// so this file only has to compile. x86_64 is checked against XNU's header
// itself; arm64 is checked against offsets read off pexpert/arm64/boot.h,
// which cannot be included freestanding.
#include <stddef.h>
#include <stdint.h>

#include "boot_args.h"

#if !defined(__aarch64__)
#include "pexpert/i386/boot.h"
#endif

#if defined(__aarch64__)
_Static_assert(sizeof(struct boot_video_a64) == 48, "arm64 Boot_Video size");
_Static_assert(sizeof(struct xnu_boot_args) == 1152, "arm64 boot_args size");
_Static_assert(offsetof(struct xnu_boot_args, Revision) == 0, "Revision");
_Static_assert(offsetof(struct xnu_boot_args, Version) == 2, "Version");
_Static_assert(offsetof(struct xnu_boot_args, virtBase) == 8, "virtBase");
_Static_assert(offsetof(struct xnu_boot_args, physBase) == 16, "physBase");
_Static_assert(offsetof(struct xnu_boot_args, memSize) == 24, "memSize");
_Static_assert(offsetof(struct xnu_boot_args, topOfKernelData) == 32, "topOfKernelData");
_Static_assert(offsetof(struct xnu_boot_args, Video) == 40, "Video");
_Static_assert(offsetof(struct xnu_boot_args, machineType) == 88, "machineType");
_Static_assert(offsetof(struct xnu_boot_args, deviceTreeP) == 96, "deviceTreeP");
_Static_assert(offsetof(struct xnu_boot_args, deviceTreeLength) == 104, "deviceTreeLength");
_Static_assert(offsetof(struct xnu_boot_args, CommandLine) == 108, "CommandLine");
_Static_assert(offsetof(struct xnu_boot_args, bootFlags) == 1136, "bootFlags");
_Static_assert(offsetof(struct xnu_boot_args, memSizeActual) == 1144, "memSizeActual");
_Static_assert(BOOT_ARGS_REVISION == 1, "arm64 kBootArgsRevision is 1");
#else
#define SAME(rv, xnu, field)                                                                       \
    _Static_assert(offsetof(rv, field) == offsetof(xnu, field), #field " offset");                 \
    _Static_assert(sizeof(((rv *)0)->field) == sizeof(((xnu *)0)->field), #field " size")

_Static_assert(sizeof(struct xnu_boot_args) == sizeof(boot_args), "boot_args size");
_Static_assert(sizeof(struct boot_video_v1) == sizeof(Boot_VideoV1), "Boot_VideoV1 size");
_Static_assert(sizeof(struct boot_video) == sizeof(Boot_Video), "Boot_Video size");
_Static_assert(COMMAND_LINE_LENGTH == BOOT_LINE_LENGTH, "BOOT_LINE_LENGTH");
_Static_assert(BOOT_ARGS_VERSION == kBootArgsVersion2, "kBootArgsVersion2");
_Static_assert(BOOT_ARGS_EFIMODE64 == kBootArgsEfiMode64, "kBootArgsEfiMode64");

SAME(struct xnu_boot_args, boot_args, Revision);
SAME(struct xnu_boot_args, boot_args, Version);
SAME(struct xnu_boot_args, boot_args, efiMode);
SAME(struct xnu_boot_args, boot_args, debugMode);
SAME(struct xnu_boot_args, boot_args, flags);
SAME(struct xnu_boot_args, boot_args, CommandLine);
SAME(struct xnu_boot_args, boot_args, MemoryMap);
SAME(struct xnu_boot_args, boot_args, MemoryMapSize);
SAME(struct xnu_boot_args, boot_args, MemoryMapDescriptorSize);
SAME(struct xnu_boot_args, boot_args, MemoryMapDescriptorVersion);
SAME(struct xnu_boot_args, boot_args, VideoV1);
SAME(struct xnu_boot_args, boot_args, deviceTreeP);
SAME(struct xnu_boot_args, boot_args, deviceTreeLength);
SAME(struct xnu_boot_args, boot_args, kaddr);
SAME(struct xnu_boot_args, boot_args, ksize);
SAME(struct xnu_boot_args, boot_args, efiRuntimeServicesPageStart);
SAME(struct xnu_boot_args, boot_args, efiRuntimeServicesPageCount);
SAME(struct xnu_boot_args, boot_args, efiRuntimeServicesVirtualPageStart);
SAME(struct xnu_boot_args, boot_args, efiSystemTable);
SAME(struct xnu_boot_args, boot_args, kslide);
SAME(struct xnu_boot_args, boot_args, performanceDataStart);
SAME(struct xnu_boot_args, boot_args, performanceDataSize);
SAME(struct xnu_boot_args, boot_args, keyStoreDataStart);
SAME(struct xnu_boot_args, boot_args, keyStoreDataSize);
SAME(struct xnu_boot_args, boot_args, bootMemStart);
SAME(struct xnu_boot_args, boot_args, bootMemSize);
SAME(struct xnu_boot_args, boot_args, PhysicalMemorySize);
SAME(struct xnu_boot_args, boot_args, FSBFrequency);
SAME(struct xnu_boot_args, boot_args, pciConfigSpaceBaseAddress);
SAME(struct xnu_boot_args, boot_args, pciConfigSpaceStartBusNumber);
SAME(struct xnu_boot_args, boot_args, pciConfigSpaceEndBusNumber);
SAME(struct xnu_boot_args, boot_args, csrActiveConfig);
SAME(struct xnu_boot_args, boot_args, csrCapabilities);
SAME(struct xnu_boot_args, boot_args, boot_SMC_plimit);
SAME(struct xnu_boot_args, boot_args, bootProgressMeterStart);
SAME(struct xnu_boot_args, boot_args, bootProgressMeterEnd);
SAME(struct xnu_boot_args, boot_args, Video);
SAME(struct xnu_boot_args, boot_args, apfsDataStart);
SAME(struct xnu_boot_args, boot_args, apfsDataSize);
SAME(struct xnu_boot_args, boot_args, KC_hdrs_vaddr);
SAME(struct xnu_boot_args, boot_args, arvRootHashStart);
SAME(struct xnu_boot_args, boot_args, arvRootHashSize);
SAME(struct xnu_boot_args, boot_args, arvManifestStart);
SAME(struct xnu_boot_args, boot_args, arvManifestSize);
SAME(struct xnu_boot_args, boot_args, bsARVRootHashStart);
SAME(struct xnu_boot_args, boot_args, bsARVRootHashSize);
SAME(struct xnu_boot_args, boot_args, bsARVManifestStart);
SAME(struct xnu_boot_args, boot_args, bsARVManifestSize);
SAME(struct xnu_boot_args, boot_args, __reserved4);
SAME(struct boot_video_v1, Boot_VideoV1, v_display);
SAME(struct boot_video_v1, Boot_VideoV1, v_rowBytes);
SAME(struct boot_video_v1, Boot_VideoV1, v_width);
SAME(struct boot_video_v1, Boot_VideoV1, v_height);
SAME(struct boot_video_v1, Boot_VideoV1, v_depth);
SAME(struct boot_video, Boot_Video, v_display);
SAME(struct boot_video, Boot_Video, v_rowBytes);
SAME(struct boot_video, Boot_Video, v_width);
SAME(struct boot_video, Boot_Video, v_height);
SAME(struct boot_video, Boot_Video, v_depth);
SAME(struct boot_video, Boot_Video, v_rotate);
SAME(struct boot_video, Boot_Video, v_resv_byte);
SAME(struct boot_video, Boot_Video, v_resv);
SAME(struct boot_video, Boot_Video, v_baseAddr);

#endif
