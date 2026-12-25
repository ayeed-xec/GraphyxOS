<!-- SPDX-License-Identifier: BSD-2-Clause -->
<!-- Copyright (c) 2026 The GRAPHYX Authors -->

# libsystem_collections sources

The map and set collections are Apple's own sources in the pinned Libc tree
(`Libraries/Libc/collections`, APSL-2.0; provenance in `Manifests/Libc/PROVENANCE`
and ADR-152). The manifest compiles the two generated translation units:

- `Source/collections_map.c` (includes `collections_map.in.c`): the 32, 64,
  128 and string-key `os_map_*` families (33 symbols).
- `Source/collections_set.c` (includes `collections_set.in.c`): the 32, 64
  and string-pointer `os_set_*` families (24 symbols).

Headers staged by `[[generate]]` rules from
`Libraries/Libc/collections/PublicHeader` into `os/`: `collections.h`,
`collections_map.h`, `collections_set.h`, `_collections_map.h`,
`_collections_set.h`, `_collections_map.in.h`, `_collections_set.in.h`.

The tree does not ship `os/base_private.h`, which the public headers include.
`Manifests/libsystem_collections/include/os/base_private.h` is a clean-room
header defining only the two branch hints (`os_likely`, `os_unlikely`); the
collections sources use no other macro from it.

No local patches. Flags: `-Os -fexceptions -fno-builtin` with
`-Wno-availability -Wno-deprecated-declarations -Wno-unused-function`.

Links libsystem_platform, libsystem_blocks, libsystem_c, libsystem_kernel,
libsystem_pthread, libsystem_malloc and libcompiler_rt; five undefined
imports, all exported by those siblings (`os_map_str_hash`,
`os_map_str_key_equals`, `_Block_copy`, `_Block_release`,
`___stack_chk_fail`). Expected exports are in
`Docs/spec/libsystem_collections-exports.md` (57 names, both targets); the
component test is `Tests/userland/libsystem_collections/`.
