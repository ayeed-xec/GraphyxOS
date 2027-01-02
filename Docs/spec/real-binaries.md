<!-- SPDX-License-Identifier: BSD-2-Clause -->
<!-- Copyright (c) 2026 The GRAPHYX Authors -->

# Programs built elsewhere

What unmodified macOS programs need from this system, measured on the programs
themselves with `forge census` (ADR-1090). `Tests/programs/packages.toml` names the
packages by URL and digest, each with its licence. None is committed.

## The stack probe

Apple's clang calls `___chkstk_darwin` at the start of a function with a large frame, with
the size in `x9` on arm64. Of the 545 libSystem symbols that 24 arm64 programs and the
libraries they bring bind, it is the only one that the export lists beside this file do not
have; 27 images bind it. The 225 that 9 x86_64 programs bind are all in the lists. This
compares with the recorded lists, not with built libraries.

The name differs by architecture, and only in its underscores: x86_64 programs bind
`____chkstk_darwin` (four) and arm64 programs `___chkstk_darwin` (three). The code is once in
`libsystem_pthread.dylib` (`src/pthread_asm.s`), which exports it as `____chkstk_darwin` and
`_thread_chkstk_darwin`. `libcompiler_rt.dylib` hands out the third name as a re-export:

- The macOS 26.5 SDK lists `___chkstk_darwin` in `libcompiler_rt` and the other two in
  `libsystem_pthread`, for x86_64, arm64 and arm64e (probe `sdk/tbd`, R283,
  `results/20270102T053538Z-Mac16,12-25G83-disk.txt`).
- At run time all three are one address in `libsystem_pthread.dylib`, on macOS 26.6.2 and
  27.3.1, arm64 and x86_64 (probe `libsystem/stack-probe`, R460,
  `results/20270102T054741Z-Mac16,12-25G83-disk.txt` and
  `results/20270101T203131Z-Mac15,6-26C91-disk.txt`). That `libcompiler_rt`
  re-exports the name follows from the two together; no probe shows the re-export itself.

`Tests/images/userland/stack-probe.c` calls each name as clang's code does, and with a frame
larger than what is left of a small stack: that must fault in the guard page.

## Running them

`Tests/boot/smoke-programs.sh` boots a volume with the packages below and gives each program a
known input (ADR-1091). The caller names a
directory with the programs. x86_64 has fewer because
not every bottle is pinned for it.

| Architecture | Packages that run | Cases |
|---|---|---|
| arm64 | bzip2, cmark, expat, jq, leveldb, libpng, lua | 12 |
| x86_64 | bzip2, cmark, jq, lua | 8 |

This is not yet an unmodified Mac program under the final rule: they run because the trust cache
of the test lists their hashes, not by the rule for programs that others signed.
