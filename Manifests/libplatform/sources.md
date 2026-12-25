<!-- SPDX-License-Identifier: BSD-2-Clause -->
<!-- Copyright (c) 2026 The GRAPHYX Authors -->

# libplatform source coverage

Pinned tree: `Libraries/libplatform` (libplatform-375.120.2, commit
`b7ed7cf5cf7dd12b98672435db2225a860f199d8`). Apple publishes no Xcode project
for libplatform; the xcconfigs (`libplatform.xcconfig`, `perarch.xcconfig`,
`os.xcconfig`, `atomics.xcconfig`) name the static libraries
`PLATFORM_LIBRARIES = libsimple libatomics libcachecontrol libos libsetjmp
libstring libucontext libtimingsafe`, and each library's sources are the
architecture directories selected by `perarch.xcconfig` under `src/`.

Targets built: `x86_64-graphyx` and `arm64-graphyx` (ADR-97).

## Built for both targets

| Group | Source files |
|---|---|
| libos | `src/os/alloc_once.c`, `src/os/atomic.c`, `src/os/lock.c`, `src/os/script_config.c`, `src/os/security_config.c`, `src/os/semaphore.c` |
| initialiser | `src/init.c`, `src/force_libplatform_to_build.c` |
| libsimple | `src/simple/asl.c`, `src/simple/getenv.c`, `src/simple/log_simple.c`, `src/simple/string_io.c` |
| libatomics | `src/atomics/init.c` |
| libcachecontrol | `src/cachecontrol/generic/cache.c` |
| libsetjmp | `src/setjmp/generic/setjmperr.c`, `src/setjmp/generic/sigaction.c`, `src/setjmp/generic/sigtramp.c` |
| libucontext | `src/ucontext/generic/getmcontext.c`, `src/ucontext/generic/makecontext.c`, `src/ucontext/generic/setcontext.c`, `src/ucontext/generic/swapcontext.c` |
| libstring | all 19 files in `src/string/generic/` (`bzero`, `ffsll`, `flsll`, `memccpy`, `memchr`, `memcmp`, `memcmp_zero`, `memmove`, `memset_pattern`, `strchr`, `strcmp`, `strcpy`, `strlcat`, `strlcpy`, `strlen`, `strncmp`, `strncpy`, `strnlen`, `strstr`), compiled with `VARIANT_STATIC=1` as in Apple's static variant (ADR-106) |

## Per-target sources

| Group | x86_64-graphyx | arm64-graphyx |
|---|---|---|
| libatomics | `src/atomics/x86_64/OSAtomic.s`, `src/atomics/x86_64/OSAtomicFifo.c`, `src/atomics/x86_64/pfz.s` | `src/atomics/arm64/OSAtomic.c` |
| libcachecontrol | `src/cachecontrol/x86_64/cache.s` | `src/cachecontrol/arm64/cache.s` |
| libsetjmp | `src/setjmp/x86_64/_setjmp.s`, `src/setjmp/x86_64/_sigtramp.s`, `src/setjmp/x86_64/setjmp.s` | `src/setjmp/arm64/setjmp.s` |
| libucontext | `src/ucontext/x86_64/_ctx_start.s`, `src/ucontext/x86_64/_setcontext.s`, `src/ucontext/x86_64/getcontext.s` | `src/ucontext/arm64/_ctx_start.s`, `src/ucontext/arm64/_setcontext.s`, `src/ucontext/arm64/getcontext.s`, `src/ucontext/arm64/mcontext.c` |
| libtimingsafe | `src/timingsafe/x86_64/timingsafe.c` | `src/timingsafe/arm64/timingsafe.c` |
| generated headers | `architecture/i386/asm_help.h`, `architecture/i386/reg_help.h` staged from `Kernel/xnu/EXTERNAL_HEADERS/architecture/i386/` | `architecture/arm/asm_help.h` from the `architecture` component (ours, ADR-93) |

## Sources in the pinned tree not built, and why

| Source | Reason |
|---|---|
| `src/atomics/common/MKGetTimeBaseInfo.c` | Its entire body is `#if defined(i386) || defined(__arm__)`; it builds empty on both GRAPHYX targets (16-bit base-time helper for 32-bit systems) |
| `src/atomics/i386/OSAtomic.s`, `src/atomics/i386/pfz.s`, `src/cachecontrol/i386/cache.s`, `src/cachecontrol/arm/cache.s` | 32-bit i386/arm architectures; GRAPHYX targets only x86_64 and arm64 (ADR-97) |
| `src/setjmp/arm/_longjmp.s`, `src/setjmp/arm/_setjmp.s`, `src/setjmp/arm/longjmp.s`, `src/setjmp/arm/setjmp.s`, `src/setjmp/i386/_setjmp.s`, `src/setjmp/i386/_sigtramp.s`, `src/setjmp/i386/setjmp.s`, `src/ucontext/i386/_ctx_start.s`, `src/ucontext/i386/_setcontext.s`, `src/ucontext/i386/getcontext.s` | 32-bit i386/arm setjmp and i386 ucontext assembly; GRAPHYX targets only x86_64 and arm64 (ADR-97) |
| `src/os/apt_private.c` | Contains only `#define NEED_STUB 1` placeholder `os_apt_msg_async_task_*_4swift` functions for configs without APT; not part of the macOS libSystem runtime surface (ADR-108) |
| `src/exclavekit/lock.c` | ExclaveKit variant of `os/lock.c`; ExclaveKit is a separate SDK target (ADR-108) |
| `src/string/{x86_64,arm64}` | Not present in Apple's published libplatform-375.120.2 tag; upstream ships only `src/string/generic/`, and no per-architecture `_platform_mem*`/`_platform_str*` sources are published (ADR-108) |
| `src/os/resolver/*.h` | Header-only directory, no compilable source |
| `include/exclavekit/**` | ExclaveKit SDK headers only |
| `man/**` | Manual pages, not compiled |

The manifest lists 40 common sources plus 11 x86_64-only and 8 arm64-only
sources (51 files on x86_64-graphyx and 48 on arm64-graphyx, plus 2/1 generated
headers). Both libraries
link with no `-undefined dynamic_lookup`; every import is exported by the
declared sibling `libsystem_kernel`.
