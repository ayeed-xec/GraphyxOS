<!-- SPDX-License-Identifier: BSD-2-Clause -->
<!-- Copyright (c) 2026 The GRAPHYX Authors -->

# APFS behaviour beyond the on-disk format

This file covers the parts of APFS that the field layouts do not settle on their
own. Each section gives what the public sources say, where they say nothing, and a
procedure to confirm the behaviour against macOS 26.5.

Markers:

- `SPEC-SILENT:` the public sources say nothing.
- `AMBIGUOUS:` the sources can be read more than one way.
- `UNVERIFIED-memory:` prior knowledge I could not check against a source I read
  for this file. Do not implement it until it is confirmed.
- `GPL-observed:` not used in this file, because no GPL source was consulted.

"Ref" is the *Apple File System Reference*, revision 2020-06-22, downloaded from
developer.apple.com on 2026-12-20. Page numbers are PDF pages. xnu paths are under
`Kernel/xnu` at tag xnu-12377.121.6 (APSL-2.0).

I did not read the WWDC sessions, the support articles or the forensic papers named
in the task for this file. Every claim below that leans on them is marked
`UNVERIFIED-memory`. They should be read before the reviewer pass.

## 1. Crash and transaction semantics

What the sources say:

- A transaction identifier (`xid_t`) increases monotonically. Zero never
  appears on disk. Identifiers never restart and are never reused, and running out
  of them is an unrecoverable error (Ref p.12, "xid_t").
- Crash protection comes from two things together: checkpoints and copy-on-write
  of objects. In-memory state goes to disk in checkpoints, and a container
  superblock is written after each one. An interrupted checkpoint is invalid and is
  ignored on the next mount, so the file system rolls back to the last valid state
  (Ref p.8, "Container Layer"). A physical object's identifier is its address, so
  changing it means writing a new copy at a new address (Ref p.10).
- Ephemeral objects (space manager, reaper, object-map cache state and so on) live
  in memory and are saved only in the checkpoint data area (Ref p.8).

What we derive: the unit of atomicity is the checkpoint. Everything in one
checkpoint becomes visible, or none of it does, and the deciding write is the
checkpoint superblock with its checksum.

- `SPEC-SILENT:` which operations Apple groups into one transaction, and how many
  transactions go into a checkpoint.
- `SPEC-SILENT:` the write ordering and cache flushes (barriers / FUA) Apple uses
  before the superblock is written. We must order the writes ourselves: data and
  new metadata, then a flush, then the checkpoint-map blocks and superblock, then
  a flush.
- `SPEC-SILENT:` whether `fsync` forces a checkpoint, or uses some lighter
  mechanism. `F_FULLFSYNC` meaning a device cache flush is xnu-wide behaviour
  (`bsd/sys/fcntl.h`), not something APFS-specific.
- `SPEC-SILENT:` how often checkpoints are written.

How to confirm on macOS 26.5:

1. `hdiutil create -size 1g -fs APFS -layout GPTSPUD -o t.dmg` then
   `hdiutil attach -nomount t.dmg` and `diskutil apfs list`.
2. Make a known change, unmount, and snapshot the image bytes. Read the block-zero
   superblock and the descriptor-area superblocks with our own dump tool. Record
   `nx_next_xid` and `o_xid` before and after.
3. Crash shape: attach the image, write files, then `hdiutil detach -force`
   without `sync`. Repeat N times. Run `fsck_apfs -n` on each copy, then dump which
   checkpoint survived. This shows how far work rolls back, but not the internal
   ordering, which cannot be seen from userland.

## 2. Checkpoint selection on mount

What the sources say (Ref p.26, "Mounting an Apple File System Partition"):

1. Read block 0. It holds a container superblock copy, which may be stale.
2. Use its `nx_xp_desc_base` / `nx_xp_desc_blocks` to find the checkpoint
   descriptor area. If the top bit of `nx_xp_desc_blocks` is set, the area is not
   contiguous and `nx_xp_desc_base` is the physical OID of a B-tree that maps
   offsets to blocks (Ref p.28, `nx_xp_desc_base`).
3. Scan the area for `nx_superblock_t` and `checkpoint_map_phys_t` entries.
4. Choose the superblock with the largest xid that is well formed (valid magic
   and checksum). Its `nx_xp_desc_index` / `nx_xp_desc_len` name its map blocks.
   The area is a ring, so walking it can wrap around.
5. Load that checkpoint's ephemeral objects. If any one of them is malformed, the
   whole checkpoint is bad: go back to step 4 and use an older one.

- `SPEC-SILENT:` how far back to fall back, and whether Apple ever writes the
  recovered state back to block 0 during a read-only mount.
- `SPEC-SILENT:` what to do when block 0 is itself corrupt. The descriptor area
  cannot be found without it. Apple's behaviour here is unknown.
- `AMBIGUOUS:` the spec does not say whether "well formed" also requires each
  volume superblock reached through the omap to be valid, or only the container
  objects.

How to confirm: build an image with macOS. Use a byte tool to corrupt the checksum
of the newest descriptor-area superblock, then attach it on macOS. `diskutil apfs
list` and `fsck_apfs -n -l` (or the log) should show the older xid being used.
Repeat with a corrupted ephemeral object (for example the spaceman block named in
the newest checkpoint map), and once more with block 0 corrupted.

## 3. Space sharing, quotas and reserves

What the sources say: every volume in a container allocates from the one space
manager, so free space is shared (Ref p.8; Space Manager chapter p.159). Each
volume superblock has `apfs_fs_reserve_block_count` ("reserved for this volume to
allocate"), `apfs_fs_quota_block_count` ("the maximum number of blocks this volume
can allocate") and `apfs_fs_alloc_count` (Ref p.54).

- `SPEC-SILENT:` how a reserve is enforced: whether other volumes see it as
  already used, and how `statfs` free space is computed per volume.
- `SPEC-SILENT:` what a quota of 0 means. UNVERIFIED-memory: it means no limit.
- `SPEC-SILENT:` whether metadata, snapshots and clones count against the quota.

How to confirm: `diskutil apfs addVolume diskN APFS v1 -reserve 200m -quota 400m`,
then check `diskutil apfs list`, `df`, and `statfs` from a small C program, for
every volume. Fill v1 with `mkfile` until it fails and note the errno and the
counts. Read the fields back from the image bytes.

## 4. Clones and snapshots

### Clones

What the sources say: `INODE_WAS_CLONED` and `INODE_WAS_EVER_CLONED`. With
the second flag set, blocks may be shared, so reference counts have to be checked
before anything is freed. That flag was set wrongly before macOS 10.13.3. It can
only be trusted when the inode's OID is above `apfs_cloneinfo_id_epoch` and
`apfs_cloneinfo_xid` equals the latest `apfs_modified_by` entry (Ref p.91). Shared
extents are counted by physical-extent records (`j_phys_ext_val_t`, refcount; see
on-disk-format.md).

- `SPEC-SILENT:` the exact userland semantics: which metadata `clonefile(2)`
  copies, how xattrs and ACLs are handled, and whether a clone of a compressed file
  stays compressed. The man page and libc's `clonefile` stub
  (`Libraries/Libc` / `Kernel/xnu/bsd/sys/clonefile.h`) define the interface, but
  not APFS internals.
- `SPEC-SILENT:` whether a partial overwrite of a shared extent splits it at block
  granularity.

How to confirm: on a macOS-made image, `cp -c a b` (which calls clonefile). Then
dump the extent records of both inodes and the physical-extent refcount. Overwrite
one 4 KiB block of b and dump again to see the split. Delete a and check the
refcount. Run `fsck_apfs -n` at each step.

### Snapshots

What the sources say: each snapshot has metadata records (`j_snap_metadata_*`,
`snap_xid`, Ref p.117–120) and an object-map snapshot entry (`omap_snapshot_t`,
Ref p.47). Omap lookups for a snapshot use the newest mapping whose xid is at or
below the snapshot xid (Ref p.44, worked example with xid 2290 / 2202).

- `SPEC-SILENT:` the reclaim order when a snapshot is deleted. The reaper
  (Ref p.164) runs it in the background, but the order and the progress semantics
  are not described.
- `SPEC-SILENT:` Time Machine local snapshot naming and retention.
  UNVERIFIED-memory: they are named `com.apple.TimeMachine.<date>.local` and thinned
  automatically. These are `tmutil` policy, not file-system format.
- Interface: `fs_snapshot_create/delete/list/rename/mount/revert` in
  `Kernel/xnu/bsd/sys/snapshot.h`. Our kext implements the VFS side (see
  xnu-integration.md).

How to confirm: `tmutil localsnapshot`, `tmutil listlocalsnapshots /`,
`diskutil apfs listSnapshots diskNsM`, then `mount_apfs -s <name> /dev/diskNsM
/mnt`. Byte-diff the image before and after `diskutil apfs deleteSnapshot`, and
keep diffing over time to watch the reaper work.

## 5. Case sensitivity and Unicode normalization

What the sources say: directory-record keys are hashed only on volumes with the
normalization-insensitive or case-insensitive flags (Ref p.79 and the
incompatible-features list around p.69). The hash, from Ref p.79,
`j_drec_hashed_key_t`:

1. UTF-8 name, null-terminated.
2. Normalize to NFD (canonical decomposition).
3. Convert to null-terminated UTF-32.
4. CRC-32C, then complement the result.
5. Keep the low 22 bits. They are stored above a 10-bit length that counts the
   terminating NUL.

Observed on macOS 26.3 (probes.md L):

- On case-insensitive volumes the order is **NFD, then full case fold, then NFD**
  again. Folding before the first NFD gives wrong hashes for names with U+0345 next to
  other combining marks.
- The tables are those of **Unicode 16.0**. A new name with a character unassigned in
  16.0, a noncharacter, or a character in the private-use planes 15 and 16 gives EILSEQ;
  looking one up gives ENOENT. Names are limited to 255 UTF-16 units of the name as
  given, not of its decomposed form.
- The name is stored as the user supplied it. Normalization is used only for
  hashing and comparison. UNVERIFIED-memory: this is the reason APFS is
  "normalization-preserving".
- Our implementation keeps Unicode 17.0 tables for decomposition and folding and a
  Unicode 16.0 assignment table for creation (ADR-210). Hashes agreed with macOS 26.3
  on every name it accepts.

How to confirm: on case-insensitive and case-sensitive images made by macOS, create
files with NFC/NFD pairs (for example "é" as U+00E9 and as U+0065 U+0301), mixed
case, Hangul, emoji and newly assigned code points. Dump the drec keys and compare
the hashes with our function. Then make files with our tool and run `fsck_apfs -n`
on macOS, which checks the hashes.

## 6. Compression (decmpfs)

What the sources say (APSL xnu):

- A compressed file has the flag `UF_COMPRESSED` (0x20, `bsd/sys/stat.h:481`)
  and the xattr `com.apple.decmpfs` (`bsd/sys/decmpfs.h:79`). The header is
  little-endian: magic `cmpf` (0x636d7066), a 32-bit type, and a 64-bit
  uncompressed size, followed by inline bytes (`decmpfs.h:114-124`).
- The xattr can be at most 3802 bytes (`MAX_DECMPFS_XATTR_SIZE`,
  `decmpfs.h:71`; checked at `decmpfs.c:561`).
- Type 1 means the data is stored uncompressed inside the xattr. The other types are
  "defined in AppleFSCompression project" (`decmpfs.h:162-168`), and that project
  is not open source. Types 0x80000001 and 0x80000002 are dataless files and
  dataless packages (`decmpfs.h:102-105`).
- When a file is compressed, decmpfs hides `com.apple.ResourceFork` from
  listxattr / getxattr (`decmpfs.c:1067`). Large compressed payloads are kept there.
- `UF_COMPRESSED` may only be changed through `FSIOC_CAS_BSDFLAGS`
  (`decmpfs.c:2001`). Setting it on a file without a valid header is refused
  (`decmpfs.c:950-1000`).
- The APFS-side extra: `INODE_HAS_UNCOMPRESSED_SIZE` and the inode
  `uncompressed_size` field (Ref p.77, p.92).

The work splits into two parts. The file system stores the xattr, the resource fork
and the flag. Decompression happens in xnu's decmpfs, through decompressors
registered with `register_decmpfs_decompressor` (`decmpfs.h:278`). GRAPHYX will
need its own decompressor kext for zlib, LZVN and LZFSE.

- UNVERIFIED-memory: the types are 3/4 zlib (xattr/rsrc), 7/8 LZVN, 11/12 LZFSE,
  9/10 plain chunks. Forensic sources should confirm these, together with the
  resource-fork chunk-table layout. That layout is not in any APSL header I read.
- `SPEC-SILENT:` whether APFS on 26.5 also has native compression that does not go
  through decmpfs. I found none in the Ref.

How to confirm: `ditto --hfsCompression src dst` (or `afscexpand`, reverse) on a
macOS image. Then `ls -lO` shows `compressed`, `xattr -l` shows nothing (the xattrs
are hidden), and dumping the xattr records in the image gives the types and the
resource-fork layout. Repeat with small and large files to see both the inline
and the fork storage.

## 7. Extended attributes and resource forks

What the sources say: xattr records hold data either inline
(`XATTR_DATA_EMBEDDED`) or in a separate data stream (`XATTR_DATA_STREAM`). Inline
data must be smaller than `XATTR_MAX_EMBEDDED_SIZE` = 3804 (Ref p.82–83, p.95, p.97).
xnu caps names at 127 bytes (`XATTR_MAXNAMELEN`, `bsd/sys/xattr.h:54`). The resource
fork is the xattr `com.apple.ResourceFork` (`xattr.h:59`).

- `SPEC-SILENT:` whether Apple ever stores a small value as a stream, or whether
  the choice depends on size alone. Find out by testing values of 3803, 3804 and
  3805 bytes.
- `SPEC-SILENT:` the maximum xattr size on APFS.
- `AMBIGUOUS:` the Ref says "smaller than" 3804. Whether a value of exactly 3804
  bytes may be embedded needs testing.

How to confirm: `xattr -w` with values of sizes 3803 to 3805 and 1 MiB, then dump
the records' flags. Read `..namedfork/rsrc` and compare it with the stream contents.

## 8. Hard links

What the sources say (Ref p.115–116, "Siblings"): every hard link has a sibling
ID. Sibling-link records (key: inode OID plus sibling ID; value: parent and name)
list an inode's links. Sibling-map records (key: sibling ID) point back to the
inode. The link with the lowest sibling ID is the primary link, and the inode's
`parent_id` and `name` copy it (Ref p.74, `j_inode_val_t`). The link count is
`nlink` in the inode.

- `SPEC-SILENT:` when the primary link is deleted, does the next-lowest sibling
  become primary at once, with `parent_id` and name rewritten in the same
  transaction?
- `SPEC-SILENT:` whether a file with only one link has sibling records at all.
  UNVERIFIED-memory: it does not; they are created at the second link.
- `SPEC-SILENT:` how sibling IDs are allocated. UNVERIFIED-memory: from
  `apfs_next_obj_id`.

How to confirm: `ln a b; ln a c`, then dump the inode, sibling and map records.
`rm a`, dump again, and run `fsck_apfs -n`.

## 9. Sparse files

What the sources say: `INODE_IS_SPARSE` (0x200) means the inode carries an
`INO_EXT_TYPE_SPARSE_BYTES` extended field with the number of sparse bytes
(Ref p.91, p.110). File extents have `phys_block_num` (Ref p.104).

- `SPEC-SILENT:` how a hole is represented. The Ref does not say that a
  `phys_block_num` of 0 means a hole, or whether holes are simply ranges with no
  extent record. UNVERIFIED-memory: both forms have been reported. Test before we
  choose either.
- `SPEC-SILENT:` when the sparse-bytes counter is updated (truncate up,
  `F_PUNCHHOLE`, seek past EOF and write).

How to confirm: `mkfile -n 1g f` (sparse), a C program that `lseek`s past EOF and
writes, and `fcntl(F_PUNCHHOLE)`. After each, dump the extent records and the
sparse-bytes field, and check `SEEK_HOLE`/`SEEK_DATA` results.

## Open questions only macOS testing can answer

1. Ordering of the checkpoint writes and flushes, and the fallback depth.
2. The quota and reserve accounting and `statfs` numbers.
3. The case-fold table and Unicode version in the 26.5 hash.
4. How holes are represented, and when the sparse counter changes.
5. The decmpfs type numbers and resource-fork chunk layout (non-APSL project).
6. The 3804-byte inline boundary for xattrs.
7. How the primary link is handed over when the primary is unlinked.

## Sources

| Source | Read | Licence | Coverage |
|---|---|---|---|
| Apple File System Reference, rev. 2020-06-22, https://developer.apple.com/support/downloads/Apple-File-System-Reference.pdf | 2026-12-20 | Apple documentation (read only, not copied) | xid, checkpoints, mount steps, quotas, clone flags, drec hash, xattrs, siblings, sparse flag, snapshots |
| `Kernel/xnu/bsd/sys/decmpfs.h`, `bsd/kern/decmpfs.c` (xnu-12377.121.6) | 2026-12-20 | APSL-2.0 | decmpfs header, xattr name, size cap, type 1/dataless, rsrc hiding, flag rules |
| `Kernel/xnu/bsd/sys/stat.h`, `bsd/sys/xattr.h`, `bsd/sys/snapshot.h`, `bsd/sys/clonefile.h` | 2026-12-20 | APSL-2.0 | UF_COMPRESSED, xattr limits, snapshot/clone syscalls |
| WWDC 2016 701, WWDC 2017 715, Apple support APFS articles, Hansen & Toolan 2017, Plum & Dewald | **not read** for this file | — | Needed to clear the UNVERIFIED-memory items |

## Black-box results that answer questions above

probes.md records what macOS 26.3 (25D125) actually wrote. In short, each one
still to be repeated on 26.5:

- Name hash: no NUL is hashed; case-insensitive volumes fold case fully (ß
  collides with SS, ς and σ with Σ; Turkish İ and ı stay distinct) and then
  apply NFD; names are stored as the caller gave them.
- Inline xattr limit: 3800 bytes inline, 3801 and up in a data stream (the
  Reference says 3804); only one name length was tested.
- Holes: explicit file-extent records with physical block 0.
- Hard links: a single-link file has no sibling records; when the primary is
  unlinked, the surviving link with the lowest sibling id (also the oldest)
  became primary, so which rule applies is still open.
- decmpfs written by `ditto --hfsCompression`: none at 8000 bytes or less;
  type 7 at 20000 bytes; type 8 at 70000 bytes and up, with a resource fork of
  n+1 little-endian u32 offsets followed by 64 KiB chunks.
- Checkpoint fallback: corrupting the newest checkpoint made both fsck and
  mount fall back to the previous one.
