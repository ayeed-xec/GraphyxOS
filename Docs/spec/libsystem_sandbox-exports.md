<!-- SPDX-License-Identifier: BSD-2-Clause -->
<!-- Copyright (c) 2026 The GRAPHYX Authors -->

# libsystem_sandbox exports

Expected symbol list for `libsystem_sandbox.dylib`, clean-room BSD-2-Clause
code written from `Docs/spec/libsystem_sandbox.md` (ADR-149). Measured with
`llvm-nm -gUj` on the built dylib for each target; both targets export the
same **6** names.

## Exports

Both targets:

    `_sandbox_check`, `_sandbox_check_by_audit_token`,
    `_sandbox_extension_issue_file`, `_sandbox_free_error`, `_sandbox_init`,
    `_sandbox_init_with_parameters`

## Gaps

160 further names are not declared in the allowed sources (count: 160, to
be rerun under ADR-13).
