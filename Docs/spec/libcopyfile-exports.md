<!-- SPDX-License-Identifier: BSD-2-Clause -->
<!-- Copyright (c) 2026 The GRAPHYX Authors -->

# libcopyfile exports

Expected symbol list for `libcopyfile.dylib`, built by forge from the pinned
copyfile-240 tree (`Libraries/libcopyfile`, APSL-2.0; ADR-144). Measured with
`llvm-nm -gUj` on the built dylib for each target; both targets export the
same **11** names (`copyfile(3)` and the `xattr_flags(3)` helpers; the test
programs in the tree's `copyfile_test` are not part of the library).

## Exports

Both targets: `_copyfile`, `_copyfile_state_alloc`, `_copyfile_state_free`, `_copyfile_state_get`, `_copyfile_state_set`, `_fcopyfile`, `_xattr_flags_from_name`, `_xattr_intent_with_flags`, `_xattr_name_with_flags`, `_xattr_name_without_flags`, `_xattr_preserve_for_intent`

## Gaps

One symbol per target is left undefined (`Manifests/known-gaps.toml`,
`forge check-links`): `__xpc_runtime_is_app_sandboxed` (libxpc), which
`xattr_flags.c` calls to skip sandboxed processes. Everything else resolves
against the linked libSystem libraries. The quarantine path of `copyfile.c`
is compiled out by local patch `0001` (libquarantine is not part of GRAPHYX;
ADR-144).
