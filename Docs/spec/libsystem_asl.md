<!-- SPDX-License-Identifier: BSD-2-Clause -->
<!-- Copyright (c) 2026 The GRAPHYX Authors -->

# libsystem_asl: the ASL logging library and syslog(3)

`libsystem_asl.dylib` is Apple's ASL message library from the pinned
`syslog-406` tree in `Libraries/libsystem_asl` (APSL-2.0; ADR-141). It
implements the `<asl.h>` interface (message objects, clients, local stores and
searches) and the classic `<syslog.h>` entry points, which it shims onto ASL
clients (`src/syslog.c`); it also hosts the multi-threaded-send shim
(`asl_mt_shim.c`) that hands messages to aslmanager over a privileged XPC
pipe, and the shared client/store helpers in `aslcommon/` (including the
MIG-generated `asl_ipc.defs` interface).

## Sources

`Manifests/libsystem_asl/manifest.toml` compiles 14 files from
`libsystem_asl.tproj/src` (asl.c, asl_client.c, asl_core.c, asl_fd.c,
asl_file.c, asl_legacy1.c, asl_msg.c, asl_msg_list.c, asl_mt_shim.c,
asl_object.c, asl_store.c, asl_string.c, asl_util.c, syslog.c) plus
`aslcommon/asl_common.c`, `aslcommon/asl_memory.c` and the `asl_ipc.defs`
client stubs. The install name is `/usr/lib/system/libsystem_asl.dylib`,
current version 406.0.0, compatibility version 1.0.0, umbrella `System`
(`Docs/spec/libSystem-members.md`).

## Constants and interfaces

The public surface is `<asl.h>`: `ASL_API_VERSION` 20150225, the
`ASL_LEVEL_*` levels, `ASL_KEY_*` message keys, `ASL_FILTER_MASK_*` filter
masks, and the `asl_*` object functions measured in
`Docs/spec/libsystem_asl-exports.md`. The syslog shim keeps the
`_syslog$DARWIN_EXTSN` variant alias.

## Behaviour

- A client holds output filters and a message cache; `asl_open` creates the
  default client lazily on first use, and the syslog shim shares one client
  (`_syslog_asl_client`).
- Messages are built with key/value pairs, sent to the server side through
  the store file descriptors when configured, or recorded in local files
  (`asl_file.c`, `asl_store.c`) with the same on-disk format Apple uses.
- `asl_msg_list_match` stops on the requested count or a timeout and returns
  the list built so far (local patch `0002-return-match-list`: the tree
  returned the match count in the two stop conditions, which does not compile
  and would have discarded the matched messages; the function's own end
  returns the list).
- The multi-threaded shim (`asl_mt_shim.c`) serializes sends on
  `os_unfair_lock`, forks a helper on first send (`_asl_mt_shim_fork_child`)
  and hands messages to the messagetracer daemon over a privileged XPC pipe.

## Local patches

`Manifests/libsystem_asl/patches/` (ADR-141):

1. `0001-drop-os-activity.patch` — asl.c includes `<os/activity.h>` and
   threads an `os_activity_id_t` through messages; the tree's libplatform has
   no os/activity implementation, so the patch drops the include, the field
   and the OSActivityID option block. Nothing on the send path reads them.
2. `0002-return-match-list.patch` — the `asl_msg_list_match` stop conditions
   above.

## Gaps

`forge check-links` passes with 9 undefined symbols per target, recorded in
`Manifests/known-gaps.toml` under `libsystem_asl` (see
`Docs/spec/libsystem_asl-exports.md`): the privileged messagetracer pipe
(libxpc), the configuration-profile reader (libsystem_info),
`_os_variant_is_basesystem` (libsystem_darwin), `_bootstrap_look_up2` and
`_fls` (Libc) and `__Unwind_Resume` (libunwind). Until a notifyd/aslmanager
member listens, sends fail quietly the same way Apple's client behaves when
the daemon is absent; the local store and file paths work without it.
