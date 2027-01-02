<!-- SPDX-License-Identifier: BSD-2-Clause -->
<!-- Copyright (c) 2026 The GRAPHYX Authors -->

# IOKit: progress

The state of the work that [IOKit.md](IOKit.md) designs. Brought up to date in every push. Decisions:
ADR-1270 to ADR-1309. Probes: R560 to R579. Branches: `wp/iokit-<step>`, each on the one before.

## Finished

| Step | Branch | What |
|---|---|---|
| 0 | `wp/iokit-0` | the design, the licences, the decisions |
| 1a | `wp/iokit-1` | the core of the library: registry, properties, matching, notifications, connections, shared memory, data queues; the headers of the network, storage and serial families |
| 1b | `wp/iokit-1b` | the test driver, `smoke-iokit`, the circular data queue, the probe `iokit/core` |
| 2 | `wp/iokit-2` | `ioreg`, `ioalloccount`, `ioclasscount`, `nvram`, `iostat`; `CFFileDescriptor`, which `iostat` needs |

## Next

1. Step 3a: the power parts of the library, and the bridge between CoreFoundation and XPC objects that
   they need (ADR-1284). Then `powerd`, `pmset` and `caffeinate`.

## Blocked

| What | By |
|---|---|
| Sleep, battery, lid | no platform driver offers them (IOKit.md, phase 3) |
| `zprint` | the symbols of the kernel, which Apple's source reads through a closed framework, and `OSKext` (phase 6) |
| `iosim`, `edt_fstab`, and `shutdown` and `reboot` with IOKit | not looked at yet; after phase 3 |
| Serial ports | no driver publishes one |
| `IOKitWaitQuiet` for the whole system, and `IOKitGetBusyState` of zero | the kernel holds the first service busy until the daemon that loads extensions has started (phase 6) |
| `IOServiceOpenAsFileDescriptor` | libxpc has no file descriptors in messages |
| Preferences of power management | SystemConfiguration.framework, in work elsewhere |
| USB devices | the xHCI driver, in work elsewhere |

## Fuzzing

Each reader needs 24 process-hours under ASan and UBSan before it is merged.

| Reader | Target | Process-hours so far |
|---|---|---|
| property lists, both forms | `Tests/host/iokit_serialize` | under 1, running |
| notifications | `Tests/host/iokit_messages`, `fuzz_messages` | under 1, running |
| data queues | `Tests/host/iokit_messages`, `fuzz_queue` | under 1, running |
| circular data queues | `Tests/host/iokit_circular` | under 1, running |

## Not verified

- Version numbers, names and behaviour of macOS 26.5: no probe has run on a Mac. R560 to R565 wait in
  `Tests/probes/iokit/core`.
