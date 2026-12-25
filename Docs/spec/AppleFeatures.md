<!-- SPDX-License-Identifier: BSD-2-Clause -->
<!-- Copyright (c) 2026 The GRAPHYX Authors -->

# AppleFeatures/AppleFeatures.h

`<AppleFeatures/AppleFeatures.h>` is a header of hardware and software feature flags,
each an `APPLE_FEATURE_<NAME>` macro that is 0 or 1, which code tests with `#if`.
Apple ships it in its internal SDK and does not publish it. This spec covers the
header `Libraries/AppleFeatures` installs as `usr/include/AppleFeatures/AppleFeatures.h`.

## Sources

| Id | Source |
|---|---|
| A1 | The trees pinned in `VENDORS`, searched on 2026-12-17 with `grep -rln 'AppleFeatures.h'` and `grep -rhoE '\b(__)?APPLE_FEATURE_[A-Z0-9_]+'` over `Libraries`, `Frameworks` and `Kernel/xnu` |
| A2 | xnu-12377.121.6, `libkern/libkern/amfi/amfi.h` (APSL-2.0, published): `#define APPLE_FEATURE_MTE 1` |

## Who includes it (A1)

- libplatform's `src/init.c` and `src/os/security_config.c` include it
  unconditionally and test no `APPLE_FEATURE_` macro.
- dyld's `common/Defines.h` and `dyld/dyldMain.cpp` include it only
  `__has_include`, and test no `APPLE_FEATURE_` macro either.
- xnu's `tests/arm_mte_api.c` and Security's keychain sources are not built here.

## What the header provides

- It is safe to include more than once and from C, C++ and assembly.
- `APPLE_FEATURE_MTE`: 1, the value xnu's kernel interface gives it (A2), unless the
  includer defined it first. Whether a process uses memory tagging is decided at run
  time by the security configuration, not by this macro.
- No other flag. A flag the pinned trees test later is added here, with the tree
  that tests it, before the header changes. `APPLE_FEATURE_DBR`, which Security tests,
  is not defined until Security is built and its meaning is known.
