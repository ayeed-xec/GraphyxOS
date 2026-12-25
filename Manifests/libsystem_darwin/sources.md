<!-- SPDX-License-Identifier: BSD-2-Clause -->
<!-- Copyright (c) 2026 The GRAPHYX Authors -->

# libsystem_darwin sources

The `os_variant_*`, `os_bsd_*`, `os_ctl_*`, `os_errno`, `os_stdio`,
`os_stdlib`, `os_string`, boot-argument, Mach-message and directory-stat
helpers are Apple's own sources in the pinned Libc tree
(`Libraries/Libc/libdarwin`, APSL-2.0; provenance in `Manifests/Libc/PROVENANCE`
and ADR-152; ADR-143). The manifest compiles twelve translation units:

- `bsd.c` — `_os_parse_boot_arg_*`, `_os_enumerate_boot_args*` and the
  `_sysctl_get_data_np`/`_sysctlbyname_get_data_np` readers.
- `ctl.c` — `_os_subcommand_main` and its `__TEXT,__subcommands` section scan.
- `dirstat.c`, `dirstat_collection.c` — `_dirstat_np`, `_dirstatat_np` and
  the internal directory-stat file-id set used by `_dirstat_np`.
- `err.c`, `stdio.c`, `stdlib.c`, `string.c` — `_err_np`, `_errc_np`,
  `_warn_np`, `_verr_np`, `_verrc_np`, `_vwarn_np`, `_fcheck_np`, `_dup_np`,
  `_close_drop_np`, `_xferfd_np`, `_memdup_np`, `_zsnprintf_np`,
  `_strerror_np`, `_sysctl_get_data_np` and the rest of the `*_np` family.
- `exception.c`, `mach.c` — `_os_assert_mach`, Mach port and message
  descriptions, crash-reporter port helpers.
- `init.c` — `___libdarwin_init`.
- `variant.c` — `_os_variant_*` (`is_basesystem`, `is_darwinos`,
  `is_recovery`, `has_internal_diagnostics`,
  `allows_internal_security_policies`, `copy_description`, …), boot-argument
  enumeration and parsing.

One local patch to the pinned tree, in `Manifests/Libc/patches` (ADR-143):
`0008-libdarwin-drop-apfs-dirstat.patch` drops the `<apfs/apfs_fsctl.h>`
include (and `HAS_APFS`) that no published source defines, the same gap as
ADR-137 for libremovefile; the fallback directory-stat path every non-APFS
filesystem takes remains.

Headers staged by `[[generate]]` rules: `dirstat.h` and `dirstat_collection.h`
(pinned `libdarwin/h`), `os/variant_private.h`, `os/boot_mode_private.h`,
`os/assumes.h`, `os/linker_set.h` (pinned Libc), `os/lock_private.h` (pinned
libplatform), `os/log.h` and `os/log_private.h` (pinned libsystem_trace),
`System/sys/csr.h`, `System/machine/cpu_capabilities.h`, `mach-o/loader.h` and
`architecture/byte_order.h` (pinned xnu), `xpc/private.h` (from
`Manifests/libsystem_info/include`), `servers/bootstrap.h` and
`bootstrap_priv.h` (clean-room `Manifests/Libc/include`), `mach-o/getsect.h`
(clean-room `Manifests/libSystem-headers/include`, now also declaring
`getsectdatafromheader_64`).

Clean-room headers in `Manifests/libsystem_darwin/include`: `mach-o/ldsyms.h`
(`_mh_execute_header`), `os/transaction_private.h` and `bsm/libbsm.h` (empty;
the tree ships neither and libdarwin does not call them), and
`darwin_internal_prefix.h`, force-included for every source, which sets
`OS_CRASH_ENABLE_EXPERIMENTAL_LIBTRACE`, includes `<mach/kern_return.h>` for
`os/assumes.h` and declares `_os_xbs_chrooted` (exported by
libsystem_kernel).

Flags: `-Os -fexceptions -fno-builtin` with `-Wno-availability
-Wno-deprecated-declarations -Wno-unused-function -Wno-format`.

Links libplatform, libclosure, Libc, libsyscall, libpthread, libmalloc,
libdispatch, libxpc, libunwind, libsystem_trace and libcompiler_rt. Five
undefined imports per target remain as gaps in `Manifests/known-gaps.toml`:
dyld `__dyld_get_image_slide`, `_getsectdatafromheader_64`; Libc
`_bootstrap_strerror`; libsystem_trace `__os_trace_basesystem_storage_available`;
libxpc `_xpc_create_from_plist`. Expected exports are in
`Docs/spec/libsystem_darwin-exports.md` (75 names, both targets); the component
test is `Tests/userland/libsystem_darwin/`.
