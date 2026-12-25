<!-- SPDX-License-Identifier: BSD-2-Clause -->
<!-- Copyright (c) 2026 The GRAPHYX Authors -->

# compiler-rt source coverage

Pinned tree: `Libraries/compiler-rt` (compiler-rt builtins from
llvmorg-21.1.6, commit `a832a5222e489298337fbb5876f8dcaf072c5cca`,
Apache-2.0 WITH LLVM-exception). The manifest compiles 145 generic
builtins sources plus architecture extras: 22 for `x86_64-graphyx`
(167 built) and 6 for `arm64-graphyx` (151 built) into
`libcompiler_rt.dylib`.

- Generic sources (145): the arithmetic, conversion, comparison, bit
  manipulation, division and unwind builtins under `builtins/` listed in
  `manifest.toml`'s `sources`.
- x86_64 extras (22): `builtins/x86_64/`, `builtins/i386/fp_mode.c`,
  `builtins/cpu_model/x86.c` and the x87 `*xc3.c` sources.
- arm64 extras (6): `builtins/aarch64/fp_mode.c`,
  `builtins/cpu_model/aarch64.c` and the four arm64-specific helpers in
  the manifest's `arm64-graphyx` `sources`.

Not built (192 files in the pinned tree):

- Other architectures: `arm/` (92), `hexagon/` (26), `ppc/` (15),
  `i386/` (15 not selected), `aarch64/` (9), `avr/` (7), `riscv/` (5),
  `ve/` (2), `loongarch/` (1), `cpu_model/` (1) and `x86_64/` (1).
- Generic files Apple or GRAPHYX does not build for this dylib:
  long-double IEEE helpers (`addtf3.c`, `divtf3.c`, `multf3.c`,
  `powitf2.c`, `subtf3.c`), `atomic.c`, `apple_versioning.c`,
  `crtbegin.c`, `crtend.c`, `fp_mode.c`, `trampoline_setup.c` and the
  BF16 conversion helpers (`extendbfsf2.c`, `floatdixf.c`,
  `floatundixf.c`, `truncdfbf2.c`, `truncsfbf2.c`, `trunctfbf2.c`,
  `truncxfbf2.c`). The upstream `builtins/Darwin-excludes/` lists are
  not applied; the manifest names the exact built set.
