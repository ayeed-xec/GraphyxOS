<!-- SPDX-License-Identifier: BSD-2-Clause -->
<!-- Copyright (c) 2026 The GRAPHYX Authors -->

# Toolchain

The compiler and the tools that ship to the user's machine — LLVM, ld64, `mig`,
`iig`, `codesign` — as opposed to the ones the build host runs (DESIGN.md 3.2).

Nothing here yet. The distinction is the point: [../Tools/toolchain/](../Tools/toolchain/)
pins the toolchain the *build* uses (buildtools, byacc, bmake, config, ld64,
libdispatch, LLVM, unifdef), while this directory will hold the toolchain the
*image* carries. Until an image ships a compiler, the two are the same binaries
and live in `Tools/toolchain/`.
