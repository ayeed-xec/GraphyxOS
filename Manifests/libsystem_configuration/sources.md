<!-- SPDX-License-Identifier: BSD-2-Clause -->
<!-- Copyright (c) 2026 The GRAPHYX Authors -->

# libsystem_configuration sources

The client half of Apple's libSystemConfiguration from the pinned
configd-1405.120.5 tree (`Services/configd`,
`libSystemConfiguration/libSystemConfiguration_client.c`, APSL-2.0;
provenance in `Manifests/configd/PROVENANCE`; ADR-145). One source file:
the XPC client for the NetworkInformation service and the three
`_libSC_info_fork_*` atfork callbacks.

The server source `libSystemConfiguration_server.c` is not built: it needs
the full SystemConfiguration.fproj header set and CoreFoundation, and its
functions are `__private_extern__` (hidden), so it adds no exports. The
`DNSConfiguration/`, `NetworkInformation/` and `ConfigAgentInformation/`
groups are empty in this tag.

Clean-room headers: `include/vproc.h` and `include/vproc_priv.h` are empty
because the client includes them but calls no vproc function and Apple
publishes no vproc header. `xpc/private.h` is the shared clean-room header
from `Manifests/libsystem_info/include`.

Flags: `-Os -fexceptions -fno-builtin -fblocks` with `-Wno-availability
-Wno-deprecated-declarations -Wno-unused-function -Wno-format`.

Links libxpc, libdispatch, libsystem_trace, Libc, libsyscall, libpthread,
libmalloc, libclosure and libcompiler_rt; `_dispatch_is_fork_of_multithreaded_parent`
resolves to `__dispatch_is_fork_of_multithreaded_parent` in libdispatch.
One undefined import per target remains as a gap in
`Manifests/known-gaps.toml`: libxpc `_xpc_connection_create_mach_service`.
Expected exports are in `Docs/spec/libsystem_configuration-exports.md`
(3 names, both targets); the component test is
`Tests/userland/libsystem_configuration/`.
