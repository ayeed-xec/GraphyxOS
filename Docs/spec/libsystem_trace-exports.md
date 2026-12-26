<!-- SPDX-License-Identifier: BSD-2-Clause -->
<!-- Copyright (c) 2026 The GRAPHYX Authors -->

# libsystem_trace exports

Expected symbol list for `libsystem_trace.dylib`, built by forge from the
clean-room `Libraries/libsystem_trace/src/trace.c` (`Docs/spec/libsystem_trace.md`,
ADR-139). The component test enforces it against the built dylib and compiles
and runs the same source on the build host for the behaviour checks. Mach-O
names carry a leading underscore. The built dylib exports **11** symbols on
`x86_64-graphyx` and **11** on `arm64-graphyx`, the same set on both targets.
Install name `/usr/lib/system/libsystem_trace.dylib`, current version and
compatibility version `1.0.0`, umbrella `System`.

## Exports

Both targets: `__libtrace_fork_child`, `__libtrace_init`, `__os_log_default`,
  `__os_log_internal`, `__os_trace_basesystem_storage_available`,
  `_os_log_create`, `_os_log_pack_send_and_compose`,
  `_os_log_send_and_compose`, `_os_log_shim_enabled`, `_os_log_type_enabled`,
  `_os_log_with_args_4syslog`

## Gap

This is the subset the `<os/log.h>` and `os/log_private.h` interfaces in
`Docs/spec/os-log.md` declare. Apple's `os_activity`, `os_signpost` and
`os_trace` interfaces and Apple's private encoded-log entry points are not
part of this subset (ADR-139); no `.tbd` was used to choose the list.
