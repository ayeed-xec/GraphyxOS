<!-- SPDX-License-Identifier: BSD-2-Clause -->
<!-- Copyright (c) 2026 The GRAPHYX Authors -->

# libsystem_configuration

`libsystem_configuration.dylib` is the client half of Apple's
libSystemConfiguration from the pinned configd-1405.120.5 tree
(`Services/configd`, APSL-2.0; ADR-145). It talks to the
`com.apple.SystemConfiguration.NetworkInformation` mach service over XPC
to fetch configuration data and generation numbers on behalf of
SystemConfiguration clients, and registers the `_libSC_info_fork_*`
atfork callbacks that mark the connection unavailable in a forked child
of a multithreaded parent.

Build: one source (`libSystemConfiguration_client.c`) from the pinned tree,
empty clean-room `vproc.h`/`vproc_priv.h` (included, unused), the shared
clean-room `xpc/private.h`. No `-undefined dynamic_lookup`. It links libxpc,
libdispatch, libsystem_trace, Libc, libsyscall, libpthread, libmalloc,
libclosure and libcompiler_rt; one import is recorded as a gap in
`Manifests/known-gaps.toml` (libxpc `_xpc_connection_create_mach_service`).
Install name `/usr/lib/system/libsystem_configuration.dylib`, version
1405.120.5.

Exports: 3 names on both targets (`_libSC_info_fork_child`,
`_libSC_info_fork_parent`, `_libSC_info_fork_prepare`); the other 33 of the
36 macOS exports come from source groups that are empty in this tag (see
`Docs/spec/libsystem_configuration-exports.md`). The server half and
configd are not part of this library. Expected exports are in
`Docs/spec/libsystem_configuration-exports.md`; the component test is
`Tests/userland/libsystem_configuration/`.
