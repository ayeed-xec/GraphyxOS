<!-- SPDX-License-Identifier: BSD-2-Clause -->
<!-- Copyright (c) 2026 The GRAPHYX Authors -->

# libsystem_collections exports

Expected symbol list for `libsystem_collections.dylib`, built by forge from the
pinned Libc collections sources (`Libraries/Libc/collections`). The names
come from those sources (`collections_map.in.c`, `collections_set.in.c`) and
are the map and set families macOS's `libsystem_collections.dylib` exports
(57 names, measured with `llvm-nm -gUj` on both targets).

## Exports

Both targets: `_os_map_128_clear`, `_os_map_128_count`, `_os_map_128_delete`,
  `_os_map_128_destroy`, `_os_map_128_find`, `_os_map_128_foreach`,
  `_os_map_128_init`, `_os_map_128_insert`, `_os_map_32_clear`,
  `_os_map_32_count`, `_os_map_32_delete`, `_os_map_32_destroy`,
  `_os_map_32_find`, `_os_map_32_foreach`, `_os_map_32_init`,
  `_os_map_32_insert`, `_os_map_64_clear`, `_os_map_64_count`,
  `_os_map_64_delete`, `_os_map_64_destroy`, `_os_map_64_find`,
  `_os_map_64_foreach`, `_os_map_64_init`, `_os_map_64_insert`,
  `_os_map_str_clear`, `_os_map_str_count`, `_os_map_str_delete`,
  `_os_map_str_destroy`, `_os_map_str_entry`, `_os_map_str_find`,
  `_os_map_str_foreach`, `_os_map_str_init`, `_os_map_str_insert`,
  `_os_set_32_ptr_clear`, `_os_set_32_ptr_count`, `_os_set_32_ptr_delete`,
  `_os_set_32_ptr_destroy`, `_os_set_32_ptr_find`, `_os_set_32_ptr_foreach`,
  `_os_set_32_ptr_init`, `_os_set_32_ptr_insert`, `_os_set_64_ptr_clear`,
  `_os_set_64_ptr_count`, `_os_set_64_ptr_delete`,
  `_os_set_64_ptr_destroy`, `_os_set_64_ptr_find`, `_os_set_64_ptr_foreach`,
  `_os_set_64_ptr_init`, `_os_set_64_ptr_insert`, `_os_set_str_ptr_clear`,
  `_os_set_str_ptr_count`, `_os_set_str_ptr_delete`,
  `_os_set_str_ptr_destroy`, `_os_set_str_ptr_find`,
  `_os_set_str_ptr_foreach`, `_os_set_str_ptr_init`,
  `_os_set_str_ptr_insert`

## Gaps

None: the two Libc collections sources define all 57 exports and need only
Libc, libplatform and libsystem_blocks.
