<!-- SPDX-License-Identifier: BSD-2-Clause -->
<!-- Copyright (c) 2026 The GRAPHYX Authors -->

# libcopyfile sources

Apple's `copyfile(3)` library from the pinned copyfile-240 tree
(`Libraries/libcopyfile`, `46dd0694eadf491ac930d359a4d945da2aaa1954`,
APSL-2.0; provenance in `Manifests/libcopyfile/PROVENANCE`; ADR-144). The
manifest compiles the library's two translation units:

- `copyfile.c` — `_copyfile`, `_fcopyfile` and the `_copyfile_state_*`
  alloc/free/get/set state machine (clonefile, copy engine, metadata,
  xattr, quarantine and data-fork handling).
- `xattr_flags.c` — `_xattr_flags_from_name`, `_xattr_name_with_flags`,
  `_xattr_name_without_flags`, `_xattr_preserve_for_intent` and
  `_xattr_intent_with_flags`.

One local patch, `Manifests/libcopyfile/patches/0001-no-quarantine.patch`
(series in `patches/series`): adds `!defined(COPYFILE_NO_QUARANTINE)` to the
`#if !TARGET_OS_IPHONE` guard so the source's own no-quarantine fallback
(`qtn_file_t` as `void *`, stub functions returning NULL/-1) is used and
`<quarantine.h>` is not included. libquarantine is not part of GRAPHYX and
Apple does not publish its flag values; no constants were guessed.

Headers staged by `[[generate]]` rules: `System/sys/fsctl.h` and
`System/sys/content_protection.h` (pinned xnu `Kernel/xnu/bsd/sys`),
`xpc/private.h` (shared clean-room `Manifests/libsystem_info/include`, now
declaring `_xpc_runtime_is_app_sandboxed`), `membership.h` (clean-room
`Manifests/Libc/include`) and `Kernel/sys/decmpfs.h`, a clean-room
userspace subset (`Manifests/libcopyfile/include/Kernel/sys/decmpfs.h`) of
the pinned xnu header, which pulls in kernel-only vnode headers:
`DECMPFS_MAGIC 0x636d7066`, `DECMPFS_XATTR_NAME "com.apple.decmpfs"` and the
packed `decmpfs_disk_header` (`compression_magic`, `compression_type`,
`uncompressed_size` union, zero-length `attr_bytes`).

Flags: `-Os -fexceptions -fno-builtin -fblocks -DCOPYFILE_NO_QUARANTINE
-include stdbool.h -DPRIVATE` with `-Wno-availability
-Wno-deprecated-declarations -Wno-unused-function -Wno-format`. `-fblocks`
and the libclosure dependency are for the `dispatch_once` block in
`xattr_flags.c`; `-DPRIVATE` exposes the protection-class constants in the
staged xnu header; `stdbool.h` supplies `bool` that copyfile.c expects
from the Darwin system headers.

Links libplatform, libclosure, Libc, libsyscall, libpthread, libmalloc,
libdispatch, libxpc, libsystem_info, libsystem_asl and libcompiler_rt. One
undefined import per target remains as a gap in `Manifests/known-gaps.toml`:
libxpc `__xpc_runtime_is_app_sandboxed`. Expected exports are in
`Docs/spec/libcopyfile-exports.md` (11 names, both targets); the component
test is `Tests/userland/libcopyfile/`.
