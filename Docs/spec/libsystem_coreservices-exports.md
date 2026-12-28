<!-- SPDX-License-Identifier: BSD-2-Clause -->
<!-- Copyright (c) 2026 The GRAPHYX Authors -->

# libsystem_coreservices exports

Expected symbol list for `libsystem_coreservices.dylib`, clean-room
BSD-2-Clause code written from `Docs/spec/libsystem_coreservices.md`
(ADR-150). Measured with `llvm-nm -gUj` on the built dylib for each target;
both targets export the same **7** names.

## Exports

Both targets:

    `_NSGetNextSearchPathEnumeration`, `_NSStartSearchPathEnumeration`,
    `__dirhelper`, `__libcoreservices_fork_child`, `__set_user_dir_suffix`,
    `_sysdir_get_next_search_path_enumeration`,
    `_sysdir_start_search_path_enumeration`

These are Mach-O symbol names: the callers in Libraries/libSystem/init.c
and the callers in Frameworks/Security declare C functions _dirhelper,
_libcoreservices_fork_child and _set_user_dir_suffix, which the toolchain
prefixes with one more underscore.

## Gaps

11 further names are not declared in the allowed sources (count: 11, to be
rerun under ADR-13).
