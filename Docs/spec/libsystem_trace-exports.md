<!-- SPDX-License-Identifier: BSD-2-Clause -->
<!-- Copyright (c) 2026 The GRAPHYX Authors -->

# libsystem_trace exports

Expected symbol list for `libsystem_trace.dylib`, built by forge from the
clean-room `Libraries/libsystem_trace/src` (`Docs/spec/libsystem_trace.md`,
`Docs/spec/os-signpost.md`, ADR-139, ADR-557). The component test enforces it against the built dylib and compiles
and runs the same sources on the build host for the behaviour checks. Mach-O
names carry a leading underscore. The built dylib exports **17** symbols on
`x86_64-graphyx` and **17** on `arm64-graphyx`, the same set on both targets.
Install name `/usr/lib/system/libsystem_trace.dylib`, current version
`1861.120.4`, compatibility version `1.0.0`, umbrella `System`.

## Exports

Both targets: `_OBJC_CLASS_$_OS_os_log`, `_OBJC_METACLASS_$_OS_os_log`,
  `__libtrace_fork_child`, `__libtrace_init`, `__os_log_default`,
  `__os_log_internal`, `__os_signpost_emit_with_name_impl`,
  `__os_trace_basesystem_storage_available`,
  `_os_log_create`, `_os_log_pack_send_and_compose`,
  `_os_log_send_and_compose`, `_os_log_shim_enabled`, `_os_log_type_enabled`,
  `_os_log_with_args_4syslog`, `_os_signpost_enabled`,
  `_os_signpost_id_generate`, `_os_signpost_id_make_with_pointer`

## Gap

This is the subset the `<os/log.h>` and `os/log_private.h` interfaces in
`Docs/spec/os-log.md` declare, and the signposts of
`Docs/spec/os-signpost.md`. Apple's `os_activity` and `os_trace` interfaces and Apple's private encoded-log entry points are not
part of this subset (ADR-139); no `.tbd` was used to choose the list.
