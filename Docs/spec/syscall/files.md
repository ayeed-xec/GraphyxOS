<!-- SPDX-License-Identifier: BSD-2-Clause -->
<!-- Copyright (c) 2026 The GRAPHYX Authors -->

# System calls: path operations

`stat`, `mkdir`, `rmdir`, `unlink`, `rename` and directory listing: the calls under the
T1 program's `NSFileManager` methods (`fileExistsAtPath:`,
`createDirectoryAtPath:withIntermediateDirectories:attributes:error:`,
`contentsOfDirectoryAtPath:error:`, `removeItemAtPath:error:`) and `NSData
writeToFile:atomically:` (SYSTEM-DESIGN S15), on the read-write ramdisk root of the T1
image (S19). The kernel side is XNU's VFS layer and the HFS kext (S05, S19); the
wrappers are `libsystem_kernel` and Libc's `readdir` (S13).

Request R6 in [REQUESTS.md](../../../Tests/probes/REQUESTS.md) asked for these claims;
each cites the line of [`syscall/files`](../../../Tests/probes/syscall/files/main.c)
that settles it, in O1 on APFS (`filesystem type=apfs`) and O2 on HFS+ (`filesystem
type=hfs`). The two runs print the same lines apart from `filesystem`. None depends on
the architecture; the x86_64 section of each file, run under Rosetta, prints the same
lines as its arm64 section.

## Sources

XNU paths are in `Kernel/xnu`, Apple's open-source XNU at tag `xnu-12377.121.6`
(APSL-2.0).

| Id | Source |
|---|---|
| S1 | `bsd/kern/syscalls.master:55,206,220-221,519-521,525` (`unlink` 10, `rename` 128, `mkdir` 136, `rmdir` 137, `stat64` 338, `fstat64` 339, `lstat64` 340, `getdirentries64` 344) |
| D1 | `bsd/man/man2/mkdir.2` (Apple's manual page, in the XNU tree) |
| D2 | `bsd/man/man2/rmdir.2` |
| D3 | `bsd/man/man2/unlink.2` |
| D4 | `bsd/man/man2/rename.2` |
| D5 | `bsd/man/man2/stat.2` |
| O1 | probe [`Tests/probes/syscall/files`](../../../Tests/probes/syscall/files/main.c), macOS 26.3 (25D125), Mac15,6, arm64, APFS (the Mac's disk), output [`Tests/probes/results/20261130T085423Z-Mac15,6-25D125-disk.txt`](../../../Tests/probes/results/20261130T085423Z-Mac15,6-25D125-disk.txt), section `syscall/files arch=arm64 translated=0` |
| O2 | probe [`Tests/probes/syscall/files`](../../../Tests/probes/syscall/files/main.c), macOS 26.3 (25D125), Mac15,6, arm64, HFS+ (`--workdir` on an `hdiutil` HFS+ image), output [`Tests/probes/results/20261130T085437Z-Mac15,6-25D125-workdir.txt`](../../../Tests/probes/results/20261130T085437Z-Mac15,6-25D125-workdir.txt), section `syscall/files arch=arm64 translated=0` |

## Behavior

1. Call numbers: `unlink` 10, `rename` 128, `mkdir` 136, `rmdir` 137, `stat64` 338,
   `fstat64` 339, `lstat64` 340, `getdirentries64` 344. (S1)
2. `mkdir` applies the umask to the requested mode: 0777 under umask 022 gives 0755.
   (D1; O1, O2: `mkdir ret=0`, `mkdir-mode mode=0755`)
3. `mkdir` of an existing name fails with `EEXIST`, whether it names a directory or a
   file, and with `ENOENT` when a parent is missing. (D1; O1, O2: `mkdir-exists ret=-1
   errno=EEXIST(17)`, `mkdir-over-file ret=-1 errno=EEXIST(17)`, `mkdir-missing-parent
   ret=-1 errno=ENOENT(2)`)
4. `stat` of a regular file reports a regular file with its size and one link; of a
   missing name `ENOENT`; through a regular file used as a directory `ENOTDIR`. (D5;
   O1, O2: `stat-file regular=1 size=3 nlink=1`, `stat-missing ret=-1 errno=ENOENT(2)`,
   `stat-through-file ret=-1 errno=ENOTDIR(20)`)
5. An empty directory has a link count of 2, and a directory listing includes `.` and
   `..`: an empty directory lists two entries, and one holding a file lists three. This
   holds on HFS+ and on APFS. (O2 for HFS+, O1 for APFS: `empty-dir-nlink nlink=2`,
   `empty-dir-listing entries=2 dot=1 dotdot=1`, `one-file-listing entries=3 dot=1
   dotdot=1`)
6. A name differing only in case finds the file: `stat("D/F")` succeeds for `d/f`, on
   HFS+ and on APFS. S19 makes the T1 root case-insensitive HFS+, which O2 matches.
   (O2 for HFS+, O1 for APFS: `stat-other-case ret=0`)
7. `rmdir` of a directory that holds anything besides `.` and `..` fails with
   `ENOTEMPTY`; of a regular file with `ENOTDIR`; of an empty directory it succeeds.
   (D2; O1, O2: `rmdir-not-empty ret=-1 errno=ENOTEMPTY(66)`, `rmdir-on-file ret=-1
   errno=ENOTDIR(20)`, `rmdir ret=0`)
8. `rmdir` of a path ending in `.` fails with `EINVAL`, an error D2 does not list. (O1,
   O2: `rmdir-dot ret=-1 errno=EINVAL(22)`)
9. `unlink` of a directory by a non-root user fails with `EPERM`, not `EISDIR`; of a
   missing name with `ENOENT`. (D3; O1, O2: `unlink-on-dir ret=-1 errno=EPERM(1)`,
   `unlink-missing ret=-1 errno=ENOENT(2)`)
10. `rename` of a file over an existing file replaces it in one step: afterwards the
    target name holds the new content. This is what `writeToFile:atomically:` relies
    on. (D4; O1, O2: `rename-over-file ret=0`, `rename-over-file-content new=1`)
11. `rename` fails with `ENOENT` when the source is missing; with `EISDIR` for a file
    over a directory; with `ENOTDIR` for a directory over a file; with `ENOTEMPTY` for
    a directory over a non-empty directory. (D4; O1, O2: `rename-missing ret=-1
    errno=ENOENT(2)`, `rename-file-over-dir ret=-1 errno=EISDIR(21)`,
    `rename-dir-over-file ret=-1 errno=ENOTDIR(20)`, `rename-dir-over-non-empty-dir
    ret=-1 errno=ENOTEMPTY(66)`)
12. A file whose name has 255 UTF-16 units is found by the same name with a letter and its
    accent apart, 256 units, and making that name fails with `EEXIST`. pending-probe
    `long-apart-stat`, `long-apart-create` (APFS).

## State and formats

`struct stat` and `struct dirent` are the 64-bit-inode layouts (`stat64`,
`getdirentries64`); their field offsets are not specified here and belong to S03's
headers.

## Tests

`Tests/probes/syscall/files` becomes a GRAPHYX test on the T1 image's HFS+ root,
asserting each line of O2 except `filesystem`, whose expected value there is
`type=hfs`.

## Open points

- Claims 5 and 6 depend on the file system. O2 covers the HFS+ volume that `hdiutil
  create -fs HFS+` makes, which O2 shows is case-insensitive; case-sensitive HFS+ is
  not probed, because S19 does not use it.
- The libc listing reads through `getdirentries64`; that Libc's `readdir` uses it is
  taken from S1 and Libc's source, not observed.
