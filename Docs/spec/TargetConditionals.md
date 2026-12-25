<!-- SPDX-License-Identifier: BSD-2-Clause -->
<!-- Copyright (c) 2026 The GRAPHYX Authors -->

# libSystem headers: TargetConditionals.h

`<TargetConditionals.h>` tells C-family code what it is being compiled for, as macros
that are 0 or 1. Almost every header and source of the libSystem projects includes it,
and no project of the macOS 26.5 source release provides it: the trees pinned in
`VENDORS` include it and none contains it (CoreFoundation carries a file of that name
marked "For CF on Linux ONLY", which says the target is Linux). This spec covers the
header `Libraries/TargetConditionals` installs as `usr/include/TargetConditionals.h`.

## Sources

| Id | Source |
|---|---|
| O1 | The Apple open-source trees pinned in `VENDORS`: every `TARGET_*` macro their code tests, and how it tests it. Counted with `grep -rhoE '\bTARGET_(OS\|CPU\|RT\|IPHONE\|ABI)_[A-Z0-9_]+\b'` over `Libraries`, `Frameworks`, `Services`, `Commands` and xnu's `bsd`, `osfmk`, `libkern`, `libsyscall`, and with the same expression after `ifdef`, `ifndef` and `defined` |
| C1 | clang 21.1.6, the compiler of this tree: `clang --target=<arch>-graphyx-macosx26.5 -dM -E -x c /dev/null`, and the same with `-fno-define-target-os-macros` |

## Behavior

1. The header holds preprocessor directives and comments only, so C, C++, Objective-C
   and preprocessed assembly can all include it. (O1: it is included from all four.)
2. Every macro it promises is defined, to the literal `0` or `1`. Code tests them with
   `#if NAME` in all but a handful of places, and each of those is
   `defined(NAME) && NAME` or an `#ifndef NAME` that supplies a 0; both forms work when
   the macro is defined. (O1)
3. GRAPHYX runs programs built for macOS and builds its own user space as macOS code,
   so the operating system macros say macOS on both architectures: `TARGET_OS_MAC` and
   `TARGET_OS_OSX` are 1 and every other one is 0. (C1 for the triple; ADR-03 for why
   the triple is a macOS one)
4. clang defines these itself for a Darwin target, and reports that with
   `__has_extension(define_target_os_macros)`: `TARGET_OS_MAC`, `TARGET_OS_OSX`,
   `TARGET_OS_IPHONE`, `TARGET_OS_IOS`, `TARGET_OS_MACCATALYST`,
   `TARGET_OS_UIKITFORMAC`, `TARGET_OS_TV`, `TARGET_OS_WATCH`, `TARGET_OS_NANO`,
   `TARGET_OS_VISION`, `TARGET_OS_SIMULATOR`, `TARGET_OS_DRIVERKIT`,
   `TARGET_OS_EMBEDDED`, `TARGET_IPHONE_SIMULATOR`, `TARGET_OS_WIN32`,
   `TARGET_OS_WINDOWS`, `TARGET_OS_UNIX`, `TARGET_OS_LINUX`, `TARGET_OS_UEFI`. The
   header defines the same nineteen, to the values of statement 3, only when the
   compiler does not (`-fno-define-target-os-macros`, or a compiler without the
   extension). Defining one the compiler has defined is an error under `-Werror`. (C1)
5. The header always defines the operating system macros the sources test and clang
   does not define, all 0: `TARGET_OS_UEFI`, `TARGET_OS_BRIDGE`, `TARGET_OS_XR`, `TARGET_OS_EXCLAVEKIT`,
   `TARGET_OS_EXCLAVECORE`, `TARGET_OS_BSD`, `TARGET_OS_ANDROID`, `TARGET_OS_CYGWIN`,
   `TARGET_OS_WASI`. Each is tested with `#if` in at least one file that does
   not supply its own 0: the BSD, Android, Cygwin and WASI names by the
   swift-corelibs CoreFoundation headers, the others by GRAPHYX sources. (O1, C1)
6. Processor macros follow the compiler: `TARGET_CPU_X86_64` is 1 when `__x86_64__` is
   defined, `TARGET_CPU_ARM64` is 1 when `__arm64__` or `__aarch64__` is, and the other
   of the two is 0. `TARGET_CPU_X86`, `TARGET_CPU_ARM`, `TARGET_CPU_PPC`,
   `TARGET_CPU_PPC64`, `TARGET_CPU_MIPS`, `TARGET_CPU_68K`, `TARGET_CPU_SPARC` and
   `TARGET_CPU_ALPHA` are 0. Any other processor is an `#error`: GRAPHYX has these two
   Mach-O targets (ADR-03 holds riscv64 back). (O1 for the names tested, C1)
7. Runtime macros: `TARGET_RT_LITTLE_ENDIAN` 1, `TARGET_RT_BIG_ENDIAN` 0,
   `TARGET_RT_64_BIT` 1, `TARGET_RT_MAC_MACHO` 1, `TARGET_RT_MAC_CFM` 0. Both targets
   are little-endian LP64 and Mach-O; the header checks `__LITTLE_ENDIAN__` and
   `__LP64__` and stops with `#error` if either is missing. (O1, C1)
8. The include guard is `__TARGETCONDITIONALS__`, the name CoreFoundation's own file
   uses, so the two cannot both take effect in one translation unit. (O1)

## State and formats

None: the header has no declarations and no state.

## Tests

`Tests/userland/sdk-headers` compiles a probe for both targets, with the compiler's own
macros and with `-fno-define-target-os-macros`, under `-Werror -Wundef`, that checks
statements 2 to 7 with `#if` and `#error`.

## Open points

- Names the sources test that this header leaves undefined, because the file that
  tests them supplies its own definition first: `TARGET_OS_FREEBSD`,
  `TARGET_OS_SOLARIS`, `TARGET_OS_PALM`, `TARGET_OS_WINDOWS_CE`, `TARGET_RT_BYTE_ORDER`
  and its two values (mDNSResponder's `CommonServices.h`), `TARGET_CPU_ARM64E` (a Libc
  test), `TARGET_DARWINOS` (Security, always behind `defined`).
- arm64e (pointer authentication) is not a GRAPHYX target. When it becomes one,
  statement 6 needs a decision on `TARGET_CPU_ARM64` for it.
- Not verified: that a macOS SDK's header defines exactly this set. No macOS SDK is in
  the tree (ADR-13), so the set is what the open sources need, not a copy of Apple's.
