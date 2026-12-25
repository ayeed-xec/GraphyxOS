<!-- SPDX-License-Identifier: BSD-2-Clause -->
<!-- Copyright (c) 2026 The GRAPHYX Authors -->

# System calls: mmap and munmap

Mapping memory and files. In the T1 program, dyld maps every library it loads from disk
(SYSTEM-DESIGN S14 stage a: no shared cache) and the allocator takes anonymous memory
(S13). The kernel side is XNU's BSD and VM layers (S05); the wrappers are
`libsystem_kernel` (S13), whose `mmap` checks arguments before the kernel does.

Request R7 in [REQUESTS.md](../../../Tests/probes/REQUESTS.md) asked for these claims;
each cites the line of [`syscall/mmap`](../../../Tests/probes/syscall/mmap/main.c) in
O1 that settles it. Only claim 3 depends on the architecture, and its x86_64 half stays
`pending-probe` until a run with `translated=0` on an Intel Mac. The x86_64 section of
the same file, run under Rosetta (O2), prints the same lines as O1 except
`page-size`.

## Sources

XNU paths are in `Kernel/xnu`, Apple's open-source XNU at tag `xnu-12377.121.6`
(APSL-2.0).

| Id | Source |
|---|---|
| S1 | `bsd/kern/syscalls.master:131,293` (`munmap` 73, `mmap` 197) |
| S2 | `bsd/sys/mman.h:110-178` (`MAP_*` values, `MAP_FAILED`) |
| S3 | `libsyscall/wrappers/unix03/mmap.c:43-63` (libc refuses length 0 and flags with neither `MAP_PRIVATE` nor `MAP_SHARED`, then adds `MAP_UNIX03`) |
| D1 | `bsd/man/man2/mmap.2` (Apple's manual page, in the XNU tree) |
| D2 | `bsd/man/man2/munmap.2` |
| O1 | probe [`Tests/probes/syscall/mmap`](../../../Tests/probes/syscall/mmap/main.c), macOS 26.3 (25D125), Mac15,6, arm64, output [`Tests/probes/results/20261130T085423Z-Mac15,6-25D125-disk.txt`](../../../Tests/probes/results/20261130T085423Z-Mac15,6-25D125-disk.txt), section `syscall/mmap arch=arm64 translated=0` |
| O2 | probe [`Tests/probes/syscall/mmap`](../../../Tests/probes/syscall/mmap/main.c), macOS 26.3 (25D125), Mac15,6, x86_64 under Rosetta, output [`Tests/probes/results/20261130T085423Z-Mac15,6-25D125-disk.txt`](../../../Tests/probes/results/20261130T085423Z-Mac15,6-25D125-disk.txt), section `syscall/mmap arch=x86_64 translated=1` |

## Behavior

1. `mmap` is BSD call 197 (address, length, protection, flags, descriptor, offset) and
   `munmap` call 73. (S1)
2. `MAP_SHARED` is 0x1, `MAP_PRIVATE` 0x2, `MAP_FIXED` 0x10, `MAP_ANON` 0x1000, and a
   failed `mmap` returns `MAP_FAILED`, `(void *)-1`. (S2)
3. The page size is 16384 for arm64 processes and 4096 for x86_64 processes. (arm64:
   O1, `page-size getpagesize=16384`; x86_64: pending-probe `page-size`, where O2
   shows `page-size getpagesize=4096` under Rosetta)
4. An anonymous private mapping is page-aligned and zero-filled. (D1; O1: `anon
   aligned=1 zero-filled=1`)
5. Through libc, a length of 0 and flags with neither `MAP_PRIVATE` nor `MAP_SHARED`
   fail with `EINVAL` before the kernel is entered. (S3, D1; O1: `len-0 ret=-1
   errno=EINVAL(22)`, `neither-private-nor-shared ret=-1 errno=EINVAL(22)`; that libc
   refuses them before the kernel is entered is S3's, which the probe cannot see)
6. A file mapping with an invalid descriptor fails with `EBADF`; an offset that is not
   a multiple of the page size fails with `EINVAL`. (D1; O1: `file-bad-fd ret=-1
   errno=EBADF(9)`, `unaligned-offset ret=-1 errno=EINVAL(22)`)
7. A private file mapping shows the file's bytes, zero beyond the end of the file up to
   the page end, and writes to it do not reach the file. (D1; O1: `file-private
   content=1 tail-zero=1`, `file-private-write file-changed=0`)
8. Writes to a shared file mapping reach the file. (D1; O1: `file-shared-write
   file-changed=1`)
9. A shared writable mapping of a descriptor open read-only fails with `EACCES`; a
   private writable mapping of the same descriptor succeeds. (D1; O1:
   `shared-write-on-rdonly-fd ret=-1 errno=EACCES(13)`, `private-write-on-rdonly-fd
   mapped=1`)
10. `munmap` of an address that is not page-aligned fails with `EINVAL`; of a mapped
    page it succeeds. (D2; O1: `munmap-unaligned ret=-1 errno=EINVAL(22)`, `munmap
    ret=0`)
11. `MAP_FIXED` at a free, page-aligned address maps exactly there. (D1; O1: `fixed
    same-address=1`)

## State and formats

None.

## Tests

`Tests/probes/syscall/mmap` becomes a GRAPHYX test asserting each line as observed for
the architecture it runs on.

## Open points

- dyld maps segments with `MAP_FIXED` over a reserved range and with execute
  permission; code-signing policy for executable mappings belongs to S12 and S14 and is
  not probed here.
- Claim 3 for x86_64 needs a run with `translated=0`. O2 records the page size an
  x86_64 process sees under Rosetta, 4096, which agrees with the claim but does not
  settle it.
