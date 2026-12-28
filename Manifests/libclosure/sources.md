<!-- SPDX-License-Identifier: BSD-2-Clause -->
<!-- Copyright (c) 2026 The GRAPHYX Authors -->

# libclosure source coverage

Pinned tree: `Libraries/libclosure` (libclosure-96, commit
`3668b0837f47be3cc1c404fb5e360f4ff178ca13`, APSL-2.0). The manifest builds
three sources into `libsystem_blocks.dylib` on both targets:

- `data.m` (the six block classes, subclasses of `NSObject`),
- `generic_helpers.c` (the `__Block_*` object helpers),
- `runtime.cpp` (the Blocks runtime).

`HAVE_OBJC=1`, as in Apple's build (ADR-270). `Blocks.alias` gives the linker the
`_NSConcrete*Block` names of the classes, and `data.c`, the zeroed data that stands for them
without an Objective-C runtime, is not built. The library links libobjc upward.

Two local patches are applied, listed in `patches/series`:
`0001-runtime-without-libcxx.patch` replaces the C++ standard library
pair helpers with local code so `runtime.cpp` builds without libc++,
and `0002-nsblock-visibility-for-alias.patch` gives the NSBlock class
symbols of `data.m` default visibility for the aliases.

Not built: the upstream examples (`Examples/`), `RewriterBlockTest/`,
`escapeTests/` and `objectTests/` (upstream test programs), and
`objectTests/test.h`; none are part of the dylib.
