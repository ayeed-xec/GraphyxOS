<!-- SPDX-License-Identifier: BSD-2-Clause -->
<!-- Copyright (c) 2026 The GRAPHYX Authors -->

# Mach-O: SDK `loader.h` and `nlist.h` constants

The platform, build-tool and `n_desc` constants that dyld 1378's
`mach_o/Platform.cpp`, `mach_o/UnsafeHeader.cpp` and
`mach_o/NListSymbolTable.cpp` take from the SDK's `<mach-o/loader.h>` and
`<mach-o/nlist.h>`. The pinned xnu headers are older than the cctools headers
those sources were written against, so GRAPHYX stages xnu's headers under
private names (`<mach-o/loader_xnu.h>`, `<mach-o/nlist_xnu.h>`) and wraps them
with the missing constants.

## Sources

| Id | Source |
|---|---|
| S1 | `Libraries/dyld/mach_o/Platform.cpp:364,380` (constructs `PlatformInfo_firmware` with `PLATFORM_FIRMWARE` and `PlatformInfo_sepOS` with `PLATFORM_SEPOS`) |
| S2 | `Libraries/dyld/mach_o/NListSymbolTable.cpp:96` (reads `n_desc & N_COLD_FUNC` as the cold-function flag of a symbol) |
| S3 | `build/vendor/cctools-port/cctools/include/mach-o/loader.h:1338-1339,1356-1359` (`#define PLATFORM_FIRMWARE 13`, `#define PLATFORM_SEPOS 14`, `#define TOOL_CLANG 1` … `#define TOOL_LLD 4`) |
| S4 | `build/vendor/cctools-port/cctools/include/mach-o/nlist.h:309` (`#define N_COLD_FUNC 0x0400`) |
| S5 | `Kernel/xnu/EXTERNAL_HEADERS/mach-o/loader.h:1276-1288,1292-1294` (defines `PLATFORM_MACOS` through `PLATFORM_XROSSIMULATOR`, 1 to 12, and `TOOL_CLANG`, `TOOL_SWIFT`, `TOOL_LD`, 1 to 3) |
| S6 | `Kernel/xnu/EXTERNAL_HEADERS/mach-o/nlist.h:255-289` (defines `N_NO_DEAD_STRIP`, `N_WEAK_REF`, `N_ARM_THUMB_DEF`, not `N_COLD_FUNC`) |
| S7 | `Libraries/dyld/mach_o/UnsafeHeader.cpp:2140-2151` (names each build tool version in `LC_BUILD_VERSION`, including `TOOL_LLD`) |
| S8 | `Libraries/dyld/libdyld/dyld_process_info.cpp:614` (uses `PLATFORM_UNKNOWN` for an unparsed process); S3 defines it as `0` |
| S9 | `build/vendor/cctools-port/cctools/include/mach-o/loader.h:1335-1336` (`#define PLATFORM_VISIONOS 11`, `#define PLATFORM_VISIONOSSIMULATOR 12`); `Libraries/dyld/mach_o/Platform.cpp:37-42` (same values as fallbacks); `Libraries/dyld/cache_builder/mrm_shared_cache_builder.h:51` (`visionOS = 11, // PLATFORM_VISIONOS`) |
| S10 | `build/vendor/cctools-port/cctools/include/mach-o/loader.h:1688-1689` (`#define PLATFORM_IOSMAC PLATFORM_MACCATALYST`); `Libraries/dyld/dyld/DyldProcessConfig.cpp:944` (uses `PLATFORM_IOSMAC` next to `PLATFORM_MACOS`) |

## Behavior

1. `PLATFORM_FIRMWARE` is `13` and `PLATFORM_SEPOS` is `14` (S3); the pinned
   xnu header stops at `PLATFORM_XROSSIMULATOR` = 12 (S5).
1a. `PLATFORM_VISIONOS` is `11` and `PLATFORM_VISIONOSSIMULATOR` is `12` (S9);
   the pinned xnu names the same numbers `PLATFORM_XROS` and
   `PLATFORM_XROSSIMULATOR` (S5).
1b. `PLATFORM_IOSMAC` is another name for `PLATFORM_MACCATALYST` (S10).
2. `TOOL_LLD` is `4` (S3); the pinned xnu header stops at `TOOL_LD` = 3 (S5).
   `TOOL_CLANG`, `TOOL_SWIFT` and `TOOL_LD` are kept with the same values so
   the wrapper stands on its own if xnu omits them.
3. `N_COLD_FUNC` is `0x0400` (S4); the pinned xnu header lacks it (S6).
4. Each constant is defined only if the wrapped xnu header has not defined
   it, so a newer pinned xnu header takes precedence.

## State and formats

```c
#define PLATFORM_UNKNOWN  0
#define PLATFORM_FIRMWARE 13
#define PLATFORM_SEPOS    14
#define PLATFORM_VISIONOS 11
#define PLATFORM_VISIONOSSIMULATOR 12
#define TOOL_CLANG        1
#define TOOL_SWIFT        2
#define TOOL_LD           3
#define TOOL_LLD          4
#define N_COLD_FUNC       0x0400
```

## Tests

- libmach_o compiles `mach_o/Platform.cpp`, `mach_o/UnsafeHeader.cpp` and
  `mach_o/NListSymbolTable.cpp` against the staged headers, and dyld's
  `PlatformInfo::findPlatform`-based unit tests (Phase 5) exercise the
  firmware and sepOS entries.

## Open points

- When the xnu pin moves to a version whose `EXTERNAL_HEADERS/mach-o/loader.h`
  and `nlist.h` carry these constants, the wrapper can be dropped.
