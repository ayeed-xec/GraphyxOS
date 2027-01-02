<!-- SPDX-License-Identifier: BSD-2-Clause -->
<!-- Copyright (c) 2026 The GRAPHYX Authors -->

# APFS and xnu: the kernel and userland interfaces

This file lists what our APFS kext must implement against xnu, what userland
calls reach it, and where the line falls between interfaces that are defined in
open xnu and behaviour that only Apple's closed `apfs.kext` defines.

All `Kernel/xnu/...` references are to the pinned tree in this repository,
`xnu-12377.121.6` (APSL-2.0), read 2026-12-20. Line numbers are for that tree
only. HFS references are to `apple-oss-distributions/hfs` tag `hfs-715.120.4`
(APSL-2.0), read 2026-12-20.

Marker legend: **OPEN** = defined in open xnu source (we can implement it
exactly); **CLOSED** = xnu only forwards an opcode or name, and the semantics
live in Apple's closed apfs.kext or userland, so they must be inferred from
public documentation and confirmed against real macOS. `SPEC-SILENT:` and
`AMBIGUOUS:` mark gaps.

## 1. Registering the file system

- `struct vfs_fsentry` — `bsd/sys/mount.h:569`. Fields: vfsops pointer, count
  and NULL-terminated array of `vnodeopv_desc` pointers, type number, name
  (`MFSNAMELEN`), flags. **OPEN.**
- `vfs_fsadd()` — declared `bsd/sys/mount.h:875`, defined
  `bsd/vfs/kpi_vfs.c:963`; `vfs_fsremove()` at `bsd/vfs/kpi_vfs.c:1190`.
- Table flags, `bsd/sys/mount.h:551-566`. For APFS we expect to need the same set
  HFS uses (see 9.2): `VFS_TBLNOTYPENUM`, `VFS_TBLLOCALVOL`,
  `VFS_TBLREADDIR_EXTENDED`, `VFS_TBL64BITREADY`, `VFS_TBLVNOP_PAGEINV2`,
  `VFS_TBLVNOP_PAGEOUTV2`, `VFS_TBLTHREADSAFE`, `VFS_TBLCANMOUNTROOT`,
  `VFS_TBLVNOP_SECLUDE_RENAME`, `VFS_TBLNATIVEXATTR`, plus
  `VFS_TBLDIRLINKS` only if we support directory hard links.
  `VFS_TBLCANMOUNTROOT` is translated to `VFC_VFSCANMOUNTROOT` at
  `bsd/vfs/kpi_vfs.c:1070`.
- The name must be exactly `"apfs"`: xnu compares the string in
  `bsd/vfs/kpi_vfs.c:782` (vfs_getattr volume-name special case),
  `bsd/kern/imageboot.c:302` (`kernel_mount("apfs", ...)`), and
  `Commands/diskdev_cmds/mount.tproj/mount.c:168`.
- Vnode tag `VT_APFS` exists in `bsd/sys/vnode.h:119`. Several xnu paths gate on
  it: `F_TRANSFEREXTENTS`-style checks in `bsd/kern/kern_descrip.c:4651,4670`
  (HFS or APFS) and `:4785,4804` (APFS only). We must create vnodes with
  `VT_APFS` to get these paths.
- `FS_PRIVATE_TAG_APFS` (`bsd/sys/vnode.h:1618`) is checked in
  `bsd/vfs/kpi_vfs.c:1763,1778`; `apfs_smr` is an exported SMR domain declared
  at `bsd/sys/vnode.h:873`. SPEC-SILENT: no comment says what Apple's kext
  stores there; we only need it if those KPIs are used.

## 2. `struct vfsops` (`bsd/sys/mount.h:581`)

| Entry | Line | Notes for APFS |
|---|---|---|
| `vfs_mount` | 595 | Parse mount args, open container, pick checkpoint, mount volume. Must clean up on failure. Called for update/reload too. |
| `vfs_start` | 607 | Trivial. |
| `vfs_unmount` | 619 | Final checkpoint; honour `MNT_FORCE`. |
| `vfs_root` | 631 | Return root dir vnode (inode 2 in APFS; see on-disk-format.md) with iocount. |
| `vfs_quotactl` | 643 | APFS has no quotas in the reference; return `ENOTSUP`. |
| `vfs_getattr` | 655 | Fills `struct vfs_attr` (statfs and `ATTR_VOL_*`, capabilities, see 6). |
| `vfs_sync` | 667 | Write a checkpoint. |
| `vfs_vget` | 679 | Inode number to vnode; needed for volfs/`fsgetpath`/NFS. |
| `vfs_fhtovp`/`vfs_vptofh` | 694/706 | NFS export; later milestone. |
| `vfs_init` | 720 | One-time init. |
| `vfs_sysctl` | 732 | `vfs.generic.apfs.*` names (see 7.4). |
| `vfs_setattr` | 744 | Volume name change. |
| `vfs_ioctl` | 761 | Receives `VFSIOC_*` (snapshot mount/revert/root, mount-by-role). |
| `vfs_vget_snapdir` | 774 | Return the snapshot directory vnode; called by `bsd/vfs/kpi_vfs.c:424-432` and used by the `fs_snapshot` paths. |

`vfs_statfs` is commented out (`mount.h:656`); statfs goes through
`vfs_getattr`.

## 3. Vnode operations

Descriptor types: `struct vnodeopv_entry_desc` `bsd/sys/vnode.h:878`,
`struct vnodeopv_desc` `bsd/sys/vnode.h:882`; the `vnop_*_desc` externs are in
`bsd/sys/vnode_if.h:96-152` and `:1466-1534` (xattrs). A disk FS provides one
table for regular vnodes and, like HFS, separate tables for fifos and device
special files (HFS registers several `opv_desc`s from `core/hfs_iokit.cpp`).

Required for a read-only mount (milestone 1): lookup (`vnode_if.h:96`, KPI
`kpi_vfs.c:3567`), open/close (107/108), access (109), getattr (110), read (112),
readdir (129), readdirattr (130), getattrlistbulk (131, KPI `kpi_vfs.c:5599`,
caller `bsd/vfs/vfs_attrlist.c:4437`), readlink (132), inactive/reclaim
(133/134), pathconf (136), pagein (140, KPI `kpi_vfs.c:5922`), mmap/mnomap
(119/120), blktooff/offtoblk (145/146), blockmap (147, KPI `kpi_vfs.c:6374`),
strategy (148, KPI `kpi_vfs.c:6423`), getxattr/listxattr (1466/1534), ioctl
(114, KPI `kpi_vfs.c:4110`), select (115).

Required for read-write (milestone 2): create (104), mknod (106), setattr (111),
write (113), fsync (121), remove (122), link (123), rename/renamex (124/125,
renamex carries `RENAME_SWAP`/`RENAME_EXCL`), mkdir/rmdir (126/127), symlink
(128), advlock (137), allocate (139, backs `F_PREALLOCATE`), pageout (141, KPI
`kpi_vfs.c:5961`), bwrite (149), setxattr/removexattr (1489/1511),
exchange (116, KPI `kpi_vfs.c:4212`, caller `vfs_syscalls.c:11620`).

Milestone 3+: clonefile (144, KPI `kpi_vfs.c:6110`, caller
`bsd/vfs/vfs_syscalls.c:9309`), copyfile (143, KPI `kpi_vfs.c:6067`), monitor
(150, KPI `kpi_vfs.c:6505`), verify (152, used for sealed/authenticated data;
see security.md), revoke (117).

HFS's own table (apple-oss-distributions/hfs at hfs-715.120.4, not in this tree: `core/hfs_vnops.c:7357-7416`) also lists searchfs and the
named-stream ops (`getnamedstream`, `makenamedstream`, `removenamedstream`)
used for resource forks. SPEC-SILENT: which of these Apple's APFS kext
registers is not documented; searchfs and named streams must be checked by
behaviour on macOS (e.g. `searchfs(2)` and `..namedfork/rsrc` on an APFS
volume).

### 3.1 Data path

- Regular file I/O goes through UBC: `cluster_read()`
  `bsd/vfs/vfs_cluster.c:4594`, `cluster_write()` `:2979`, `cluster_pagein()`
  `:2736`, `cluster_pageout()` `:2651`, `cluster_push()` `:6529`. These call
  back into our `VNOP_BLOCKMAP` to map file offsets to device blocks and
  `VNOP_STRATEGY` to issue I/O. APFS extents map file offset to physical block
  directly, so blockmap is a lookup in the extent tree (see on-disk-format.md).
- Size changes: `ubc_setsize()` `bsd/kern/ubc_subr.c:1346`, `ubc_getsize()`
  `:1370`; `ubc_msync()` `:1776` for flushing on fsync/truncate.
- Metadata I/O: `buf_bread()` `bsd/vfs/vfs_bio.c:2498`, `buf_meta_bread()`
  `:2514`, `buf_breadn()` `:2529`, `buf_bwrite()` `:2548`, `buf_bdwrite()`
  `:2696`, `buf_bawrite()` `:2738`, `buf_getblk()` `:3245`, all against the
  device vnode. AMBIGUOUS: APFS is copy-on-write and its object map makes
  "block N" a moving target, so the core library will likely do its own object
  cache and only use `buf_*` on the device vnode by physical address. This is
  a design choice for architecture.md, not something xnu dictates.
- Compression: xnu ships decmpfs in the kernel (`bsd/kern/decmpfs.c`); the FS
  calls `decmpfs_cnode_init()` `:300`, `decmpfs_file_is_compressed()` `:741`,
  `decmpfs_read_compressed()` `:1649` and `decmpfs_pagein_compressed()`
  `:1279` from its read/pagein vnops. Decompressors register via
  `register_decmpfs_decompressor()` `:1091`. **OPEN** framework; which
  compression types Apple's kext registers (e.g. LZFSE, LZVN) is CLOSED and
  is a behaviour.md item.
- Device properties set by xnu at mount time from the device vnode:
  `MNTK_VIRTUALDEV` / `MNTK_SSD` from `DKIOCISVIRTUAL` / `DKIOCISSOLIDSTATE`
  (`bsd/vfs/vfs_subr.c:4535-4546`), and an APFS Fusion check via
  `DKIOCGETAPFSFLAVOUR` (`vfs_subr.c:4715-4718`, ioctl defined in
  `bsd/sys/disk_private.h:93`, flavours `:89-91`). `DKIOCAPFSGETWBCRANGE` and
  `DKIOCAPFSRELEASEWBCRANGE` (`disk_private.h:102-103`) are used by the
  hibernation/swap file pinning in `bsd/kern/kern_symfile.c:329,647` — the
  device (our container media) must answer these if we support hibernation.

## 4. Mounting, root, and volume groups

### 4.1 Ordinary mount

`mount(2)`/`__mac_mount` → `mount_common()` in `bsd/vfs/vfs_syscalls.c` →
`VFS_MOUNT`. Snapshot mounts use the same path with `KERNEL_MOUNT_SNAPSHOT`
(`vfs_syscalls.c:15331-15333`, inside `snapshot_mount()` at `:15244`) and then
`VFS_IOCTL(mp, VFSIOC_MOUNT_SNAPSHOT, ...)` (`vfs_syscalls.c:1680`;
`VFSIOC_MOUNT_SNAPSHOT` defined `bsd/sys/mount.h:793`).

### 4.2 Root mount

- `vfs_mountroot()` `bsd/vfs/vfs_subr.c:1203`, called from
  `bsd/kern/bsd_init.c:895`. It makes `rootvp` with `bdevvp(rootdev)` and walks
  the vfs table calling each `vfc_mountroot` (`vfs_subr.c` ~1234-1255). For a
  kext-registered FS, `vfc_mountroot` is NULL (`kpi_vfs.c:1031`) and
  `VFC_VFSCANMOUNTROOT` tells xnu to use the generic path through
  `vfs_mount`. `MNT_ROOTFS` is set at `vfs_subr.c:1147` (`mount.h:326`).
- Root device selection: `IOFindBSDRoot()` `iokit/bsddev/IOKitBSDInit.cpp:679`.
  With no `rd=`/`rootdev=` it matches an `IOMedia` whose `Content` is
  `"Apple_HFS"` (`IOKitBSDInit.cpp:878-883`). With `rd=uuid` + `boot-uuid=` it
  waits for the `boot-uuid-media` resource (`:850-866`, `IOUUIDMatching()`
  `:228`). **There is no APFS default here**: on real Macs the booter passes
  the root device, and Apple's closed APFS kext publishes the volume media
  (see 8). For GRAPHYX we must pass `rd=` or `rd=uuid boot-uuid=` from our
  booter, or match our own published media.
- After mount, xnu authenticates a sealed root with
  `VNOP_IOCTL(rootvnode, FSIOC_KERNEL_ROOTAUTH, ...)` (`bsd/kern/bsd_init.c:949`;
  ioctl `bsd/sys/fsctl.h:498`). The FS defines what "authenticated" means
  — **CLOSED** semantics (security.md). We may return `ENOTSUP` until
  milestone 6; check what `bsd_init.c` does on that error before relying on it.
- Root switching: `vfs_switch_root()` `vfs_subr.c:1554` (used by imageboot and
  preboot-to-real-root pivots), which moves `MNT_ROOTFS` (`:1753,1787`) and
  calls `FSIOC_KERNEL_ROOTAUTH` on the incoming root (`vfs_syscalls.c:4786`).
- Disk-image boot: `bsd/kern/imageboot.c:296-302` tries HFS then
  `kernel_mount("apfs", ...)` with `KERNEL_MOUNT_BASESYSTEMROOT`, then
  requires the image be chunklisted or "authAPFS" (`imageboot.c:323-353`,
  `FSIOC_KERNEL_ROOTAUTH` at `:334`).

### 4.3 Volume groups, data volume, firmlinks (ROSV)

- Under `CONFIG_ROSV_STARTUP` (`vfs_syscalls.c:1182,1683`), after the system
  volume is mounted xnu asks the *same file system* to mount the sibling
  volumes by role: `VFS_IOCTL(mp, VFSIOC_MOUNT_BYROLE, &fs_role_mount_args_t)`
  at `vfs_syscalls.c:1686` (data), `:1717` (VM), `:1755` (preboot/recovery).
  Roles and the ioctl: `bsd/sys/mount.h:805-821` (`VFS_SYSTEM_ROLE=1`,
  `VFS_RECOVERY_ROLE=4`, `VFS_VM_ROLE=8`, `VFS_PREBOOT_ROLE=16`,
  `VFS_DATA_ROLE=64`). The mount point constants, e.g.
  `/System/Volumes/Data` and `/System/Volumes/Preboot`, are at
  `vfs_subr.c:291-300`. **OPEN** interface; the kext must find the volume with
  that role in the same container and same volume group (on-disk role and
  group-id fields, see on-disk-format.md) — role-to-volume resolution is our
  code. The numbers above equal the Reference's `APFS_VOL_ROLE_SYSTEM`,
  `_RECOVERY`, `_VM`, `_PREBOOT` and `_DATA` (0x1, 0x4, 0x8, 0x10, 0x40);
  checked in review.md.
- Firmlinks: the VFS side is `vnode_setasfirmlink()`/`vnode_getfirmlink()`
  `bsd/vfs/vfs_cache.c:1361,1443`, and the control ioctl `FSIOC_FIRMLINK_CTL`
  `bsd/sys/fsctl.h:505`. Path code honours them
  (`safe_getpath_new(..., firmlink)` `vfs_syscalls.c:5855`, `F_GETPATH_NOFIRMLINK`
  `bsd/sys/fcntl.h:371`, `ATTR_CMNEXT_NOFIRMLINKPATH` `bsd/sys/attr.h:571`).
  **CLOSED**: where firmlinks are stored on disk and who calls
  `vnode_setasfirmlink` is Apple's kext. Apple's public statement is only that
  `/usr/share/firmlinks` lists them. Observed on macOS 26.3 (25D125), 2026-12-20:
  the file exists, 18 lines, each `<system path><TAB><data-volume relative path>`
  (for example `/Applications` to `Applications`); re-check on 26.5.
- Userland half: `Commands/diskdev_cmds/mount.tproj/mount.c:89-195` runs
  `/System/Library/Filesystems/apfs.fs/Contents/Resources/apfs_boot_util` in
  phases and reads `sysctl vfs.generic.apfs.rosp` (`mount.c:176`); it links
  `<APFS/APFS.h>` (`mount.c:76-77`) and calls `APFSContainerMigrateMediaKeys`
  (`mount.c:409`). **CLOSED**: `APFS.framework` and `apfs_boot_util` are not
  open; we must provide our own with the same name and phase contract, or
  patch mount.
- Boot UUIDs: `kern.apfsprebootuuid` and friends,
  `bsd/kern/kern_sysctl.c:3083-3165`, read `apfs-preboot-uuid` from the device
  tree via `IOGetApfsPrebootUUID()` `iokit/bsddev/IOKitBSDInit.cpp:456` and
  `IOGetAssociatedApfsVolgroupUUID()` `:485`. Our booter must set these. The
  only `bootsessionuuid` code in this tree is a hypervisor sysctl
  (`bsd/kern/hvg_sysctl.c:122-169`); SPEC-SILENT for APFS.

## 5. Snapshots, clones and related syscalls

| Syscall (`bsd/kern/syscalls.master`) | Kernel entry | Reaches FS via |
|---|---|---|
| `fs_snapshot` #518 (line 821) | `vfs_syscalls.c:15441`, ops `bsd/sys/snapshot.h:80-85` | create: `snapshot_create` `:14940` → `vn_create` in the snapshot dir from `vfs_vget_snapdir`; delete `:14999`; rename `:15137`; revert `:15039` → `VFS_IOCTL(VFSIOC_REVERT_SNAPSHOT)` `:15099` (also legacy `APFSIOC_REVERT_TO_SNAPSHOT` `_IOW('J',1,...)` at `:176,15116`); mount `:15244`; root `:15355` → `VFSIOC_ROOT_SNAPSHOT` `:15408` |
| `clonefileat` #462, `fclonefileat` #517 | `vfs_syscalls.c:9399,9445` | `VNOP_CLONEFILE` `:9309` |
| `getattrlistbulk` #461 | `vfs_attrlist.c:4254` | `VNOP_GETATTRLISTBULK`, with a generic fallback via readdir+getattr in the same file |
| `getattrlist`/`setattrlist` | `vfs_attrlist.c:3627,4931` | `VNOP_GETATTR/SETATTR` with `vnode_attr` |
| `fsctl` #242, `ffsctl` #245 | `vfs_syscalls.c:13701,13760` | `VNOP_IOCTL` |
| `fsgetpath` #427, `fsgetpath_ext` #217 | `vfs_syscalls.c:14464` | `VFS_VGET` |
| `exchangedata` | caller `vfs_syscalls.c:11620` | `VNOP_EXCHANGE` |

Snapshot listing (`fs_snapshot_list`, `libsyscall/wrappers/fs_snapshot.c:41`) is
`getattrlistbulk` on the snapshot directory. Snapshot flags/entitlements:
`vfs_syscalls.c:15422` checks `com.apple.private.apfs.arv.limited.snapshot`
— an Apple entitlement; we decide our own policy.

## 6. ioctls, fsctls and fcntls the kext must answer

**OPEN definitions** (`bsd/sys/fsctl.h`): `FSIOC_SYNC_VOLUME` :343,
`FSIOC_FIOSEEKHOLE`/`SEEKDATA` :370-372 (lseek `SEEK_HOLE`/`SEEK_DATA`, used by
copyfile, see 10), `FSIOC_CAS_BSDFLAGS` :382, `FSIOC_FD_ONLY_OPEN_ONCE` :385,
`FSIOC_GRAFT_FS`/`UNGRAFT_FS`/`AUTH_FS` :390-396 (cryptex grafting),
`FSIOC_GET_GRAFT_INFO` :454 (group 'J', "used to be defined in APFS" :453),
`FSIOC_DIRLSEEK` :466, `SPOTLIGHT_IOC_GET_MOUNT_TIME` :478 (HFS and APFS),
`FSIOC_FREEZE_EXTENTS`/`THAW_EXTENTS` :485-489, `FSIOC_EVAL_ROOTAUTH` :494,
`FSIOC_KERNEL_ROOTAUTH` :498, `FSIOC_FIRMLINK_CTL` :505. Dispatch in
`fsctl_internal`, `vfs_syscalls.c:13578-13670`.

**fcntls** (`bsd/sys/fcntl.h`) forwarded to the FS by
`bsd/kern/kern_descrip.c`: `F_PREALLOCATE` :295 (→ `VNOP_ALLOCATE`,
`kern_descrip.c:3371`), `F_PUNCHHOLE` :365 (`kern_descrip.c:3463`),
`F_TRIM_ACTIVE_FILE` :367, `F_SPECULATIVE_READ` :369, `F_LOG2PHYS_EXT` :321
(`kern_descrip.c:3828`, via blockmap), `F_FULLFSYNC` :305
(`kern_descrip.c:3960`), `F_BARRIERFSYNC` :352, `F_NOCACHE` :302,
`F_TRANSFEREXTENTS` :382 (`kern_descrip.c:4764`), `F_ATTRIBUTION_TAG` :384,
`F_NOCACHE_EXT` :385.

**APFS-private ioctls referenced by open xnu** (group `'J'`; values given,
semantics **CLOSED**):
- `APFSIOC_REVERT_TO_SNAPSHOT` `_IOW('J',1,u_int64_t)` —
  `vfs_syscalls.c:176`, `kern_descrip.c:2359`.
- `APFSIOC_NEXT_LINK` `_IOWR('J',10,uint64_t)` — `bsd/vfs/vfs_fsevents.c:1053-1082`;
  iterates sibling hard links; FSes that lack it lose fsevents for siblings
  (`:1082`), so it is optional. The id that comes back goes to `VFS_VGET`, and `build_path` then
  asks for the name and the parent of *that* link. So `apfs.kext` marks a file with several names
  (`vnode_setmultipath`), which makes every lookup of it come to the file system, and keeps for
  each file the links by which the last 8 threads reached it. Name, parent and link id of a file
  come from the record of the link the calling thread used, or else of the one used last; if that
  name is gone, of the link with the lowest id, which is also the name the inode has then
  (probes Q.6). `F_GETPATH` does not ask the file system and gives the name used last.
- `APFSIOC_GET_SYNC_ROOT` `_IOR('J',115,uint64_t)` — `vfs_syscalls.c:12352-12356`.
- `APFSIOC_IS_GRAFT_SUPPORTED` `_IO('J',133)` — `kern_descrip.c:2363`.
All other `APFSIOC_*` used by Apple's `diskutil`/`APFS.framework` are not in
open source. SPEC-SILENT: their numbers and structures. We must not copy
them from headers in Apple's SDK unless the SDK header is itself published
under a licence we accept; otherwise we define our own private ioctls for our
own tools.

### 6.1 Attributes userland expects (`bsd/sys/attr.h`)

- Capabilities: `VOL_CAP_FMT_SHARED_SPACE` :297, `VOL_CAP_FMT_VOL_GROUPS` :298,
  `VOL_CAP_FMT_SEALED` :299 (doc comments :254-269), `VOL_CAP_INT_CLONE` :403,
  `VOL_CAP_INT_SNAPSHOT` :404, `VOL_CAP_INT_RENAME_SWAP` :405 (doc :359-363), plus
  the long-standing FMT/INT bits above them in the same header.
- Extended common attributes `ATTR_CMNEXT_*` :568-581: RELPATH, PRIVATESIZE,
  LINKID, NOFIRMLINKPATH, REALDEVID, REALFSID, CLONEID, EXT_FLAGS,
  RECURSIVE_GENCOUNT, ATTRIBUTION_TAG, CLONE_REFCNT (valid mask `0x1ffc`).
  CLONEID / CLONE_REFCNT / PRIVATESIZE map onto APFS clone and extent
  reference-count state: AMBIGUOUS how macOS computes PRIVATESIZE for clones;
  test on macOS.
- Each is set through `struct vfs_attr` / `struct vnode_attr` fields in
  `vfs_getattr` / `vnop_getattr`; the mapping is in `bsd/vfs/vfs_attrlist.c`.

## 7. IOKit side

### 7.1 What open xnu expects

- xnu's BSD layer only sees block devices that an IOKit storage driver has
  published as `IOMedia` with a BSD name (`kIOBSDNameKey`, used at
  `iokit/bsddev/IOKitBSDInit.cpp:211,967`). Root matching is on `IOMedia`
  properties (`Content`, UUID) as in 4.2.
- The `IOMedia` and `IOMediaBSDClient` classes themselves are **not** in xnu:
  they are in IOStorageFamily, which is a separate Apple project. We have no
  local copy in this repository (searched 2026-12-20). SPEC-SILENT here;
  the storage-family design doc must cover it.
- An FS kext loads by matching `IOResources`/`IOBSD` like HFS does
  (`core/macosx-Info.plist`, lines 25-38) and calls `vfs_fsadd` in its
  IOService `start` (`core/hfs_iokit.cpp:75-116`). That is all the IOKit an
  FS kext strictly needs.

### 7.2 What Apple's closed APFS adds

On a real Mac the GPT partition with type GUID
`7C3457EF-0000-11AA-AA11-00306543ECAC` (the APFS container type; source:
Apple File System Reference, see on-disk-format.md) is published as an
`IOMedia` with that content hint. Apple's closed APFS kext matches it, then
publishes a *container* object and one child `IOMedia` per volume (the
`diskNsM` nodes); the class names such as `AppleAPFSContainerScheme`,
`AppleAPFSContainer` and `AppleAPFSVolume` are observed in `ioreg` output and
are **not** defined anywhere in open source. Observed with `ioreg -c IOMedia`
and `ioreg -l` on macOS 26.3 (25D125), 2026-12-20: media classes
`AppleAPFSMedia`, `AppleAPFSVolume` and `AppleAPFSSnapshot` alongside plain
`IOMedia`; `Content` values `7C3457EF-...` (container partition),
`EF57347C-...` (the container media Apple's kext publishes), `41504653-...`
(each volume), plus `52637672-...` and `69646961-...` on Apple's internal disk
(roles not established here). The scheme class name was not checked; re-check
everything on 26.5. Nothing in xnu requires those names; but
`diskutil`, `DiskArbitration` and the booter look for them.

For GRAPHYX: the kext should be an `IOMedia` filter that matches content hint
`7C3457EF-...`, and publishes one `IOMedia` per volume (BSD names
`diskNsM`), whose I/O it passes to the container device. Each volume media
must answer `DKIOCISSOLIDSTATE`, `DKIOCISVIRTUAL`, `DKIOCGETFEATURES`
(`vfs_subr.c:4535-4548`) and `DKIOCGETAPFSFLAVOUR` (`vfs_subr.c:4717`). The
FS's `vfs_mount` then receives the volume's device vnode. AMBIGUOUS: whether
to mount the volume through its own `IOMedia` (Apple's model) or through the
container device plus a volume index in mount args; the former is needed for
`diskutil`/DiskArbitration compatibility.

### 7.3 Key store

`IOGetAPFSKeyStoreData()`/`IOSetAPFSKeyStoreData()`
(`iokit/Kernel/i386/IOKeyStoreHelper.cpp:50-170`) pass a key blob from the
booter (`args->apfsDataStart/Size`, `:160-168`) to the kext, once. **OPEN**
transport; the blob's content is CLOSED (security.md).

### 7.4 sysctls

`vfs.generic.apfs.rosp` is read by mount (`mount.c:176`). The kext publishes
this under its `vfs_sysctl` / sysctl node. SPEC-SILENT: meaning ("read-only
system partition" is a guess from the name; confirm on macOS).

## 8. Open xnu vs closed apfs.kext — summary

| Area | Open xnu (exact) | Closed (infer + test) |
|---|---|---|
| Registration, vfsops, vnops, cluster/UBC, buf | all of 1-3 | — |
| decmpfs | framework, hooks | which compressors APFS registers |
| Snapshots | syscall, `VFSIOC_*`, snapdir hook | on-disk snapshot semantics in the FS |
| Volume roles | `VFSIOC_MOUNT_BYROLE`, role numbers | finding sibling volumes |
| Firmlinks | vnode KPIs, `FSIOC_FIRMLINK_CTL` | storage and setup |
| Root auth / SSV | `FSIOC_KERNEL_ROOTAUTH`, `FSIOC_EVAL_ROOTAUTH`, `vnop_verify` | the seal check |
| `APFSIOC_*` | 4 numbers in xnu | all others |
| IOKit | IOMedia matching for root, BSD names | container/volume media classes, IOStorageFamily |
| Userland | `mount` calls apfs_boot_util, `<APFS/APFS.h>` | APFS.framework, apfs_boot_util, diskutil |

## 9. Worked example: Apple's open HFS project

Tree fetched with `gh api repos/apple-oss-distributions/hfs/git/trees/main`
(415 paths, tag `hfs-715.120.4`).

### 9.1 Layout

- `core/` (73 files): the kext. B-tree code (`BTree*.c`), catalog, extents,
  journal (`hfs_journal.c`), vfsops (`hfs_vfsops.c`), vnops (`hfs_vnops.c`,
  `hfs_readwrite.c`, `hfs_lookup.c`, `hfs_link.c`, `hfs_attrlist.c`), the
  IOKit glue `hfs_iokit.cpp`, the on-disk header `hfs_format.h` and
  `macosx-Info.plist`.
- `lib_fsck_hfs/` (54) + `fsck_hfs/` (12): fsck is a library plus a thin tool.
- `newfs_hfs/` (8), `mount_hfs/` (8), `hfs_util/` (15, `hfs.util`),
  `fstyp_hfs/` (4).
- `fs/Info.plist`: the `hfs.fs` bundle in `/System/Library/Filesystems`.
- `livefiles_hfs_plugin/` (81): user-space FS module; `hfs_appex/`: FSKit.
- `tests/`, `hfs_xctests/`.

Notably, HFS does **not** share one core library between kext and tools:
`lib_fsck_hfs` reimplements on-disk handling. Our plan (one shared C core)
departs from Apple's HFS model deliberately; that is an architecture.md
decision.

### 9.2 Kext entry

`core/hfs_iokit.cpp:68` defines an `IOService` subclass; `start()` (`:75`)
builds a `vfs_fsentry` (`:103-110`, flags as listed in 1) and calls
`vfs_fsadd` (`:113`). `core/hfs_vfsops.c:4552` is the vfsops table (mount,
start, unmount, root, quotactl, getattr, sync, vget, fhtovp, vptofh, init,
sysctl, setattr, ioctl). `core/hfs_vnops.c:7357-7416` is the vnop table; its
list (lookup, create, mknod, open, close, getattr, setattr, read, write,
ioctl, select, revoke, exchange, mmap, fsync, remove, link, rename, renamex,
mkdir, rmdir, symlink, readdir, readdirattr, readlink, inactive, reclaim,
strategy, pathconf, advlock, allocate, searchfs, bwrite, pagein, pageout,
copyfile, blktooff, offtoblk, blockmap, the four xattr ops, three named-stream
ops, getattrlistbulk, mnomap) is a good checklist for ours. HFS has no
clonefile or monitor vnop.

### 9.3 `.fs` bundle

`fs/Info.plist` has `FSMediaTypes` keyed by content hint (e.g.
`48465300-0000-11AA-AA11-00306543ECAC`, `Apple_HFS`, `Apple_HFSX`, lines 23-113)
and `FSPersonalities` naming `FSMountExecutable`, `FSVerificationExecutable`,
`FSFormatExecutable` (lines 142-199). Our `apfs.fs` should carry
`7C3457EF-0000-11AA-AA11-00306543ECAC` the same way, which is how
DiskArbitration and `fsck -p` find `fsck_apfs`/`newfs_apfs`/`apfs.util`.

## 10. Userland interfaces

- libsyscall wrappers in `Kernel/xnu/libsyscall/wrappers/`:
  `fs_snapshot.c:35-78` (`fs_snapshot_create/list/delete/rename/revert/root/mount`),
  `clonefile.c:28` (`clonefile` → `clonefileat`). `getattrlist`, `fsctl` etc.
  are plain stubs generated from `syscalls.master`.
- `copyfile` (`apple-oss-distributions/copyfile`, tag `copyfile-240`, APSL):
  `copyfile.c:1166` tries `clonefileat()` first; `:2605-2805` copies sparse
  files with `lseek(SEEK_HOLE)` and `fcntl(F_PUNCHHOLE)`; `:2076,2930-2940`
  preserve decmpfs compression via `UF_COMPRESSED` and the decmpfs xattr. So
  clone, hole and decmpfs support in the kext are visible to every Finder
  copy.
- `Commands/diskdev_cmds`: `mount.tproj` (APFS hooks above),
  `fsck.tproj` (dispatches `fsck_<type>`), `fstyp.tproj`, `newfs_fskit`,
  `fsck_fskit`. No APFS tool sources are there; `newfs_apfs`, `fsck_apfs`,
  `apfs.util`, `apfs_boot_util` and `diskutil apfs` are all closed.

## 11. Building the kext

`Kernel/kext.sh` (read 2026-12-20): one invocation per kext with
`--arch`, `--kernel-framework`, `--src`, `--plist`, `--out`. It compiles every
`*.c` / `*.cpp` **directly in `--src`** (not subdirectories, lines 58-83)
with `-mkernel -fapple-kext -Wall -Wextra -Werror`, include paths
`Kernel.framework/{Headers,PrivateHeaders}`, `Kernel/xnu/EXTERNAL_HEADERS` and
`$src/include`; generates `kmod_info` with bundle id
`org.graphyx.driver.<Name>` and requires `<Name>_start`/`<Name>_stop`
(lines 85-91); adds `cplus_start/stop` from
`Kernel/xnu/libkern/kmod/` (lines 101-110); links with ld64 `-kext`
(line 113). Consequences for APFS:

- The shared core library cannot simply live in a sibling folder: either the
  build copies/symlinks core sources into the kext's `--src`, or `kext.sh`
  gains a way to take extra source directories or a prebuilt static archive.
  That is a small change to `kext.sh` to be decided in architecture.md.
- `-Werror` and `-nostdinc` mean the core must be freestanding C (no libc
  headers), with a thin platform layer for allocation, locking and I/O.
- The kext sits under `Kernel/Extensions/` (README there), and links
  against `Kernel/libcc_kext` for crypto (milestone 5).
- The bundle id is Apple's, `com.apple.filesystems.apfs` (ADR-840): it is a
  name other software may look up. SPEC-SILENT whether anything in userland
  keys on it; DiskArbitration keys on the `.fs` bundle and fs name instead.

## 12. Open questions for testing on macOS 26.5

1. Exact vnop set Apple's APFS registers (searchfs, named streams, monitor).
2. `IOMedia` tree and property names under an APFS container (`ioreg -l`).
3. Meaning of `vfs.generic.apfs.rosp` and the `apfs_boot_util` phases.
4. How firmlinks are stored and loaded.
5. How `ATTR_CMNEXT_PRIVATESIZE`/`CLONE_REFCNT` are computed for clones.
6. Behaviour when `FSIOC_KERNEL_ROOTAUTH` fails or is unsupported on our root.

## Sources

| Source | Licence | Read | Covers |
|---|---|---|---|
| `Kernel/xnu` (xnu-12377.121.6): `bsd/sys/{mount.h,vnode.h,vnode_if.h,attr.h,fsctl.h,fcntl.h,snapshot.h,disk_private.h}`, `bsd/vfs/{kpi_vfs.c,vfs_syscalls.c,vfs_subr.c,vfs_attrlist.c,vfs_bio.c,vfs_cluster.c,vfs_cache.c,vfs_fsevents.c}`, `bsd/kern/{bsd_init.c,imageboot.c,kern_descrip.c,kern_sysctl.c,kern_symfile.c,decmpfs.c,ubc_subr.c,hvg_sysctl.c,syscalls.master}`, `iokit/bsddev/IOKitBSDInit.cpp`, `iokit/Kernel/i386/IOKeyStoreHelper.cpp`, `libsyscall/wrappers/{fs_snapshot.c,clonefile.c}` | APSL-2.0 | 2026-12-20 | all kernel interfaces above |
| https://github.com/apple-oss-distributions/hfs tag hfs-715.120.4: tree, `core/hfs_vfsops.c`, `core/hfs_vnops.c`, `core/hfs_iokit.cpp`, `core/macosx-Info.plist`, `fs/Info.plist` | APSL-2.0 | 2026-12-20 | kext + tools layout |
| https://github.com/apple-oss-distributions/copyfile tag copyfile-240, `copyfile.c` | APSL-2.0 | 2026-12-20 | clone/sparse/decmpfs use |
| `Commands/diskdev_cmds` (local) `mount.tproj/mount.c` | APSL-2.0 | 2026-12-20 | APFS boot mount phases |
| `Kernel/kext.sh`, `Kernel/Extensions/README.md` | BSD-2-Clause | 2026-12-20 | kext build |
