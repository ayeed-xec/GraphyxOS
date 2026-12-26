<!-- SPDX-License-Identifier: BSD-2-Clause -->
<!-- Copyright (c) 2026 The GRAPHYX Authors -->

# libclosure source coverage

Pinned tree: `Libraries/libclosure` (libclosure-96, commit
`3668b0837f47be3cc1c404fb5e360f4ff178ca13`, APSL-2.0). The manifest builds
three C/C++ sources into `libsystem_blocks.dylib` on both targets:

- `data.c` (the six block classes, as zeroed data),
- `generic_helpers.c` (the `__Block_*` object helpers),
- `runtime.cpp` (the Blocks runtime).

`HAVE_OBJC=0` until objc4 is built (ADR-184), so `data.m`, the Objective-C classes behind the
six names, is not built, and neither are the `Blocks.alias` link aliases it needs.

Two local patches are applied, listed in `patches/series`:
`0001-runtime-without-libcxx.patch` replaces the C++ standard library
pair helpers with local code so `runtime.cpp` builds without libc++,
and `0002-nsblock-visibility-for-alias.patch` gives the NSBlock class
symbols of `data.m` default visibility for the aliases.

Not built: the upstream examples (`Examples/`), `RewriterBlockTest/`,
`escapeTests/` and `objectTests/` (upstream test programs), and
`objectTests/test.h`; none are part of the dylib.
