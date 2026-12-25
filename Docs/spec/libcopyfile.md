<!-- SPDX-License-Identifier: BSD-2-Clause -->
<!-- Copyright (c) 2026 The GRAPHYX Authors -->

# libcopyfile

`libcopyfile.dylib` is Apple's `copyfile(3)` library from the pinned
copyfile-240 tree (`Libraries/libcopyfile`, APSL-2.0; ADR-144). It copies
files with their metadata: permissions, ACLs, ownership, timestamps, xattrs
and data forks, with caller-chosen flags for clone, data-only, metadata-only
and no-follow behaviour, and a state object whose per-category callbacks and
options the caller sets.

Structure:

- **copyfile.c** holds the copy engine. `copyfile_state_alloc` /
  `_free` / `_get` / `_set` manage the state (`struct copyfile_state`,
  callback slots, flags); `copyfile` opens source and destination (or
  accepts the fds already in the state via `_fcopyfile`), clones with
  `clonefileat` where the filesystem supports it, falls back to a read/write
  data copy, copies metadata and xattrs, and handles compressed (`decmpfs`)
  and sparse files when the volume reports it.
- **xattr_flags.c** parses and formats the extended-attribute name flags
  (`#`, `$`, `X`) and their per-intent preservation defaults.

Build: two sources from the pinned tree, one local patch selecting the
source's own no-quarantine fallback (`COPYFILE_NO_QUARANTINE`), and a small
clean-room include set (`Kernel/sys/decmpfs.h` userspace subset,
`xpc/private.h`, `membership.h`, staged xnu `fsctl.h` and
`content_protection.h`). No `-undefined dynamic_lookup`. It links
libplatform, libclosure, Libc, libsyscall, libpthread, libmalloc,
libdispatch, libxpc, libsystem_info, libsystem_asl and libcompiler_rt; one
import is recorded as a gap in `Manifests/known-gaps.toml` (libxpc
`__xpc_runtime_is_app_sandboxed`). Install name
`/usr/lib/system/libcopyfile.dylib`, version 240.0.0.

Expected exports are in `Docs/spec/libcopyfile-exports.md` (11 names, both
targets). The component test is `Tests/userland/libcopyfile/`.
