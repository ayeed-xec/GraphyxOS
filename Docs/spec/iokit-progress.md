<!-- SPDX-License-Identifier: BSD-2-Clause -->
<!-- Copyright (c) 2026 The GRAPHYX Authors -->

# IOKit: progress

The state of the work that [IOKit.md](IOKit.md) designs. Brought up to date in every push. Decisions:
ADR-1270 to ADR-1309. Probes: R560 to R579. Branches: `wp/iokit-<step>`, each on the one before.

## Finished

| Step | Branch | What |
|---|---|---|
| 0 | `wp/iokit-0` | the design, the licences, the decisions |

## Next

1. Step 1a: the core of the library on `wp/iokit-1`.
2. Step 1b: the test driver, `smoke-iokit`, host tests and fuzzers of the readers.
3. Step 2: `ioreg`.

## Blocked

| What | By |
|---|---|
| Sleep, battery, lid | no platform driver offers them (IOKit.md, phase 3) |
| Serial ports | no driver publishes one |
| Preferences of power management | SystemConfiguration.framework, in work elsewhere |
| USB devices | the xHCI driver, in work elsewhere |

## Not verified

- Everything about run time: nothing is built.
- The state of the source in IOKit.md was measured by a syntax check with clang on Linux, x86_64 only.
- Version numbers, names and behaviour of macOS 26.5: no probe is written or has run.
