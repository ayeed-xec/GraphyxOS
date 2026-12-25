<!-- SPDX-License-Identifier: BSD-2-Clause -->
<!-- Copyright (c) 2026 The GRAPHYX Authors -->

# dyld: getsectiondata

The section lookup `<mach-o/getsect.h>` declares and libdyld exports
(ADR-102), so libsystem_c (`os_assumes.c` log redirect) and arm64
libsystem_pthread (`pthread.c` JIT allowlist) can find a section in a loaded
Mach-O image by segment and section name.

## Sources

| ID | Source | What it gives |
| --- | --- | --- |
| D1 | `build/vendor/cctools-port/cctools/man/getsectbyname.3` | the published API description: a pointer to the section data and its size, or NULL and zero size when the segment or section is not present |
| D2 | `build/vendor/cctools-port/cctools/include/mach-o/getsect.h:88-112` | the declared signature: `uint8_t *getsectiondata(mhp, segname, sectname, size)`, taking `const struct mach_header_64 *` on LP64 and `const struct mach_header *` otherwise |
| D3 | `build/vendor/cctools-port/cctools/libmacho/getsecbyname.c:332-378` | the published open-source implementation: walks the load commands, takes the slide from the `__TEXT` segment vmaddr (`mh - vmaddr`), matches `segname` and `sectname` with `strncmp(..., 16)`, returns `sect.addr + slide`, and leaves the size unset when not found |
| L1 | `Kernel/xnu/EXTERNAL_HEADERS/mach-o/loader.h` | `mach_header_64`, `segment_command_64`, `section_64`, `load_command` layouts |
| L2 | `Libraries/Libc/os/assumes.c:151-163`, `Libraries/libpthread/src/pthread.c:1288-1296` | the GRAPHYX callers: both pass the loaded image's mach header, a segment and section name, a zeroed `unsigned long size`, and require a non-zero size with the pointer |

D3 is Apple's open-source cctools code and is the behavioral reference; the
GRAPHYX implementation in `Manifests/libdyld/getsectiondata.c` is written
from it and L1 in clean-room BSD-2-Clause style.

## Behavior

1. `getsectiondata(mhp, segname, sectname, size)` returns a pointer to the
   in-memory contents of section `sectname` of segment `segname` in the image
   whose mach header is `mhp`, and stores the section size in `*size` when
   `size` is not null (D1, D2, D3).
2. When `mhp`, `segname` or `sectname` is null, `mhp` is not a Mach header
   (`MH_MAGIC` or `MH_MAGIC_64`), or the segment or section is absent, the
   function returns NULL. `*size` is set to zero first, when `size` is not
   null, so a caller sees zero size on every miss (D1: "returns NULL for the
   pointer and zero for the size").
3. The returned address is relocated: the slide is `mhp - text.vmaddr` where
   `text` is the `__TEXT` segment, so the result is `sect.addr + slide`; with
   no `__TEXT` segment the slide is `mhp` (D3, L1).
4. `segname` and `sectname` are compared over at most 16 bytes, the width of
   the name fields, without reading past them (D3 uses `strncmp(..., 16)`;
   L1 gives the field width).
5. The load-command walk is bounded: it visits at most `ncmds` commands and
   stops at `sizeofcmds`, rejects a `cmdsize` smaller than a `load_command`
   or that runs past `sizeofcmds`, and rejects a segment whose `nsects` does
   not fit in its `cmdsize` (defensive rule; D3 walks without the bounds).
   A malformed header therefore yields NULL instead of a read past the header
   (host test `Tests/host/libmacho`).

## Tests

- `Tests/host/getsectiondata/run.sh` compiles `Manifests/libdyld/getsectiondata.c`
  for the Linux host with AddressSanitizer and UndefinedBehaviorSanitizer and
  checks: found section data and size in a 64-bit image with a non-zero
  `__TEXT` vmaddr (executable-style slide), a loaded dylib-style image
  (vmaddr 0), an absent section and absent segment returning NULL and size 0,
  null arguments, a 32-bit-format header being rejected, and truncated or
  inconsistent load commands (short `cmdsize`, `cmdsize` past `sizeofcmds`,
  `nsects` past `cmdsize`) returning NULL without reading past the buffer.

## Open points

No macOS probe was run; D1 and D3 are the published documentation and source.
The 32-bit (`MH_MAGIC`) layout is implemented from L1 and D3 and is not
exercised by a GRAPHYX target (`x86_64-graphyx` and `arm64-graphyx` are LP64).
