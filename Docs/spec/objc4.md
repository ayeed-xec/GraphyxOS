<!-- SPDX-License-Identifier: BSD-2-Clause -->
<!-- Copyright (c) 2026 The GRAPHYX Authors -->

# libobjc: the Objective-C runtime

`/usr/lib/libobjc.A.dylib`, built from Apple's `Libraries/objc4` (objc4-951.7): what it needs
from the rest of the system, what it gives, and what is still open. The design is ADR-270. This
file is also the plan of the work; its checklist says where a later session continues.

## Sources

| Id | Source |
|---|---|
| S1 | `Libraries/objc4`, objc4-951.7: `objc.xcodeproj`, `objc.xcconfig`, `runtime/`, `test/` |
| S2 | `Libraries/dyld`: `include/mach-o/dyld_priv.h`, `dyld/DyldAPIs.cpp`, `dyld/DyldRuntimeState.cpp` |
| S3 | `Libraries/libdispatch`: `src/init.c`, `src/object.m`, `xcodeconfig/libdispatch.order`, `xcodeconfig/libdispatch.aliases` |
| S4 | `Libraries/libclosure`: `data.m`, `Blocks.alias` |
| S5 | `Kernel/xnu`: `osfmk/kern/restartable.c`, `osfmk/vm`, `bsd/kern/ubc_subr.c` |
| S6 | `Libraries/libpthread`: `private/pthread/tsd_private.h` |
| S7 | the import lists of third-party applications, `Docs/spec/census` |

## Behavior

### The library

1. Install name `/usr/lib/libobjc.A.dylib`, current version 228, compatibility version 1, with
   the link `/usr/lib/libobjc.dylib` (S1, `objc.xcodeproj`). It links `libc++abi.dylib` and
   `libSystem.B.dylib`; the unwinder's functions come through libSystem.
2. `/usr/lib/libobjc-trampolines.dylib` holds the pages `imp_implementationWithBlock` maps (S1,
   `runtime/objc-block-trampolines.mm`).
3. The exports are in `libobjc-exports.md`. Every name the applications of the census import
   from libobjc is among them (S7).

### How it starts

4. No initializer starts it. libSystem's initializer calls `libdispatch_init`, which calls
   `_os_object_init`, which calls `_objc_init` (S3, `src/init.c`, `src/object.m`). So the runtime
   is in every process, C programs too, and runs before any other library's initializer.
5. It runs its own static initializers, because dyld would run them too late, and a build that
   has any prints a warning for each (S1, `static_init()` in `runtime/objc-os.mm`). It is built
   to have none.
6. `_objc_init` hands dyld its callbacks with `_dyld_objc_register_callbacks`. dyld then calls
   `map_images` for the images there are and for each set `dlopen` brings, `load_images` before
   an image's initializers, and `unmap_image` when `dlclose` removes one (S1, S2).

### What it needs, and from where

| Needs | From | State before this work |
|---|---|---|
| `_dyld_objc_register_callbacks`, `_dyld_lookup_section_info`, `_dyld_get_objc_selector`, `_dyld_for_each_objc_class`, `_dyld_objc_class_count` | libdyld | there |
| `task_restartable_ranges_register`, `_synchronize`: a thread inside a method cache lookup is moved to its recovery point before old caches are freed | xnu, libsystem_kernel | there; the runtime stops the process if they fail |
| `vm_remap` of signed pages of the trampolines library | xnu | there |
| direct thread keys 40 to 49, their destructors, `_pthread_atfork` order | libpthread, libSystem | there |
| `os_unfair_recursive_lock_*`, `os_unfair_lock_*` with options | libplatform | there |
| `malloc_zone_malloc_with_options`, `malloc_size` | libmalloc | there |
| `__cxa_throw` and the rest of the C++ exception ABI, `_Unwind_*`, `unw_*` | libc++abi, libunwind | there |
| `getsectiondata`, `getsegmentdata` | libmacho | `getsegmentdata` took a 32-bit header; its header had no C linkage for C++ |
| the DTrace probe header | `dtrace -h` | not there; the probes compile to nothing |
| a class behind each block's `isa` | libclosure | not built: zeroed data |
| `_os_object_init`, the `OS_object` classes | libdispatch | not built: plain C objects |

### On arm64

7. Apple ships libobjc for macOS on arm64 as arm64e only, and an arm64 program runs on that. The
   plain arm64 source has the isa layout of iOS, whose class pointer field is 36 bits. A process
   has 47 bits of address here, as on macOS, so the arm64 build takes the arm64e layout (patch
   `0003`). `objc_debug_isa_class_mask` gives the mask to a debugger.
8. Pointer authentication is off in an arm64 build. The arm64e build is a later stage, and
   nothing here is in its way: the discriminators and the signing calls stay in the source.

## State and formats

The class, method list, category, protocol and property formats are those of
`runtime/objc-runtime-new.h` and `runtime/objc-abi.h`, unchanged. A compiler for macOS 26.5
writes relative (small) method lists, class stubs for Swift and constant strings as Apple's does.

## Tests

- `/bin/objc` of the `userland` image (`Tests/images/userland/objc*.m`): classes, messages,
  memory, ARC, exceptions, blocks, libdispatch objects, and a plugin that `dlopen` loads. It
  runs on both targets in `Tests/boot/smoke-userland.sh`.
- `/bin/bridge` of the same image (`bridge.m`, `bridge-arc.m`): CF objects in messages, objects in
  CF functions and collections, blocks and queues as objects, weak references, forwarding,
  exceptions and run loop pools (ADR-272).
- `Tests/boot/smoke-objc.sh`: Apple's own suite, `Libraries/objc4/test`, on both targets (ADR-271).
  `Tools/objctest` compiles its 202 tests against the SDK and `Tests/images/objc-suite` runs and
  judges them on GRAPHYX. `Tests/conformance/objc4/known-failures.txt` names each test that cannot
  pass, or that would run for hours in the emulator, with the reason.
- `Tools/ci/objc-exports.sh`: the export list, the library and the link stub agree.

## Performance

`Tests/boot/bench-objc.sh` boots `Tests/images/objc-speed` in QEMU with `-icount shift=0`, where the
clock counts instructions, and prints the instructions of each operation. They say nothing about
caches or a real processor's pipeline, but two builds compare exactly. "Before" is the system as O3
left it, "after" has `-Os` everywhere (ADR-273) and xnu's memory functions (ADR-274).

| Instructions | arm64 before | after | x86_64 before | after |
|---|---|---|---|---|
| message, cached | 34 | 29 | 25 | 22 |
| message after its class's cache was flushed, with the flush | 4050 | 2198 | 5421 | 2599 |
| retain and release | 42 | 42 | 68 | 67 |
| retain and autorelease, in a pool | 157 | 156 | 215 | 214 |
| weak load and release | 116 | 116 | 140 | 139 |
| alloc, init and release | 560 | 560 | 475 | 475 |
| block copy and release | 2815 | 964 | 2133 | 928 |
| CFRetain and CFRelease | 133 | 131 | 129 | 127 |
| CFArrayCreateMutable and CFRelease | 4526 | 1188 | 3827 | 1184 |
| malloc and free, 128 bytes | 4841 | 447 | 2221 (with `-Os`) | 430 |
| start of a C program, millions | 55.0 | 41.5 | 55.4 | 45.3 |
| start of an Objective-C program, millions | 55.6 | 42.0 | 55.6 | 45.7 |

The start of a program is `posix_spawn` to its end, with the kernel's and dyld's part. The start of
an Objective-C program takes 1 % more than that of a C program.

## Checklist

- [x] **O1** `wp/objc-runtime`: the library builds and loads on both targets, in every process;
  libclosure with its classes and libdispatch with its object model; first tests.
- [x] **O2** `wp/objc-2-suite`: Apple's own suite (`Libraries/objc4/test`) on
  GRAPHYX, with a named list of the tests that cannot run and why. The run fails when another is
  skipped, or when a listed one passes.
- [x] **O3** `wp/objc-3-neighbours`: the libraries beside it: `OS_object` under ARC and in
  collections, blocks as objects, CoreFoundation's bridge (`CF_IS_OBJC`,
  `__CFConstantStringClassReference`), and tests of each.
- [x] **O4** `wp/objc-4-speed`: cycles of a cached and an uncached message, retain and release,
  autorelease, a weak load, and the start of a C and an Objective-C program.

## Open points

- The public classes (`NSString`, `NSNumber`, `NSArray`, ...) wait for Foundation. Until then the
  class of a CF object is `__NSCFType` or one below it, and answers what every object does, not
  `-length` or `-count`. Which library of macOS has which class, and the classes between, are to be
  read on a Mac.
- `-forwardInvocation:` needs `NSInvocation` and `NSMethodSignature`, which come with Foundation.
  A message is forwarded to `-forwardingTargetForSelector:`, or raises the exception.
- An exception has no `callStackReturnAddresses`.
- The shared cache's precomputed tables (`objc_opt`) are absent, as there is no shared cache. The
  runtime then builds its tables at launch.
