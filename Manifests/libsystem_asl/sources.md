<!-- SPDX-License-Identifier: BSD-2-Clause -->
<!-- Copyright (c) 2026 The GRAPHYX Authors -->

# libsystem_asl sources

`Libraries/libsystem_asl` is Apple's pinned `syslog-406` tree (APSL-2.0;
provenance in `Manifests/libsystem_asl/PROVENANCE` and ADR-152). The
manifest builds the `libsystem_asl` target's 14 C files plus
`aslcommon/asl_common.c`, `aslcommon/asl_memory.c` and the MIG interface
`aslcommon/asl_ipc.defs` (client side, generated with `mig`).

Headers staged by `[[generate]]` rules (nothing copied out of the tree):

- `notify.h`, `notify_keys.h`: pinned `Services/Libnotify`.
- `membership.h`, `membershipPriv.h`, `pwd.h`, `servers/bootstrap.h`:
  `Manifests/Libc/include` (clean-room).
- `bootstrap_priv.h`: `Manifests/Libc/include` (clean-room, from xnu's
  `libbootstrap.c` callers).
- `os/variant_private.h`, `os/assumes.h`: pinned `Libraries/Libc`.
- `os/lock_private.h`: pinned `Libraries/libplatform/private`.
- `configuration_profile.h`: pinned
  `Libraries/libsystem_info/gen.subproj` (`configuration_profile_copy_property_list`).
- `xpc/private.h`: clean-room (`Manifests/libsystem_info/include`), declaring
  the libxpc calls ASL makes that libxpc does not export yet.

Local patches are in `Manifests/libsystem_asl/patches` (series applied to the
build copy; the pinned tree is untouched):

- `0001-drop-os-activity.patch` (ADR-141): drops the `<os/activity.h>` include
  and the `os_activity_get_identifier` call in `asl.c`. `os/activity.h` is
  not in the tree's libplatform and the auxiliary key is optional metadata.
- `0002-return-match-list.patch` (ADR-141): `asl_msg_list_match` returns the
  matched list it built (`out`) instead of the count `n` when the count
  reaches the caller's limit.

Flags: `-Os -fexceptions -fno-builtin -fno-common` with the warnings the tree
needs disabled (`-Wno-availability -Wno-deprecated-declarations
-Wno-unused-function -Wno-format -Wno-unused-variable`). `private_headers =
true` because the tree's private headers are staged next to its sources.

Expected exports are in `Docs/spec/libsystem_asl-exports.md` (256 symbols,
measured from the built dylib). The component test is
`Tests/userland/libsystem_asl/`. Imports not provided by a built sibling are
listed per target in `Manifests/known-gaps.toml` (libxpc Mach-service and
pipe calls, libsystem_configuration's configuration-profile reader,
libsystem_darwin's `os_variant_is_basesystem`, Libc's
`bootstrap_look_up2`/`fls`, libunwind's `__Unwind_Resume`).
