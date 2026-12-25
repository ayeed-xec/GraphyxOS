<!-- SPDX-License-Identifier: BSD-2-Clause -->
<!-- Copyright (c) 2026 The GRAPHYX Authors -->

# System calls: reboot

The call T0 and T1 end with: `reboot(RB_HALT)` from PID 1 halts the machine, which ends
the QEMU run (SYSTEM-DESIGN 5.2). The kernel side is XNU's BSD layer (S05); the libc
wrapper is `libsystem_kernel` (S13).

Request R3 in [REQUESTS.md](../../../Tests/probes/REQUESTS.md) asked for claim 3; O1
settles it.

## Sources

XNU paths are in `Kernel/xnu`, Apple's open-source XNU at tag `xnu-12377.121.6`
(APSL-2.0).

| Id | Source |
|---|---|
| S1 | `bsd/kern/syscalls.master:109` (`reboot` is call 55: `int opt`, `char *msg`) |
| S2 | `bsd/kern/kern_xxx.c:105-125` (the caller must be the super-user) |
| S3 | `bsd/kern/kern_prot.c:1530-1540` (`suser` fails with `EPERM` for a non-zero uid) |
| S4 | `bsd/sys/reboot.h:82` (`RB_HALT` is 0x08) |
| S5 | `libsyscall/wrappers/reboot.c:26-33` (libc `reboot(int)` passes a null message) |
| D1 | `bsd/man/man2/reboot.2` (Apple's manual page, in the XNU tree) |
| O1 | probe [`Tests/probes/syscall/reboot`](../../../Tests/probes/syscall/reboot/main.c), macOS 26.3 (25D125), Mac15,6, arm64, output [`Tests/probes/results/20261130T085423Z-Mac15,6-25D125-disk.txt`](../../../Tests/probes/results/20261130T085423Z-Mac15,6-25D125-disk.txt), section `syscall/reboot arch=arm64 translated=0` |

## Behavior

1. `reboot` is BSD call 55 with two arguments, the option bits and a message pointer;
   libc's one-argument `reboot` passes a null message. (S1, S5)
2. `RB_HALT` is 0x08. (S4)
3. A caller whose effective uid is not 0 gets `EPERM` and nothing happens, on a release
   kernel. (S2, S3, D1; O1: `halt-as-user carry=1 value=1 second=0`, on the release
   kernel `RELEASE_ARM64_T6030` that O1's `uname` names; the section ends `== exit 0`)

## State and formats

None.

## Tests

`Tests/probes/syscall/reboot` becomes a GRAPHYX test asserting the line the macOS run
shows: `halt-as-user carry=1 value=1 second=0` (O1).

## Open points

- What `RB_HALT` does for the super-user is not probed: run on a Mac it would halt the
  machine running the probe. D1 and S2 say it halts without rebooting and the call
  does not return. It could be observed in a macOS virtual machine on Apple hardware.
  Until then it stays unobserved on macOS; T0 and T1 rely on it, and their QEMU runs
  end only if the halt happens.
