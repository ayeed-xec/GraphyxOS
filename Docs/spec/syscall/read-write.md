<!-- SPDX-License-Identifier: BSD-2-Clause -->
<!-- Copyright (c) 2026 The GRAPHYX Authors -->

# System calls: read and write

Transferring bytes through a descriptor. T0 writes its report to `/dev/console`
(SYSTEM-DESIGN 5.2); T1 prints through `stdout` and `NSLog`, and its `NSData` checks
read and write files (S15); dyld reads the headers of every library it loads (S14).
The kernel side is XNU's BSD and VFS layers (S05); the wrappers are `libsystem_kernel`
(S13).

Request R5 in [REQUESTS.md](../../../Tests/probes/REQUESTS.md) asked for these claims;
each cites the line of
[`syscall/read-write`](../../../Tests/probes/syscall/read-write/main.c) in O1 that
settles it. None depends on the architecture; the x86_64 section of the same file, run
under Rosetta, prints the same lines.

## Sources

XNU paths are in `Kernel/xnu`, Apple's open-source XNU at tag `xnu-12377.121.6`
(APSL-2.0).

| Id | Source |
|---|---|
| S1 | `bsd/kern/syscalls.master:48-49` (`read` is call 3, `write` call 4; both return `user_ssize_t`) |
| D1 | `bsd/man/man2/read.2` (Apple's manual page, in the XNU tree) |
| D2 | `bsd/man/man2/write.2` |
| D3 | `bsd/man/man2/open.2` (`O_APPEND`) |
| O1 | probe [`Tests/probes/syscall/read-write`](../../../Tests/probes/syscall/read-write/main.c), macOS 26.3 (25D125), Mac15,6, arm64, output [`Tests/probes/results/20261130T085423Z-Mac15,6-25D125-disk.txt`](../../../Tests/probes/results/20261130T085423Z-Mac15,6-25D125-disk.txt), section `syscall/read-write arch=arm64 translated=0` |

## Behavior

1. `read` is BSD call 3 and `write` call 4, each taking a descriptor, a buffer and a
   count and returning a byte count. (S1)
2. `write` of n bytes to a regular file returns n; a count of 0 returns 0. (D2; O1:
   `write-5 ret=5`, `write-0 ret=0`)
3. `read` returns the bytes available when fewer than asked remain, then 0 at end of
   file; a count of 0 returns 0. (D1; O1: `read-short ret=5`, `read-at-eof ret=0`,
   `read-0 ret=0`)
4. A buffer at an unmapped address fails with `EFAULT`, for both directions; the probe
   reads through `pread`, so the read half is observed for `pread`, not `read`. (D1, D2;
   O1: `write-efault ret=-1 errno=EFAULT(14)`, `read-efault ret=-1 errno=EFAULT(14)`)
5. `write` on a descriptor opened read-only, and `read` on one opened write-only, fail
   with `EBADF`; so do both on a descriptor that is not open. (D1, D2; O1:
   `write-on-rdonly ret=-1 errno=EBADF(9)`, `read-on-wronly ret=-1 errno=EBADF(9)`,
   `read-minus-1 ret=-1 errno=EBADF(9)`, `write-closed ret=-1 errno=EBADF(9)`)
6. With `O_APPEND` every write goes to the end of the file, whatever the offset was,
   and leaves the offset there. (D3; O1: `append size=6 offset=6`, one byte written
   after a seek to 0 on a 5-byte file)
7. `read` on a directory descriptor fails with `EISDIR`. (D1; O1: `read-on-dir ret=-1
   errno=EISDIR(21)`)

## State and formats

None.

## Tests

`Tests/probes/syscall/read-write` becomes a GRAPHYX test asserting each line as
observed. T0 exercises `write` to `/dev/console` on every boot.

## Open points

- Writes to a terminal or the console (partial writes, `O_NONBLOCK`) are not probed;
  T0 writes short lines to a console that accepts them whole.
