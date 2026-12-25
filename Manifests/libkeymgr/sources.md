<!-- SPDX-License-Identifier: BSD-2-Clause -->
<!-- Copyright (c) 2026 The GRAPHYX Authors -->

# libkeymgr source coverage

`Libraries/libkeymgr` is GRAPHYX's own code, written from `Docs/spec/keymgr.md` (ADR-136).
It is not a pinned tree: it has no upstream, no `PROVENANCE` and no patch, and Apple's keymgr
source was not opened for it.

The manifest builds two C sources into `libkeymgr.dylib` on both targets:

- `keymgr.c` (the five exported functions, the key records with their locks, and the
  per-thread tables; pthreads, C11 atomics and the C library only),
- `globals_darwin.c` (the Darwin layer: the library's globals, taken from `os_alloc_once`
  slot 9).

`globals.h` declares the layer's one function to `keymgr.c`. It is not installed, and no
header is staged or generated. No file in the folder is left unbuilt.

`Tests/host/libkeymgr_behaviour` compiles `keymgr.c` unchanged on the host, with its own
definition of the function `globals_darwin.c` provides.
