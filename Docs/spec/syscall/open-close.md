<!-- SPDX-License-Identifier: BSD-2-Clause -->
<!-- Copyright (c) 2026 The GRAPHYX Authors -->

# System calls: open and close

Opening and closing files and directories. T0 opens `/dev/console` (SYSTEM-DESIGN 5.2);
the T1 program's `NSData` and `NSFileManager` checks open, create and close files and
directories under `/tmp` (S15), and dyld opens every library it loads (S14 stage a).
The kernel side is XNU's BSD and VFS layers (S05); the wrappers are `libsystem_kernel`
(S13).

Request R4 in [REQUESTS.md](../../../Tests/probes/REQUESTS.md) asked for these claims;
each cites the line of
[`syscall/open-close`](../../../Tests/probes/syscall/open-close/main.c) in O1 that
settles it. None depends on the architecture; the x86_64 section of the same file, run
under Rosetta, prints the same lines.

## Sources

XNU paths are in `Kernel/xnu`, Apple's open-source XNU at tag `xnu-12377.121.6`
(APSL-2.0).

| Id | Source |
|---|---|
| S1 | `bsd/kern/syscalls.master:50-51` (`open` is call 5, `close` call 6) |
| S2 | `bsd/sys/fcntl.h:98-171` (`O_*` values) |
| D1 | `bsd/man/man2/open.2` (Apple's manual page, in the XNU tree) |
| D2 | `bsd/man/man2/close.2` |
| O1 | probe [`Tests/probes/syscall/open-close`](../../../Tests/probes/syscall/open-close/main.c), macOS 26.3 (25D125), Mac15,6, arm64, output [`Tests/probes/results/20261130T085423Z-Mac15,6-25D125-disk.txt`](../../../Tests/probes/results/20261130T085423Z-Mac15,6-25D125-disk.txt), section `syscall/open-close arch=arm64 translated=0` |

## Behavior

1. `open` is BSD call 5 (path, flags, mode) and `close` is call 6 (descriptor). (S1)
2. Flag values: `O_RDONLY` 0, `O_WRONLY` 1, `O_RDWR` 2, `O_APPEND` 0x8, `O_CREAT`
   0x200, `O_TRUNC` 0x400, `O_EXCL` 0x800, `O_NOCTTY` 0x20000, `O_DIRECTORY`
   0x100000, `O_CLOEXEC` 0x1000000. (S2)
3. `open` returns the lowest descriptor not in use. (O1: `lowest-free first=3 second=4
   reopened=3`)
4. A file created by `open` gets the requested mode with the process umask cleared from
   it: mode 0666 under umask 022 gives 0644. (D1; O1: `create-mode mode=0644`)
5. A missing file without `O_CREAT` fails with `ENOENT`, and so does the empty path.
   (D1; O1: `missing ret=-1 errno=ENOENT(2)`, `empty-path ret=-1 errno=ENOENT(2)`)
6. `O_CREAT | O_EXCL` on an existing file fails with `EEXIST`. (D1; O1: `excl-exists
   ret=-1 errno=EEXIST(17)`)
7. A regular file used as a directory in the path fails with `ENOTDIR`; so does
   `O_DIRECTORY` on a regular file. (D1; O1: `file-as-dir-component ret=-1
   errno=ENOTDIR(20)`, `o-directory-on-file ret=-1 errno=ENOTDIR(20)`)
8. A directory opened for writing (`O_WRONLY` or `O_RDWR`) fails with `EISDIR`; opened
   `O_RDONLY` it succeeds. (D1; O1: `dir-wronly ret=-1 errno=EISDIR(21)`, `dir-rdwr
   ret=-1 errno=EISDIR(21)`, `dir-rdonly ok=1`)
9. A path component longer than 255 bytes fails with `ENAMETOOLONG`. (D1; O1:
   `name-256 ret=-1 errno=ENAMETOOLONG(63)`)
10. `O_TRUNC` on an existing file opened for writing sets its size to 0. (D1; O1:
    `trunc size=0`)
11. `O_CLOEXEC` sets `FD_CLOEXEC` on the new descriptor. (D1; O1: `cloexec fd_flags=1`)
12. `close` of an open descriptor returns 0; a second `close` of it, or `close(-1)`,
    fails with `EBADF`. (D2; O1: `close-once ret=0`, `close-again ret=-1
    errno=EBADF(9)`, `close-minus-1 ret=-1 errno=EBADF(9)`)
13. `/dev/console` is a character device. In O1 its mode is 0622, its owner uid 501
    and group 20, and an ordinary user opening it `O_WRONLY | O_NOCTTY` succeeds. T0
    opens it as root, which the probe does not do. (O1: `console-node type=chr
    mode=0622 uid=501 gid=20`, `console-open-user ret=0`)

## State and formats

Descriptors index the per-process file table; `FD_CLOEXEC` is a per-descriptor flag,
not a file flag.

## Tests

`Tests/probes/syscall/open-close` becomes a GRAPHYX test asserting each line as
observed. T0 exercises `open` of `/dev/console` on every boot.

## Open points

- Answers can depend on the file system: the probe records nothing about it, because
  none of these cases differ between APFS and HFS+ by their documentation. O1 ran in
  `run.sh`'s working directory on the Mac's disk, which the `syscall/files` section of
  the same file reports as `filesystem type=apfs`. A run with `--workdir` on an HFS+
  volume (the T1 root) would settle HFS+; the owner's HFS+ run covered only
  `syscall/files`.
- Whether the owner of `/dev/console` (uid 501, gid 20 in O1) is fixed or follows the
  logged-in user is not probed; T0 runs as root, so it does not depend on it.
