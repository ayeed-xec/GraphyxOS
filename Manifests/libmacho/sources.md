<!-- SPDX-License-Identifier: BSD-2-Clause -->
<!-- Copyright (c) 2026 The GRAPHYX Authors -->

# libmacho sources

Clean-room BSD-2-Clause code in `Libraries/libmacho` (ADR-148). No Apple
source is vendored or copied. The API names and signatures come from
Apple's open-source cctools headers `include/mach-o/arch.h`,
`getsect.h` and `swap.h` (APSL-2.0); behaviour was checked against Apple's
open-source cctools `libmacho` and callers in the pinned xnu tree
(`Commands/system_cmds/arch/arch.c:179,184`). ADR-13 forbids using any
`.tbd` file or downloaded SDK copy to write the spec.

Translation units:

- `src/arch.c` — static architecture table and `NXGet*`/`NXFindBestFatArch`/
  `NXCombineCpuSubtypes`.
- `src/swap.c` — the 51 `swap_*` byte-order helpers.
- `src/sect.c` — segment and section lookup, including the main-executable
  lookups through Libc's `_NSGetMachExecuteHeader()`.

Headers: `include/mach-o/arch.h`, `swap.h` and the rewritten
`getsect.h` staged from `Manifests/libSystem-headers`; `<mach-o/reloc.h>`
staged from the pinned xnu `EXTERNAL_HEADERS`.

Links Libc (for `_NSGetMachExecuteHeader`); `forge check-links` reports no
gaps. Expected exports are in `Docs/spec/libmacho-exports.md` (72 names,
both targets); the component test is `Tests/userland/libmacho/`.
