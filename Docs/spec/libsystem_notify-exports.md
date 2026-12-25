<!-- SPDX-License-Identifier: BSD-2-Clause -->
<!-- Copyright (c) 2026 The GRAPHYX Authors -->

# libsystem_notify exports

Expected symbol list for `libsystem_notify.dylib`, built by forge from the pinned
Apple `Libnotify-348.120.4` tree in `Services/Libnotify`
(`Manifests/libsystem_notify/sources.md`, ADR-138). The list is the public and
private client interface `notify.h` and `notify_private.h` mark `OS_EXPORT`;
the component test enforces it against the built dylib. Mach-O names carry a
leading underscore. The built dylib exports **23** symbols on `x86_64-graphyx`
and **23** on `arm64-graphyx` (measured with `llvm-nm -gUj`), the same set on
both targets. The install name is
`/usr/lib/system/libsystem_notify.dylib`, current version `348.120.4`,
compatibility version `1.0.0`, umbrella `System`.

## Exports

Both targets: `__notify_fork_child`, `_notify_cancel`, `_notify_check`,
  `_notify_dump_status`, `_notify_get_event`, `_notify_get_state`,
  `_notify_is_valid_token`, `_notify_monitor_file`, `_notify_peek`,
  `_notify_post`, `_notify_register_check`, `_notify_register_dispatch`,
  `_notify_register_file_descriptor`, `_notify_register_mach_port`,
  `_notify_register_plain`, `_notify_register_signal`, `_notify_resume`,
  `_notify_resume_pid`, `_notify_set_options`, `_notify_set_state`,
  `_notify_simple_post`, `_notify_suspend`, `_notify_suspend_pid`

## Gap

The server-side `_notify_lib_*` helpers and the table helpers are declared
`__private_extern__` (hidden) and are not exported; a future notifyd member
reaches them through `Services/Libnotify/libnotify.h`. The XPC event
publisher registration in `libnotify.c` returns `NOTIFY_STATUS_FAILED`
(ADR-138) because our libxpc has no event publisher.

The link gaps are not exports: see the `libsystem_notify` entries in
`Manifests/known-gaps.toml` (dyld 4, libsystem_collections 16,
libsystem_darwin 1, libxpc 1 on each target), which `forge check-links` reports
until those members are built.
