<!-- SPDX-License-Identifier: BSD-2-Clause -->
<!-- Copyright (c) 2026 The GRAPHYX Authors -->

# libmalloc source coverage

Pinned tree: `Libraries/libmalloc` (libmalloc-812.100.31, commit
`c49dafa25f1efe8607701ae6014a663ad2ee437f`, APSL-2.0). The manifest builds
31 C sources into `libsystem_malloc.dylib` on both targets, taken from the
`libsystem_malloc` target's Sources build phase:

- Allocator core: `src/malloc.c`, `src/malloc_common.c`,
  `src/malloc_config.c`, `src/malloc_printf.c`, `src/malloc_type.c`,
  `src/early_malloc.c`, `src/frozen_malloc.c`, `src/has_section.c`,
  `src/instrumentation.c`, `src/stack_trace.c`, `src/vm.c`.
- Zones and magazines: `src/magazine_malloc.c`, `src/magazine_small.c`,
  `src/magazine_medium.c`, `src/magazine_large.c`, `src/magazine_tiny.c`,
  `src/magazine_rack.c`, `src/bitarray.c`, `src/legacy_malloc.c`,
  `src/nano_malloc_common.c`, `src/nanov2_malloc.c`,
  `src/pgm_malloc.c`, `src/purgeable_malloc.c`,
  `src/purgeable_malloc_zone.c`, `src/sanitizer_malloc.c`,
  `src/wrapper_zones.c`, `src/msl_lite_support.c`.
- Xzone malloc: `src/xzone_malloc/xzone_malloc.c`,
  `src/xzone_malloc/xzone_segment.c`, `src/xzone_malloc/xzone_zone.c`,
  `src/xzone_malloc/xzone_helpers.c`.
- Resolver: `src/resolver/resolver.c`.

One local patch is applied before the build:
`patches/0001-legacy-nano-layout-for-arm64.patch` (ARM64 legacy nano
layout without the upstream `#error Unknown Architecture` path). The
`magmallocProvider.d` entry in the Xcode Sources phase is a DTrace
provider descriptor, not a compilation unit: the manifest stages its
generated `magmallocProvider.h`. `os/feature_private.h`,
`mach-o/getsect.h` and `ptrcheck.h` are staged likewise.

Not built: the pinned tree's other Xcode targets (e.g. the exclave,
embedded and ktrace variants), `tests/` (95 test/replay/stress files),
`tools/`, `trial/` and `doc/`, none of which are linked into
`libsystem_malloc.dylib`.
