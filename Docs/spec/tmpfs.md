<!-- SPDX-License-Identifier: BSD-2-Clause -->
<!-- Copyright (c) 2026 The GRAPHYX Authors -->

# File systems: tmpfs

A file system that keeps its files in memory, and the command that mounts it.
`Kernel/Extensions/tmpfs` and `Commands/mount_tmpfs` implement it (ADR-200).

## Sources

| Id | Source |
|---|---|
| D1 | `mount_tmpfs(8)`, macOS manual, <https://keith.github.io/xcode-man-pages/mount_tmpfs.8.html> |
| D2 | `rename(2)`, `getxattr(2)`, `setxattr(2)`, `fcntl(2)`, `lseek(2)` in `Kernel/xnu/bsd/man/man2` |
| D3 | `Commands/diskdev_cmds/mount.tproj/mount_tmpfs.c`, Apple, which runs the command |
| D4 | `Kernel/xnu/bsd/sys/vnode_if.h`, `mount.h` and `vfs/`, the interface of the kernel |

## Behavior

1. `mount_tmpfs [-o options] [-i | -e] [-n max_nodes] [-s max_mem_size] directory` mounts a
   new, empty volume over the directory. (D1)
2. `-i`, the default, makes names that differ in case alone one name, and `-e` makes them
   different names. (D1)
3. `-n` is the largest number of files and directories. `-s` is the largest size in bytes,
   and takes the suffixes k, m, g and t. (D1)
4. `-o` takes the options of `mount(8)`, with commas between them. (D1)
5. The command is `/sbin/mount_tmpfs`, and is run with `-s <bytes> <directory>`. (D3)
6. `renamex_np` with `RENAME_EXCL` fails with EEXIST for a name that exists, and with
   `RENAME_SWAP` exchanges two names that both have to exist. (D2)
7. The resource fork alone is read and written at positions; any other attribute with a
   position other than 0 gives EINVAL. (D2)

8. The size of `-s` limits what the volume takes from the kernel: the pages of its files, 1024
   bytes for every 64 pages of a file that have a page, and its names, attributes and nodes. A
   call that finds no room fails with ENOSPC and changes nothing. (ADR-860)
9. A page of a hole is charged when a mapping pages it in, for reading too, and a full volume
   answers with SIGBUS. (ADR-860; macOS documents none of this: pending-probe
   `vfs/tmpfs-limit:hole-read-map`, `hole-read-map-space`, `hole-write-map`,
   `hole-write-map-kept`, `full-hole-read-map`, `full-hole-write-map`)

## State and formats

`mount(2)` takes `struct tmpfs_mount_args` of `<tmpfs/tmpfs_mount.h>`. It is ours, and its
first field is a version: macOS publishes no such structure.

## Tests

`Tests/host/tmpfs_core` tests the space and the names on the host against a model.
`Tests/images/userland/tmpfs.c` tests the volume on GRAPHYX.

## Open points

- The sizes without `-n` and `-s`: the manual gives none. Ours are half of the memory of the
  machine, and one file for every 4096 bytes.
- Whether macOS lets others than the superuser mount one. Ours does not (EPERM).
- The owner and mode of a new root. Ours has those of the directory it covers, so that `/tmp`
  stays open to everybody.
