<!-- SPDX-License-Identifier: BSD-2-Clause -->
<!-- Copyright (c) 2026 The GRAPHYX Authors -->

# libsystem_dnssd

`libsystem_dnssd.dylib` is the DNS-SD client library from the pinned
mDNSResponder-2881.120.11 tree (`Services/mDNSResponder/mDNSShared`,
Apache-2.0 with BSD-3-Clause parts; ADR-147). Applications use it to
register, browse and resolve services over DNS-SD (`dns_sd.h`):
`DNSServiceRegister`, `DNSServiceBrowse`, `DNSServiceResolve`,
`DNSServiceGetAddrInfo`, `DNSServiceQueryRecord`, `DNSServiceProcessResult`,
`DNSServiceSetDispatchQueue`, the `TXTRecord*` helpers and the SPI
`*Internal`, `*WithAttribute` and `DNSServiceGetProperty` entry points.

Structure:

- **dnssd_clientstub.c** builds one request per call, connects to
  mDNSResponder's local IPC socket, writes the request header and body,
  reads the reply on `DNSServiceProcessResult` (or a dispatch source when
  `DNSServiceSetDispatchQueue` is used) and invokes the application's
  callback.
- **dnssd_clientlib.c** implements the in-memory TXT record container.
- **dnssd_ipc.c / dnssd_errstring.c** encode and decode the IPC TLV
  payloads and map error codes to strings.

Build: four sources from the pinned tree with `-DMDNS_NO_STRICT=1` (the
source's own non-macOS allocator path). No `-undefined dynamic_lookup`. It
links Libc, libsyscall, libpthread, libmalloc, libdispatch, libsystem_trace,
libsystem_asl, libplatform, libclosure and libcompiler_rt; no gaps. Install
name `/usr/lib/system/libsystem_dnssd.dylib`, version 2881.120.11.

Expected exports are in `Docs/spec/libsystem_dnssd-exports.md` (76 names:
61 API/SPI plus 15 internal IPC TLV helpers, both targets). The component
test is `Tests/userland/libsystem_dnssd/`.
