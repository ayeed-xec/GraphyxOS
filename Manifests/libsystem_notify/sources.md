<!-- SPDX-License-Identifier: BSD-2-Clause -->
<!-- Copyright (c) 2026 The GRAPHYX Authors -->

# libsystem_notify sources

`Services/Libnotify` is Apple's pinned `Libnotify` tree, tag
`Libnotify-348.120.4` (APSL-2.0; provenance in `Manifests/Libnotify/PROVENANCE`).
No source is copied into `Libraries/libsystem_notify`, which holds only this
component's note.

`manifest.toml` builds the `libnotify` Xcode target's sources
`Services/Libnotify/Libnotify.xcodeproj` lists for `libsystem_notify`:
`notify_ipc.defs`, `notify_old_ipc.defs`, `notify_client.c`, `libnotify.c` and
`table.c`. The `notify_probes.d` DTrace probes are not run by forge, so the
manifest stages `notify_probes.h` with the `NOTIFY_*` probes and their
`*_ENABLED()` tests defined as no-ops (0). `bootstrap_priv.h` and
`servers/bootstrap.h` come from `Manifests/Libc/include`, and `notify.h` and
`notify_keys.h` are staged by Libc via its own generate steps; this component
does not export headers.

Flags follow `xcodeconfig/libnotify.xcconfig`: `-Os -fblocks -fno-builtin
-fno-common -std=gnu11 -D__DARWIN_NON_CANCELABLE=1 -fno-stack-protector` with
`-Wno-availability -Wno-unused-parameter -Wno-unused-macros -Wno-cast-qual`.
`-Os` stands in for the xcconfig debug `-O0` the release build does not use.

Local patches are in `Manifests/Libnotify/patches` (series applied to the
build copy; the pinned tree is untouched):

- `0001-use-public-xpc-and-drop-undocumented-spis.patch` (ADR-138): includes
  `<xpc/xpc.h>` instead of `<xpc/private.h>`, makes the server-side XPC event
  publisher path return `NOTIFY_STATUS_FAILED`, and makes the entitlement
  check return false. Those paths use XPC SPIs GRAPHYX's libxpc does not
  export; the event publisher is notifyd-only.

Expected exports are in `Docs/spec/libsystem_notify-exports.md`; the
component test is `Tests/userland/libsystem_notify/`. Every import is exported by a library the dylib links; the circular ones are
upward links (ADR-184).
