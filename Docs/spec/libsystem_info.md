<!-- SPDX-License-Identifier: BSD-2-Clause -->
<!-- Copyright (c) 2026 The GRAPHYX Authors -->

# libsystem_info: the name, user, group and interface lookup library

`libsystem_info.dylib` is Apple's `Libinfo-600` library, imported from the
pinned tree in `Libraries/libsystem_info` (APSL-2.0; ADR-152, ADR-140). It
implements the lookup functions in `<pwd.h>`, `<grp.h>`, `<netdb.h>`,
`<ifaddrs.h>`, `<fstab.h>`, `<membership.h>`, `<resolv.h>` and the NIS RPC
client the BSD sources provide.

## Sources

| Id | Source |
|---|---|
| I1 | `Libraries/libsystem_info` (pinned `Libinfo-600`, APSL-2.0): the eight subprojects the manifest builds |
| I2 | `Manifests/libsystem_info/patches/0001-0004` and `Manifests/libsystem_info/sources.md`: the build-copy patches and staged headers |
| I3 | `Manifests/libsystem_info/include/arpa/nameser.h`, `nameser.h`, `xpc/private.h`, `rpcsvc/yp.h`, `rpcsvc/yp_types.h`, `rpcsvc/yppasswd.h`: clean-room headers written from the pinned sources' usage and the DNS/RPC standards |

## Constants

- Install name `/usr/lib/system/libsystem_info.dylib`, compatibility version
  `1.0.0`. Current version `600.0.0`: taken from the Libinfo-600 tag as our
  own version (`Manifests/libsystem_info/manifest.toml`).
- Umbrella `System`. Built for `x86_64-graphyx` and `arm64-graphyx`.

## Behavior

- **Modules.** All eight subprojects build. `ds_module.c`,
  `darwin_directory.c` and `muser_module.c` compile empty because their
  private frameworks are not in the tree (ADR-155).
- **Visibility.** `-fvisibility=hidden`: only functions marked
  `LIBINFO_EXPORT` are exported (420 on each target,
  `Docs/spec/libsystem_info-exports.md`).
- **mDNS queries.** `lookup.subproj/mdns_module.c` uses the public
  `DNSServiceQueryRecord`; the private `kDNSServiceAttrAllowFailover`
  attribute and the unpublished `<dns.h>`/`<dns_util.h>` headers are dropped
  (ADR-140).
- **NIS wire types.** The aligned `nis.subproj/yp_prot.h` names keep the
  XDR encoding: `ypresp_*` encode `stat` then `val`/`key`, `ypmaplist` encodes
  `map` then `next`, and `ypbind_binding` is four address bytes then two
  port bytes (ADR-140).
- **Gaps.** Imports not provided by a built sibling are listed under
  `component = "libsystem_info"` in `Manifests/known-gaps.toml`.
