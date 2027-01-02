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
| 3a | `wp/iokit-3a` | the power parts of the library: power sources, assertions, settings, sleep notifications, `powerd`'s protocol; the bridge between CoreFoundation and XPC objects (ADR-1284); `gethostuuid(2)` answers on a machine without a UUID (ADR-1287) |

## Next

1. Step 3b: `powerd`, `pmset` and `caffeinate`. The library's requests to `powerd` have only been
   tested without one.
2. A fuzz target for the bridge from XPC objects to CoreFoundation ones.
3. Phase 4: input devices.

## Blocked

| What | By |
|---|---|
| Sleep, battery, lid | no platform driver offers them (IOKit.md, phase 3) |
| `zprint` | the symbols of the kernel, which Apple's source reads through a closed framework, and `OSKext` (phase 6) |
| `iosim`, `edt_fstab`, and `shutdown` and `reboot` with IOKit | not looked at yet; after phase 3 |
| Serial ports | no driver publishes one |
| `IOKitWaitQuiet` for the whole system, and `IOKitGetBusyState` of zero | the kernel holds the first service busy until the daemon that loads extensions has started (phase 6) |
| `IOServiceOpenAsFileDescriptor` | libxpc has no file descriptors in messages |
| Changes to the preferences of power management | SystemConfiguration.framework, in work elsewhere. Reading them works |
| Preferences for one machine | the loaders give the kernel no `IOPlatformUUID`, so CoreFoundation files them under "UnknownHostID" (ADR-1287) |
| USB devices | the xHCI driver, in work elsewhere |

## Fuzzing

Each reader needs 24 process-hours under ASan and UBSan before it is merged.

| Reader | Target | Process-hours so far |
|---|---|---|
| property lists, both forms | `Tests/host/iokit_serialize` | 1.1, running |
| notifications | `Tests/host/iokit_messages`, `fuzz_messages` | 1.1, running |
| data queues | `Tests/host/iokit_messages`, `fuzz_queue` | 1.1, running |
| circular data queues | `Tests/host/iokit_circular` | 0.7, running |
| XPC objects to CoreFoundation objects | none yet | 0 |

## Not verified

- Version numbers, names and behaviour of macOS 26.5: no probe has run on a Mac. R560 to R565 wait in
  `Tests/probes/iokit/core`.
- A machine that sleeps and wakes. The test ends when the kernel has told the program of the sleep.
- Power sources and settings that `powerd` would change: nothing plays its part before step 3b.
