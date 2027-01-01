<!-- SPDX-License-Identifier: BSD-2-Clause -->
<!-- Copyright (c) 2026 The GRAPHYX Authors -->

# Programs built elsewhere

What unmodified macOS programs need from this system, measured on the programs
themselves with `forge census` (ADR-1090). `Tests/programs/packages.toml` names the
packages by URL and digest, each with its licence. None is committed, and none has been
run here yet.

## The stack probe

Apple's clang calls `___chkstk_darwin` at the start of a function with a large frame, with
the size in `x9` on arm64. Of the 545 libSystem symbols that 24 arm64 programs and the
libraries they bring bind, it is the only one that the export lists beside this file do not
have; 27 images bind it. The 225 that 9 x86_64 programs bind are all in the lists. This
compares with the recorded lists, not with built libraries.

libpthread's source has the code under two other names, `____chkstk_darwin` and
`_thread_chkstk_darwin` (`src/pthread_asm.s`). Which library exports the plain name is
pending-probe: dyld's `mrm_shared_cache_builder.cpp` lists it with libpthread's exports, and a
comment in libmalloc's `libmalloc_exclavekit.xcconfig` says compiler-rt. Check lines of
`libsystem/stack-probe`: `___chkstk_darwin`, `____chkstk_darwin`, `_thread_chkstk_darwin`.
A program binds it through libSystem, so it loads with either answer.
