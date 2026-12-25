// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// Docs/spec/TargetConditionals.md, statements 2 to 7. The test compiles this
// with -Wundef -Werror, so a macro the header fails to define is an error
// here and not a silent 0.

#include <TargetConditionals.h>
// A second time: the guard holds.
#include <TargetConditionals.h>

#if !TARGET_OS_MAC || !TARGET_OS_OSX
#error "the operating system is macOS"
#endif
#if TARGET_OS_IPHONE || TARGET_OS_IOS || TARGET_OS_MACCATALYST || TARGET_OS_UIKITFORMAC
#error "not iOS"
#endif
#if TARGET_OS_TV || TARGET_OS_WATCH || TARGET_OS_NANO || TARGET_OS_VISION || TARGET_OS_XR
#error "not another Apple device"
#endif
#if TARGET_OS_SIMULATOR || TARGET_IPHONE_SIMULATOR || TARGET_OS_DRIVERKIT || TARGET_OS_EMBEDDED
#error "not a simulator, DriverKit or an embedded system"
#endif
#if TARGET_OS_BRIDGE || TARGET_OS_EXCLAVEKIT || TARGET_OS_EXCLAVECORE
#error "not bridgeOS or an exclave"
#endif
#if TARGET_OS_WIN32 || TARGET_OS_WINDOWS || TARGET_OS_UNIX || TARGET_OS_LINUX || TARGET_OS_UEFI
#error "not another system"
#endif
#if TARGET_OS_BSD || TARGET_OS_ANDROID || TARGET_OS_CYGWIN || TARGET_OS_WASI
#error "not BSD, Android, Cygwin or WASI"
#endif

#if TARGET_CPU_X86_64 + TARGET_CPU_ARM64 != 1
#error "one of the two processors"
#endif
#if defined(__x86_64__) != TARGET_CPU_X86_64
#error "TARGET_CPU_X86_64 follows the compiler"
#endif
#if TARGET_CPU_X86 || TARGET_CPU_ARM || TARGET_CPU_PPC || TARGET_CPU_PPC64
#error "no 32-bit or PowerPC processor"
#endif
#if TARGET_CPU_MIPS || TARGET_CPU_68K || TARGET_CPU_SPARC || TARGET_CPU_ALPHA
#error "no other processor"
#endif

#if !TARGET_RT_LITTLE_ENDIAN || TARGET_RT_BIG_ENDIAN || !TARGET_RT_64_BIT
#error "little-endian and 64-bit"
#endif
#if !TARGET_RT_MAC_MACHO || TARGET_RT_MAC_CFM
#error "Mach-O"
#endif
