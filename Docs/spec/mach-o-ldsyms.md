<!-- SPDX-License-Identifier: BSD-2-Clause -->
<!-- Copyright (c) 2026 The GRAPHYX Authors -->

# Mach-O: SDK `<mach-o/ldsyms.h>`

The link-editor-defined header symbols dyld's `dyld/SharedCacheRuntime.cpp`
includes `<mach-o/ldsyms.h>` for. Apple's cctools installs the header in the
SDK; GRAPHYX takes no cctools (it bundles GNU as, GPL-2), so the header is
written fresh and staged by `dyld-headers` from a published description.

## Sources

| Id | Source |
|---|---|
| L1 | `Libraries/dyld/dyld/SharedCacheRuntime.cpp:44` (includes `<mach-o/ldsyms.h>` in the `!TARGET_OS_EXCLAVEKIT` branch) |
| L2 | `build/vendor/cctools-port/cctools/include/mach-o/ldsyms.h:25-125` (the published cctools header: `#include <mach-o/loader.h>`, the four `_MH_*_SYM` / `MH_*_SYM` pairs, and the `extern const struct mach_header_64 _mh_*_header` declarations under `__LP64__`) |
| L3 | `Kernel/xnu/EXTERNAL_HEADERS/mach-o/loader.h` (defines `struct mach_header` and `struct mach_header_64`) |

## Behavior

1. The header includes `<mach-o/loader.h>` (L2) and defines the four symbol
   name macros `_MH_EXECUTE_SYM`, `_MH_BUNDLE_SYM`, `_MH_DYLIB_SYM` and
   `_MH_DYLINKER_SYM` (names as coded in C, with the linker's leading
   underscore) with their C spellings and `MH_*_SYM` without it (L2).
2. Under `__LP64__` each `_mh_*_header` is declared `extern const struct
   mach_header_64`; otherwise `extern const struct mach_header` (L2, L3).
3. No code defines these symbols; the linker provides them in an executable,
   bundle, dylib or dylinker that references them (L2). dyld itself defines
   none of them.

## State and formats

```c
#define _MH_EXECUTE_SYM   "__mh_execute_header"
#define MH_EXECUTE_SYM    "_mh_execute_header"
#define _MH_BUNDLE_SYM    "__mh_bundle_header"
#define MH_BUNDLE_SYM     "_mh_bundle_header"
#define _MH_DYLIB_SYM     "__mh_dylib_header"
#define MH_DYLIB_SYM      "_mh_dylib_header"
#define _MH_DYLINKER_SYM  "__mh_dylinker_header"
#define MH_DYLINKER_SYM   "_mh_dylinker_header"
extern const struct mach_header_64 _mh_execute_header;   /* __LP64__ */
extern const struct mach_header_64 _mh_bundle_header;
extern const struct mach_header_64 _mh_dylib_header;
extern const struct mach_header_64 _mh_dylinker_header;
```

## Tests

- `dyld-headers` stages the header, and dyld's `dyld/SharedCacheRuntime.cpp`
  compiles against it for x86_64-graphyx and arm64-graphyx.

## Open points

- When Apple's cctools headers become part of the SDK as pinned sources they
  would replace this file.
