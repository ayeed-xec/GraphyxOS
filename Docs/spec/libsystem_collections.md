<!-- SPDX-License-Identifier: BSD-2-Clause -->
<!-- Copyright (c) 2026 The GRAPHYX Authors -->

# libsystem_collections

`libsystem_collections.dylib` is the map and set portion of libplatform as a
separate libSystem member: the `os_map_*` and `os_set_*` collections from the
pinned Libc tree (`Libraries/Libc/collections`, APSL-2.0; ADR-142). The
sources are Apple's own `collections_map.c` and `collections_set.c`, which
include their `.in.c` templates and instantiate the four map key types
(32, 64, 128 and string) and three set types (32, 64 and string pointers).

Structure: `collections_utilities.h` holds the shared open-addressed table
(`os_common_*`); the generated instantiations only rename those helpers.
They take a table pointer the caller owns (the `os_map_t`/`os_set_t` is a
fixed inline header, no allocation), call `os_map_str_hash` and
`os_map_str_key_equals` from libplatform for string keys, and use blocks for
`foreach` callbacks (libsystem_blocks).

Build: the manifest stages the public `os/collections*.h` headers from the
pinned `PublicHeader` directory and a clean-room `os/base_private.h` (the
tree does not ship it; the two branch-hint macros are ours). No local
patches. It links Libc, libplatform, libsystem_blocks and libcompiler_rt,
and has no undefined imports.

Expected exports are in `Docs/spec/libsystem_collections-exports.md` (57
names, both targets). The component test is
`Tests/userland/libsystem_collections/`.
