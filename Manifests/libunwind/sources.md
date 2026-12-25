<!-- SPDX-License-Identifier: BSD-2-Clause -->
<!-- Copyright (c) 2026 The GRAPHYX Authors -->

# libunwind sources

`Libraries/libunwind` is the `libunwind` subtree of the pinned `llvm-project`
tag `llvmorg-21.1.6` (Apache-2.0 WITH LLVM-exception; provenance in
`Manifests/libunwind/PROVENANCE`, ADR-153). No patch is applied.

`manifest.toml` lists the shared library's sources from
`Libraries/libunwind/src/CMakeLists.txt`: `libunwind.cpp`,
`Unwind-EHABI.cpp`, `Unwind-seh.cpp`, `UnwindLevel1.c`,
`UnwindLevel1-gcc-ext.c`, `Unwind-sjlj.c`, `UnwindRegistersRestore.S` and
`UnwindRegistersSave.S`. The wasm (`Unwind-wasm.c`) and AIX
(`Unwind_AIXExtras.cpp`) sources are left out, and the EHABI/SEH sources
compile to empty objects on Darwin.

Flags follow the CMake build for a native shared library: `-Os -fexceptions
-funwind-tables -fno-rtti -fno-exceptions -nostdinc++`, and
`-D_LIBUNWIND_IS_NATIVE_ONLY` because `LIBUNWIND_ENABLE_CROSS_UNWINDING` is
OFF. `-nostdinc++` keeps the C++ sources on the sysroot headers only.

Expected exports are in `Docs/spec/libunwind-exports.md`; the component test
is `Tests/userland/libunwind/`. Imports not provided by a built sibling
(Libc, dyld, libpthread) are listed per target in `Manifests/known-gaps.toml`.
