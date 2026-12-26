<!-- SPDX-License-Identifier: BSD-2-Clause -->
<!-- Copyright (c) 2026 The GRAPHYX Authors -->

# libsystem_info sources

`Libraries/libsystem_info` is Apple's pinned `Libinfo-600` tree (APSL-2.0;
provenance in `Manifests/libsystem_info/PROVENANCE` and ADR-152). The
manifest builds the eight subprojects the tree carries: `Libinfo`,
`dns.subproj`, `gen.subproj`, `lookup.subproj`, `membership.subproj`,
`nis.subproj`, `rpc.subproj` and `util.subproj`.

`ds_module.c` (DirectoryService), `darwin_directory.c` (DarwinDirectory)
and `muser_module.c` (MUSimpleQuery) are guarded by their framework macros
and compile empty: those private frameworks are not in the tree (ADR-155).

Public functions in the tree are marked `LIBINFO_EXPORT`, so the build uses
`-fvisibility=hidden`. Flags: `-Os -fno-builtin -fno-common -DINET6=1
-fno-stack-protector` with the warnings the tree needs disabled
(`-Wno-availability -Wno-deprecated-declarations -Wno-format-nonliteral
-Wno-unused-parameter -Wno-unused-function -Wno-parentheses
-Wno-pointer-sign`).

Headers staged by `[[generate]]` rules (nothing copied out of the tree):

- `arpa/nameser.h` and `nameser.h`: clean-room (`Manifests/libsystem_info/include`),
  the DNS names and types the resolver uses. `arpa/nameser_compat.h` comes from
  the pinned Libc tree.
- `resolv.h`, `asl.h`, `servers/bootstrap.h`: from `Manifests/Libc/include`.
- `notify.h`, `notify_keys.h`: from pinned `Services/Libnotify`.
- `dnsinfo.h`: from pinned `Services/configd/dnsinfo`.
- `dns_sd.h`, `dns_sd_private.h`: from pinned `Services/mDNSResponder/mDNSShared`.
- `xpc/private.h`: clean-room declaration of `xpc_create_from_plist`.
- `rpc/*.h`: from the pinned tree's `rpc.subproj` (12 headers); `rpcsvc/yp_prot.h`
  and `rpcsvc/ypclnt.h` from its `nis.subproj`; `rpcsvc/yp.h`, `rpcsvc/yp_types.h`
  and `rpcsvc/yppasswd.h` clean-room (`Manifests/libsystem_info/include/rpcsvc`).

Local patches are in `Manifests/libsystem_info/patches` (series applied to the
build copy; the pinned tree is untouched):

- `0001-guard-private-platform-headers.patch` (ADR-155): guards the
  `<os/feature_private.h>` and `<os/variant_private.h>` includes in
  `Libinfo/darwin_directory_enabled.h` with `DARWIN_DIRECTORY_AVAILABLE`.
- `0002-add-configuration-profile-includes.patch`: adds `<fcntl.h>`, `<stdio.h>`,
  `<sys/mman.h>` and `<sys/param.h>` to `gen.subproj/configuration_profile.c`
  for asprintf, snprintf, mmap and MAXPATHLEN.
- `0003-drop-private-mdns-attribute.patch` (ADR-140): drops the private
  `<dns.h>`/`<dns_util.h>` includes and uses the public `DNSServiceQueryRecord`
  fallback in `lookup.subproj/mdns_module.c`.
- `0004-align-yp-prototypes.patch` (ADR-140): aligns `nis.subproj/yp_prot.h`
  field and union names with what the tree's XDR encoders use, and drops the
  duplicate `struct dom_binding` that `ypinternal.h` defines.

Expected exports are in `Docs/spec/libsystem_info-exports.md` (422 symbols,
measured from the built dylib). The component test is
`Tests/userland/libsystem_info/`. Every import is exported by a library the dylib links; the circular ones are
upward links (ADR-184).
