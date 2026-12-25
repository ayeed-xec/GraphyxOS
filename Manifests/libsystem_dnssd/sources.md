<!-- SPDX-License-Identifier: BSD-2-Clause -->
<!-- Copyright (c) 2026 The GRAPHYX Authors -->

# libsystem_dnssd sources

The DNS-SD client library from the pinned mDNSResponder-2881.120.11 tree
(`Services/mDNSResponder/mDNSShared`,
`c16f1a866d44a39570f4d738688ce14a228f44bf`, Apache-2.0 with BSD-3-Clause
parts; provenance in `Manifests/mDNSResponder/PROVENANCE`; ADR-147). Four
translation units:

- `dnssd_clientstub.c` — the `DNSService*` client API: opens the local IPC
  socket to mDNSResponder, sends requests, reads replies and dispatches
  callbacks.
- `dnssd_clientlib.c` — the `TXTRecord*` helpers (pure data functions).
- `dnssd_ipc.c` — IPC TLV encode/decode helpers and `DNSServiceErrorCodeToString`.
- `dnssd_errstring.c` — error-code string table.

No local patches. Flags: `-Os -fexceptions -fno-builtin -fblocks
-DMDNS_NO_STRICT=1` with `-Wno-availability -Wno-deprecated-declarations
-Wno-unused-function -Wno-format`. `MDNS_NO_STRICT` selects the source's own
non-macOS allocator path (plain `malloc`); the strict path includes
`mDNSMacOSX/secure_coding/strict.h`, which the pinned tree does not ship.

Headers come straight from the tree (`include_dirs = ["mDNSShared",
"mDNSCore"]`): `dns_sd.h`, `dns_sd_private.h`, `dns_sd_internal.h`,
`dnssd_ipc.h`, `dnssd_clientstub.h`, `dnssd_errstring.h`, `general.h`,
`mdns_strict.h`, `SCCSVersioning.h`. Dependencies bring xnu and Libc
headers, CoreFoundation and CarbonHeaders headers (`mdns_strict.h` includes
`CoreFoundation/CoreFoundation.h`, whose `libkern/OSTypes.h` needs
`MacTypes.h`), and libsystem_trace headers for `os/log.h`.

Links Libc, libsyscall, libpthread, libmalloc, libdispatch, libsystem_trace,
libsystem_asl (for `_syslog$DARWIN_EXTSN`), libplatform, libclosure and
libcompiler_rt. `forge check-links` reports no gaps. Expected exports are in
`Docs/spec/libsystem_dnssd-exports.md` (76 names, both targets); the
component test is `Tests/userland/libsystem_dnssd/`.
