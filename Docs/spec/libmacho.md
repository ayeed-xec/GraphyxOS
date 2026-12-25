<!-- SPDX-License-Identifier: BSD-2-Clause -->
<!-- Copyright (c) 2026 The GRAPHYX Authors -->

# libmacho: architecture table, Mach-O swaps and section lookup

`libmacho.dylib` is the libSystem member that tells callers which CPU
architectures a fat binary holds, swaps Mach-O structures between file and
host byte order, and finds a section or segment in a loaded Mach-O image.
Apple does not publish it standalone; it ships inside cctools. Our copy is
clean-room BSD-2-Clause code in `Libraries/libmacho` (ADR-148).

## Sources

| Id | Source |
|---|---|
| H1 | Apple open-source cctools `include/mach-o/arch.h` (APSL-2.0) |
| H2 | Apple open-source cctools `include/mach-o/getsect.h` (APSL-2.0) |
| H3 | Apple open-source cctools `include/mach-o/swap.h` (APSL-2.0) |
| C1 | Apple open-source cctools `libmacho` (reference copy in `.scratch/refs/cctools/repo/libmacho`, APSL-2.0) |
| C2 | Apple open-source callers in the pinned xnu tree, e.g. `Commands/system_cmds/arch/arch.c:179,184` |

## Behavior

1. `NXGetAllArchInfos()` returns a NULL-terminated static table of every
   architecture descriptor the library knows: `any`, `ppc`, `ppc64`, `i386`,
   `x86_64`, `x86_64h`, `arm`, `armv6`, `armv7`, `armv7s`, `armv7k`, `arm64`,
   `arm64v8`, `arm64e`, `arm64_32` (H1).
2. `NXGetLocalArchInfo()` returns the entry matching the host `cputype` and
   `cpusubtype` (H1, C1).
3. `NXGetArchInfoFromName(name)` returns the entry whose `name` matches, or
   NULL; `NXGetArchInfoFromCpuType(type, subtype)` ignores the capability
   bits of `subtype` and returns the matching entry (H1, C1).
4. `NXFreeArchInfo` is a no-op for the static table (C1).
5. `NXFindBestFatArch(type, subtype, fat_archs, n)` picks the best slice:
   an exact `cputype`/`cpusubtype` match wins; otherwise the first slice
   whose `cputype` matches and whose `subtype` is a subset of the requested
   subtype; NULL if no slice matches (H1, C1).
6. `NXCombineCpuSubtypes(type, a, b)` returns the combined capability bits
   when both subtypes agree on the base type, otherwise the more specific
   one (C1).
7. Each `swap_<structure>` function reverses the multi-byte fields of that
   Mach-O structure in place when the target byte order differs from the
   host's (H3, C1). The `swap_*` functions are present for: fat header/arch
   (32 and 64), mach header (32 and 64), load command, segment command (32
   and 64), section (32 and 64), symtab, dysymtab, dylib, dylib module (32
   and 64), dylib table of contents, dylib reference, twolevel hints and
   hint, prebound dylib, prebind cksum, sub framework, sub umbrella, sub
   client, sub library, fvmfile, fvmlib, symseg, ident, entry point, dyld
   info, linker option, note, rpath, routines (32 and 64), encryption (32
   and 64), version min, source version, build version (as
   `swap_build_version_command`), build tool version, fileset entry,
   thread, nlist (32 and 64), relocation info and indirect symbols (H3).
8. `getsectbynamefromheader` and `_64` scan the load commands of the given
   header for `LC_SEGMENT`/`LC_SEGMENT_64` whose `segname` matches (or any
   segment when `filetype == MH_OBJECT`) and return the first section whose
   `segname` and `sectname` match, or NULL (H2, C1).
9. `getsectbynamefromheaderwithswap` and `_64` do the same on a header
   whose commands are in the opposite byte order: they swap each segment
   and its sections in place (the caller's buffer) before comparing (H2, C1).
10. `getsegbyname`, `getsectbyname`, `getsectdata`, `get_etext`, `get_edata`
    and `get_end` work on the main executable's header, obtained from Libc's
    `_NSGetMachExecuteHeader()` (C2).
11. Data pointers are the section's or segment's `addr`/`vmaddr` plus the
    slide (`header address - __TEXT.vmaddr`) so they are valid under ASLR
    (H2, C1). `getsectdata` and `getsectdatafromheader(_64)` return the
    section address and write its size; `getsectiondata(mhp, seg, sect,
    size)` accepts 32- or 64-bit headers; `getsegmentdata(mhp, seg, size)`
    returns the segment's `vmaddr` plus slide and its `vmsize` (H2, C1).
12. `get_end()` returns the highest `vmaddr + vmsize` over all segments plus
    the slide; `get_etext()` the end of `__TEXT,__text`; `get_edata()` the
    end of `__DATA,__data` (H2, C1).

## State and formats

No mutable state beyond the caller's own header buffer swapped in place by
the `withswap` functions. `struct NXArchInfo` is `{name, cputype, cpusubtype,
byteorder, description}` and `enum NXByteOrder` comes from
`<architecture/byte_order.h>` (H1).

## Tests

`Tests/userland/libmacho/` builds the library for both targets and checks
the install identity, the link against Libc, `forge check-links`, the full
export list against `Docs/spec/libmacho-exports.md`, and a key-export set.
It also compiles `src/sect.c` on the host and runs `getsectbynamefromheader_64`,
`getsectiondata` and `getsegmentdata` on the two built `libmacho.dylib` files.
Not verified: on-target behaviour of the section lookup (no target-side
harness has been run).

## Open points

The 18 further names of the 90-name SDK comparison are not declared in the
open-source headers and are not recorded (count: 18, to be rerun under
ADR-13).
