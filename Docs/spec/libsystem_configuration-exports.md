<!-- SPDX-License-Identifier: BSD-2-Clause -->
<!-- Copyright (c) 2026 The GRAPHYX Authors -->

# libsystem_configuration exports

Expected symbol list for `libsystem_configuration.dylib`, built by forge from
the pinned configd-1405.120.5 tree (`Services/configd`, APSL-2.0; ADR-145).
Measured with `llvm-nm -gUj` on the built dylib for each target; both targets
export the same **3** names. These are the three `_libSC_info_fork_*`
callbacks registered with libSystem's atfork handling, the only global
symbols in the client source that Apple does not mark `__private_extern__`
(which hides them from the export table here exactly as it does on macOS).

## Exports

Both targets: `__libSC_info_fork_child`, `__libSC_info_fork_parent`, `__libSC_info_fork_prepare`

## Gaps

The member table's 36 macOS exports cannot be reached from the pinned tree:
the `DNSConfiguration/`, `NetworkInformation/` and `ConfigAgentInformation/`
source groups are empty in configd-1405.120.5, so the functions they defined
are absent (33 names, export-subset gap; the same subset rule as ADR-152).
The client's `libSC_info_available`, `libSC_info_client_create`,
`libSC_info_client_release` and `libSC_send_message_with_reply_sync`, and
the server's `libSC_info_server_*` functions, are `__private_extern__` and
stay hidden. One import is recorded in `Manifests/known-gaps.toml`:
`_xpc_connection_create_mach_service` (libxpc).
