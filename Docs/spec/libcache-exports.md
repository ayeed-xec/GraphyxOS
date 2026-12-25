<!-- SPDX-License-Identifier: BSD-2-Clause -->
<!-- Copyright (c) 2026 The GRAPHYX Authors -->

# libcache exports

Expected symbol list for `libcache.dylib`, clean-room BSD-2-Clause code
written from `Docs/spec/libcache.md` (ADR-151). Measured with
`llvm-nm -gUj` on the built dylib for each target; both targets export the
same **14** names.

## Exports

Both targets:

    `_cache_create`, `_cache_destroy`, `_cache_get_and_retain`,
    `_cache_hash_byte_string`, `_cache_key_hash_cb_cstring`,
    `_cache_key_hash_cb_integer`, `_cache_key_is_equal_cb_cstring`,
    `_cache_key_is_equal_cb_integer`, `_cache_release_cb_free`,
    `_cache_release_value`, `_cache_remove`, `_cache_set_and_retain`,
    `_cache_value_make_nonpurgeable_cb`, `_cache_value_make_purgeable_cb`

## Gaps

20 further names are not defined in the manual pages (count: 20, to be
rerun under ADR-13).
