<!-- SPDX-License-Identifier: BSD-2-Clause -->
<!-- Copyright (c) 2026 The GRAPHYX Authors -->

# libsystem_darwin

`libsystem_darwin.dylib` carries the system-variant query, boot-argument,
errno/stdio, Mach-message and directory-stat helpers from the pinned Libc
tree (`Libraries/Libc/libdarwin`, APSL-2.0; ADR-143). On macOS the same
library answers `os_variant_has_internal_diagnostics()`,
`os_variant_is_basesystem()` and the other build-variant predicates that
libsystem_notify, libsystem_info and libsystem_asl call.

Structure:

- **variant.c** reads `/System/Library/CoreServices/SystemVersion.plist`
  (or, for launchd, receives the variant in `_os_variant_init_4launchd`) and
  caches it; the per-variant predicates are table lookups over that plist.
  The tree ships `AppleInternalVariant.plist` and `AppleFactoryVariant.plist`
  as the reference variant documents.
- **ctl.c** locates its own image with `__dyld_get_image_slide` and
  `getsectdatafromheader_64`, then walks the `__TEXT,__subcommands` section.
- **bsd.c, err.c, stdio.c, stdlib.c, string.c** are the `*_np` service
  helpers (fd passing, error messages, sized allocation); **mach.c** and
  **exception.c** format Mach ports and messages for assertions;
  **dirstat.c** reports directory statistics (APFS passthrough dropped by
  patch `0008`, fallback path kept).

Build: twelve sources from the pinned tree, one Libc patch
(`Manifests/Libc/patches/0008-libdarwin-drop-apfs-dirstat.patch`) and a small
clean-room include set (`Manifests/libsystem_darwin/include`). No
`-undefined dynamic_lookup`. It links libplatform, libclosure, Libc,
libsyscall, libpthread, libmalloc, libdispatch, libxpc, libunwind,
libsystem_trace and libcompiler_rt; five imports are recorded as gaps in
`Manifests/known-gaps.toml` (dyld 2, Libc 1, libsystem_trace 1, libxpc 1).
Install name `/usr/lib/system/libsystem_darwin.dylib`, version 1.0.0.

Expected exports are in `Docs/spec/libsystem_darwin-exports.md` (75 names,
both targets). The component test is `Tests/userland/libsystem_darwin/`.
