<!-- SPDX-License-Identifier: BSD-2-Clause -->
<!-- Copyright (c) 2026 The GRAPHYX Authors -->

# APFS for GRAPHYX: proposed architecture

Status: proposal (research-apfs, 2026-12-20). The decision it rests on is the
ADR-117 in [Docs/DECISIONS.md](../../DECISIONS.md). Format facts are in
[on-disk-format.md](on-disk-format.md), behaviour in [behaviour.md](behaviour.md),
kernel interfaces in [xnu-integration.md](xnu-integration.md), crypto in
[security.md](security.md), and observations from a real Mac in [probes.md](probes.md).

## 1. Pieces

| Piece | What it is | Folder | Manifest | Licence |
|---|---|---|---|---|
| core | Freestanding C library: on-disk structures, Fletcher-64, object map, B-trees, space manager, checkpoints, transactions, FS-record layer, name hashing, keybag and crypto-state parsing, seal verification | `Kernel/libapfs/` (`src/`, `include/apfs/`) | `Manifests/libapfs/` | BSD-2-Clause |
| kext | `apfs.kext`: xnu VFS (`vfs_fsentry`, vfsops, vnops), IOKit container/volume media, buffer cache and UBC glue | `Kernel/Extensions/apfs/` | `Manifests/apfs-kext/` | BSD-2-Clause |
| libapfs (user) | The same core built as a static library for user space, plus a block-device and image I/O back end | built from `Kernel/libapfs/` | `Manifests/libapfs-user/` | BSD-2-Clause |
| tools | `newfs_apfs`, `fsck_apfs`, `apfs.util`, and the `diskutil apfs` verbs we need | `Commands/apfs_cmds/` | `Manifests/apfs_cmds/` | BSD-2-Clause |
| image builder | Host tool that writes a bootable APFS container from a staged root (used by the build, like `Boot/mkfat`) | `Boot/mkapfs/` | none, like `Boot/mkfat` | BSD-2-Clause |
| boot reader | Read-only subset of the core linked into the UEFI loader | `Boot/loader/` (links `libapfs`) | existing loader manifest | BSD-2-Clause |
| `apfs.fs` bundle | `/System/Library/Filesystems/apfs.fs` with `Info.plist` and `apfs.util`, shaped like Apple's `hfs.fs` (see xnu-integration.md, HFS worked example) | produced by `Manifests/apfs_cmds/` | — | BSD-2-Clause |

The precedent is `Kernel/libcc_kext`: one freestanding C tree that the kernel
links, and that `Manifests/libcorecrypto` also builds for user space. The core is
first-party code, so it has no `VENDORS` pin and no upstream folder (ADR-49, ADR-71).
None of these folders exists yet; each is added to `Tools/ci/layout.txt` and
DESIGN.md 3.2 in the same change that creates it (ADR-30).

Apple does not publish an APFS project, so the folder names are ours. They follow
Apple's naming where Apple has a product of the same name: `apfs.kext`,
`apfs.fs`, `newfs_apfs`, `fsck_apfs`, `apfs.util`.

## 2. The core library

Rules: C17, freestanding (no libc, no malloc of its own), no global state, every
function reentrant. Everything it needs from its host comes through one ops table:

```c
struct apfs_host {
    int   (*read_blocks)(void *dev, uint64_t paddr, uint32_t count, void *buf);
    int   (*write_blocks)(void *dev, uint64_t paddr, uint32_t count, const void *buf);
    int   (*barrier)(void *dev);
    void *(*alloc)(size_t n);
    void  (*free)(void *p, size_t n);
    void  (*lock)(void *l);   void (*unlock)(void *l);
    const struct apfs_crypto *crypto;   /* corecrypto-backed; NULL = no encryption */
    void  (*log)(int level, const char *fmt, ...);
};
```

Layers, each depending only on the ones above it:

1. `obj`: object header, Fletcher-64 verify and compute, type and flag checks.
2. `nx`: container superblock, checkpoint selection (scan of the descriptor
   ring, highest valid xid, fallback), ephemeral objects, `nx_fs_oid` table.
3. `omap`: object map lookup by (oid, xid), and insertion on write.
4. `btree`: generic B-tree over fixed and variable keys, root/non-root nodes,
   table of contents, free lists, copy-on-write split and merge. One
   implementation serves the omap, FS, extent-ref, snapshot-meta, fext and
   integrity trees through a key-compare callback.
5. `spaceman`: chunk-info and chunk-address blocks, bitmaps, free queues,
   internal pool. Read-only builds compile this out.
6. `txn`: transaction context: dirty-object set, copy-on-write allocation, and
   checkpoint write ordering (data, then checkpoint map and ephemeral objects,
   then barrier, then superblock, then barrier).
7. `fs`: volume superblock, j-key records (inode, drec with hash, xattr, extent,
   dstream, sibling, snapshot), extended fields, name normalisation and hashing.
8. `crypto`: keybag and crypto-state parsing and AES-XTS block decryption
   through `apfs_host.crypto`. No key derivation is guessed (security.md).
9. `seal`: integrity-metadata and fext checks, hash verification.

Every value read from disk is treated as untrusted: bounds-checked against the
block size and tree limits, with checksum first and type second. Every failure
returns an error code, never panics (the kernel host turns errors into `EIO`
and marks the mount read-only).

## 3. Kext

`apfs.kext` is thin: VFS and IOKit glue only, no format knowledge.

- **IOKit:** an `IOMedia` client that matches the content hint
  `7C3457EF-0000-11AA-AA11-00306543ECAC` and publishes one child `IOMedia`
  per volume with content `41504653-0000-11AA-AA11-00306543ECAC`, as observed
  on macOS 26.3 (xnu-integration.md). The class names Apple uses
  (`AppleAPFSMedia`, `AppleAPFSVolume`, `AppleAPFSSnapshot`) are observed in
  `ioreg` but not defined anywhere public; matching them exactly is only
  needed if userland that names them (DiskArbitration, diskutil) is to be
  unmodified. That is open question A-1 (roadmap.md). IOStorageFamily is not
  in xnu or this repo and is a prerequisite (xnu-integration.md).
- **VFS:** `vfs_fsadd` with the name `apfs` and `VT_APFS`, because xnu tests
  for both (xnu-integration.md lists the places). vfsops and vnops are in
  xnu-integration.md, grouped by milestone. File data goes through
  `cluster_read`/`cluster_write` with `VNOP_BLOCKMAP` resolving extents
  through the core; metadata through `buf_meta_bread`, with the core's
  `read_blocks` implemented on the buffer cache.
- **Build:** `Kernel/kext.sh` compiles only the top-level sources of `--src`.
  The kext manifest therefore first builds `Kernel/libapfs` into a static
  archive with the same flags and links it in. This needs a small `kext.sh`
  option (`--archive`) or a manifest step; which one is decided when the kext
  lands. ADR-50 (`forge` frozen) applies only to `forge`, not to `kext.sh`.

## 4. User-space tools

All tools link `libapfs-user`, so their format code is the kernel's. The I/O
back end works on a raw device or an image file.

- `newfs_apfs`: create a container and volumes (roles, case sensitivity,
  quotas and reserves), matching Apple's flags where they are documented in
  its man page.
- `fsck_apfs`: verify checksums, the omap, every tree and the space manager,
  cross-check the extent reference counts, and print the same phase lines and
  return the same exit codes as Apple's (probes.md records them); `-n` first,
  repair later.
- `apfs.util`: probe and mount helper for `apfs.fs`, as `hfs.util` is for HFS.
- `diskutil` pieces: `apfs list`, `addVolume`, `deleteVolume`, snapshot verbs,
  routed through the same library rather than through closed frameworks.
- `mkapfs` (image builder): host tool, no kernel needed; writes a container
  from a directory tree, deterministically (fixed UUIDs and timestamps from
  `SOURCE_DATE_EPOCH`), so the build produces reproducible images.

## 5. Interfaces between pieces

| From | To | Interface |
|---|---|---|
| kext | core | `apfs_host` ops table plus the public `include/apfs/*.h` API |
| tools, mkapfs | core | same API through `libapfs-user` |
| loader | core | read-only subset (`APFS_READONLY`), loader-provided `apfs_host` |
| userland apps | kext | xnu syscalls only: `getattrlist`, `fsctl`, `clonefile`, `fs_snapshot_*`, `copyfile` (xnu-integration.md) |
| kext | corecrypto | `Kernel/libcc_kext` via `apfs_crypto`: AES-XTS, RFC 3394 key wrap, SHA-256 (security.md) |

## 6. What is not in scope

Fusion write support, hardware-bound encryption (Secure Enclave and T2 keys),
and Apple-signed seals are outside the design: security.md explains why.
Fusion read support is a later option, gated by the roadmap.
