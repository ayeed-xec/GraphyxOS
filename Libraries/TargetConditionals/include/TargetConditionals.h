/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * What the code is being compiled for, as macros that are 0 or 1.
 * Docs/spec/TargetConditionals.md is the specification; the numbers below are
 * its statements. Preprocessor directives only, so that assembly can include
 * this file.
 */

#ifndef __TARGETCONDITIONALS__
#define __TARGETCONDITIONALS__

/*
 * The operating system (3, 4). clang defines these for a Darwin target and
 * says so; they are ours to define only when it has not.
 */
#if !defined(__has_extension) || !__has_extension(define_target_os_macros)
#define TARGET_OS_MAC 1
#define TARGET_OS_OSX 1
#define TARGET_OS_IPHONE 0
#define TARGET_OS_IOS 0
#define TARGET_OS_MACCATALYST 0
#define TARGET_OS_UIKITFORMAC 0
#define TARGET_OS_TV 0
#define TARGET_OS_WATCH 0
#define TARGET_OS_NANO 0
#define TARGET_OS_VISION 0
#define TARGET_OS_SIMULATOR 0
#define TARGET_OS_DRIVERKIT 0
#define TARGET_OS_EMBEDDED 0
#define TARGET_IPHONE_SIMULATOR 0
#define TARGET_OS_WIN32 0
#define TARGET_OS_WINDOWS 0
#define TARGET_OS_UNIX 0
#define TARGET_OS_LINUX 0
#endif

/* The operating systems clang has no macro for (5). */
#define TARGET_OS_UEFI 0
#define TARGET_OS_BRIDGE 0
#define TARGET_OS_XR 0
#define TARGET_OS_EXCLAVEKIT 0
#define TARGET_OS_EXCLAVECORE 0

/* The systems swift-corelibs headers test; clang defines none of them. */
#define TARGET_OS_BSD 0
#define TARGET_OS_ANDROID 0
#define TARGET_OS_CYGWIN 0
#define TARGET_OS_WASI 0

/* The processor (6). */
#if defined(__x86_64__)
#define TARGET_CPU_X86_64 1
#define TARGET_CPU_ARM64 0
#elif defined(__arm64__) || defined(__aarch64__)
#define TARGET_CPU_X86_64 0
#define TARGET_CPU_ARM64 1
#else
#error "TargetConditionals.h: GRAPHYX is built for x86_64 and arm64"
#endif
#define TARGET_CPU_X86 0
#define TARGET_CPU_ARM 0
#define TARGET_CPU_PPC 0
#define TARGET_CPU_PPC64 0
#define TARGET_CPU_MIPS 0
#define TARGET_CPU_68K 0
#define TARGET_CPU_SPARC 0
#define TARGET_CPU_ALPHA 0

/* The runtime (7). */
#if !defined(__LITTLE_ENDIAN__) || !defined(__LP64__)
#error "TargetConditionals.h: a GRAPHYX target is little-endian and LP64"
#endif
#define TARGET_RT_LITTLE_ENDIAN 1
#define TARGET_RT_BIG_ENDIAN 0
#define TARGET_RT_64_BIT 1
#define TARGET_RT_MAC_MACHO 1
#define TARGET_RT_MAC_CFM 0

#endif /* __TARGETCONDITIONALS__ */
