<!-- SPDX-License-Identifier: BSD-2-Clause -->
<!-- Copyright (c) 2026 The GRAPHYX Authors -->

# Mach-O: archive table-of-contents names (`<mach-o/ranlib.h>`)

The names of the table-of-contents archive members that dyld's archive reader
and writer recognise. `<mach-o/ranlib.h>` is not in the pinned xnu headers;
Libc's `ranlib.h` has the 32-bit pair only, so GRAPHYX stages its own
`<mach-o/ranlib.h>` (BSD-2-Clause) with all four names beside it.

## Sources

| Id | Source |
|---|---|
| S1 | `Libraries/dyld/mach_o/Archive.cpp:33, 265-266` (includes `<mach-o/ranlib.h>`; skips members named `SYMDEF`, `SYMDEF_SORTED`, `SYMDEF_64`, `SYMDEF_64_SORTED`) |
| S2 | `Libraries/dyld/mach_o_writer/ArchiveWriter.cpp:33, 218-221, 269-283` (writes `SYMDEF_64_SORTED`/`SYMDEF_64` when the offset type is 8 bytes, `SYMDEF_SORTED`/`SYMDEF` otherwise; reads back any of the four) |
| S3 | `Libraries/Libc/include/ranlib.h:80-81` (`#define SYMDEF "__.SYMDEF"`, `#define SYMDEF_SORTED "__.SYMDEF SORTED"`) |
| S4 | Apple's published cctools `include/mach-o/ranlib.h` and LLVM's `llvm-ar` / `BinaryFormat` code: the 64-bit members are named `__.SYMDEF_64` and `__.SYMDEF_64 SORTED` (the `ar` format names used by the tools that write them) |

## Behavior

1. `SYMDEF` is `"__.SYMDEF"` and `SYMDEF_SORTED` is `"__.SYMDEF SORTED"` (S3).
2. `SYMDEF_64` is `"__.SYMDEF_64"` and `SYMDEF_64_SORTED` is `"__.SYMDEF_64 SORTED"`
   (S2 selects them for 8-byte offsets; S4 gives the names).
3. `RANLIBMAG` is `"__.SYMDEF"`, the archive member name the 32-bit table of
   contents uses (S3).

## State and formats

```c
#define SYMDEF            "__.SYMDEF"
#define SYMDEF_SORTED     "__.SYMDEF SORTED"
#define SYMDEF_64         "__.SYMDEF_64"
#define SYMDEF_64_SORTED  "__.SYMDEF_64 SORTED"
#define RANLIBMAG         "__.SYMDEF"
```

The structures of the table (`struct ranlib`, `struct ranlib_64`) are read
and written by dyld from its own `mach_o` headers; the pinned callers include
`<mach-o/ranlib.h>` only for the names above.

## Tests

- The host libmach_o test (Phase 5) builds an archive with dyld's
  `ArchiveWriter` and reads it back with `Archive`, asserting the 64-bit table
  member name is `"__.SYMDEF_64"` or `"__.SYMDEF_64 SORTED"` and that a
  duplicate table member is rejected.

## Open points

- Libc's `ranlib.h` keeps its own 32-bit-only section; nothing in Libc's
  build needs the 64-bit names yet.
