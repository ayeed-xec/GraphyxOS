/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */
/*
 * SDK <mach-o/loader.h>: the pinned xnu loader.h (staged as
 * <mach-o/loader_xnu.h>) plus the platform and tool numbers dyld's
 * mach_o/Platform.cpp and mach_o/UnsafeHeader.cpp use that newer
 * cctools loader.h files define. Written from the published cctools
 * header as described in Docs/spec/mach-o-sdk-compat.md.
 */

#ifndef _MACHO_LOADER_OVERLAY_H_
#define _MACHO_LOADER_OVERLAY_H_

#include <mach-o/loader_xnu.h>

#ifndef PLATFORM_UNKNOWN
#define PLATFORM_UNKNOWN 0
#endif

#ifndef PLATFORM_FIRMWARE
#define PLATFORM_FIRMWARE 13
#endif

#ifndef PLATFORM_SEPOS
#define PLATFORM_SEPOS 14
#endif

#ifndef PLATFORM_VISIONOS
#define PLATFORM_VISIONOS 11
#endif

#ifndef PLATFORM_VISIONOSSIMULATOR
#define PLATFORM_VISIONOSSIMULATOR 12
#endif

#ifndef PLATFORM_IOSMAC
#define PLATFORM_IOSMAC PLATFORM_MACCATALYST
#endif

#ifndef TOOL_CLANG
#define TOOL_CLANG 1
#endif

#ifndef TOOL_SWIFT
#define TOOL_SWIFT 2
#endif

#ifndef TOOL_LD
#define TOOL_LD 3
#endif

#ifndef TOOL_LLD
#define TOOL_LLD 4
#endif

#endif /* _MACHO_LOADER_OVERLAY_H_ */
