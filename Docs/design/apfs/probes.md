<!-- SPDX-License-Identifier: BSD-2-Clause -->
<!-- Copyright (c) 2026 The GRAPHYX Authors -->

# APFS black-box probes

Every result here was observed on **macOS 26.3 (25D125)**, with `newfs_apfs`
and `apfs_kext` both reporting version 2632.80.1.0.1 (the version strings come
from the volume superblock's `apfs_formatted_by` and `apfs_modified_by` fields).
**Everything must be re-run on macOS 26.5 before we treat it as the parity
target.** Probes were run on 2026-12-20.

## Method

- **Black-box only.** No Apple binary was disassembled, decompiled,
  strings-dumped or traced. I only ran documented commands: `mkfile -n`,
  `hdiutil attach/detach`, `newfs_apfs`, `diskutil apfs addVolume/list/listSnapshots`,
  `cp -c`, `ln`, `xattr -wx`, `ditto --hfsCompression`, `fsck_apfs -n`,
  `ls -lO`, and `fs_snapshot_create(2)`, which has a man page. After each step
  the raw image bytes were read with our own parser.
- **Not in the tree:** the probe parser (`apfsprobe.py`), driver
  (`run-probes.sh`) and `snap.c` named below are kept outside the repository
  for now. The driver calls `python3` and `cc`, which `Tools/ci/check-host-tools.sh`
  refuses in a tracked shell script, and whether probe tooling gets an
  exemption or lives elsewhere is the owner's decision.
- **Parser:** `probes/apfsprobe.py`, written from the Apple File System
  Reference (rev. 2020-06-22, downloaded from developer.apple.com on
  2026-12-20). It verifies the Fletcher-64 checksum of every object it reads.
  It walks the checkpoint descriptor area, the container omap, each volume
  superblock, each volume omap, the fs tree (virtual), the extent-ref tree and
  the snapshot-metadata tree (both physical). It decodes the record types and
  recomputes each directory-record hash. It has a self-test for CRC-32C and
  Fletcher-64. With `--root-out DIR` it analyses every `*.img` in DIR. With
  `--corrupt VARIANT IMG` it flips one byte, for the corruption probes.
- **Driver:** `probes/run-probes.sh`, a zsh script. Each image is a sparse raw
  file made with `mkfile -n`, attached with
  `-imagekey diskimage-class=CRawDiskImage`, and formatted with `newfs_apfs`
  (add `-e` for case-sensitive). Before `newfs_apfs`, before any mount, and
  before any `diskutil` call, the script checks the dev node against
  `hdiutil info`: the node must belong to the image path the script just
  attached. An EXIT trap force-detaches anything still attached. Point-in-time
  copies of an image use `cp -c` (clones). JSON dumps are written next to each
  image.
- **Re-run on 26.5:** `zsh Docs/design/apfs/probes/run-probes.sh /abs/outdir`
  for the user-level probes. For the root probe:
  `sudo zsh Docs/design/apfs/probes/run-probes.sh --root /abs/outdir`.
- **Confidence scale:** *high* = observed directly in bytes and consistent
  across repeated runs and both volume types. *medium* = observed once, or
  partly inferred. *low* = inferred.

The note "spec §X" refers to sections of the Apple File System Reference.

## 1. Container geometry chosen by newfs_apfs (64 MiB / 1 GiB / 10 GiB)

| image | block size | block count | xp_desc_blocks | xp_data_blocks | desc base / data base | max_file_systems |
|---|---|---|---|---|---|---|
| 64 MiB | 4096 | 16384 | 8 | 160 | 1 / 9 | 1 |
| 256 MiB | 4096 | 65536 | 8 | 332 | 1 / 9 | 1 |
| 1 GiB | 4096 | 262144 | 16 | 992 | 1 / 17 | 2 |
| 10 GiB | 4096 | 2621440 | 76 | 7184 | 1 / 77 | 20 |

`hdiutil create -fs APFS -layout NONE` (run 1) produced the same numbers as
`newfs_apfs` on a raw attached device, and the volume reports
`formatted_by = newfs_apfs`.

- The block size is always 4096 (`newfs_apfs -b` overrides it, untested).
- The checkpoint areas are contiguous (the high bit of `xp_*_blocks` is clear).
  The descriptor area starts at block 1. The data area starts straight after
  it.
- The 1 GiB and 10 GiB rows fit the rule "one volume per 512 MiB", rounded up.
  The 64 MiB row fits it with a minimum of 1. This is an inference from three
  points; it is not documented (SPEC-SILENT: the spec gives no formula for
  `nx_max_file_systems`). Confidence: high for the values, low for the rule.
  The 1 GiB image refused a third volume with error -69493 ("You can't add any
  more APFS Volumes").
- `spaceman_oid` = 1024 and `reaper_oid` = 1025. These are ephemeral objects
  listed in the checkpoint map. The volume superblock virtual oid is 1026, and
  the fs-tree root virtual oid is 1028.
- After format, the container has `features` = 0, `ro_compat` = 0,
  `incompat` = 0x2 (`NX_INCOMPAT_VERSION2`), `nx_efi_jumpstart` = 0 and an
  empty keylocker range. Confidence: high.

## 2. Checkpoints and how xid advances

What a fresh format leaves (all sizes): `next_xid` = 3. There are two
checkpoints, xid 1 and xid 2. Each checkpoint is exactly two descriptor
blocks: a `checkpoint_map_phys` (type 0xC, flags `0x4000` = physical) followed
by an `nx_superblock` (type 1, flags `0x8000` = ephemeral).

- The xid 1 map lists the spaceman (type 5) and the reaper (type 0x11).
- The xid 2 map adds two type 2 (btree) objects with subtype 9
  (`OBJECT_TYPE_SPACEMAN_FREE_QUEUE`). The superblock then shows
  `xp_data_len` = 4.
- `cpm_flags` = 1 (`CHECKPOINT_MAP_LAST`).

| action (64 MiB image) | next_xid before → after | xids consumed |
|---|---|---|
| attach (mount), detach, no writes | 3 → 5 | 2 |
| mount, write one file, `sync`, detach | 6 → 10 → 14 (3 cycles) | 4 per cycle |
| copy taken while mounted, after `sync` | 5 → 6 | 1 |

The descriptor ring is 8 blocks on the 64 MiB image, which holds four
two-block checkpoints. The ring wraps: after three write cycles the
superblocks sit at descriptor indices 1/3/5/7 with xids 13/10/11/12. All four
superblocks still have valid checksums, so the **previous three checkpoints
stay intact** (the spec allows this; see spec "Mounting" and
`nx_xp_desc_*`). The data area index also advances by 4 blocks per
checkpoint. Confidence: high (repeated across ci, cs and xid images).
SPEC-SILENT: how many xids a mount or unmount uses. 2 per mount/unmount pair is
observed behaviour only.

## 3. B-tree node sizes and fanout

- **Container and volume omap:** at the sizes tested, each is a single root
  and leaf node. Node flags = 7 (ROOT | LEAF | FIXED_KV_SIZE).
  `btree_info`: node size 4096, key size 16, value size 16, and
  `bt_flags` = 0x12 (SEQUENTIAL_INSERT | PHYSICAL). The table of contents
  holds 448 bytes, which is 112 four-byte `kvoff_t` slots, preallocated.
  Arithmetic gives at most 111 fixed 32-byte entries in a leaf with 40 bytes
  of `btree_info`. I did not observe a multi-level omap (needs more than about
  110 virtual objects, so more volumes or snapshots). Still open.
- **Fs tree:** with about 150 records (ci volume) the tree became a level-1
  root over 4 leaves, 5 nodes in all. The root has flags 1 (ROOT, variable
  size). `bt_flags` = 0x42 (SEQUENTIAL_INSERT | KV_NONALIGNED). Node subtype
  is 14 (`OBJECT_TYPE_FSTREE`). The first leaf held 60 records.
  **`BTREE_HASHED` (0x80) is NOT set**, even though the directory-record keys
  are hashed. Confidence: high.
- The extent-ref and snapshot-metadata trees are physical, with type
  0x40000002 (physical btree), as the spec says.

## 4. Feature flags: case-insensitive vs case-sensitive

| | features | incompat | ro_compat | fs_flags |
|---|---|---|---|---|
| default (`newfs_apfs`, `-fs APFS`) | 0x2 HARDLINK_MAP_RECORDS | **0x1 CASE_INSENSITIVE** | 0 | 0x1 UNENCRYPTED |
| `newfs_apfs -e` / `Case-sensitive APFS` | 0x2 | **0x8 NORMALIZATION_INSENSITIVE** | 0 | 0x1 |
| volume added with `-role S` | 0x12 (+ VOLGRP_SYSTEM_INO_SPACE) in run 1 | 0x1 | 0 | 0x1 |

A case-sensitive volume is still normalization-insensitive. Confidence: high.

## 5. Directory-record name hash

I recomputed the stored 22-bit hash for every directory record. Every one
matched, on both volume types, in three separate images (0 mismatches in
about 40 names). The names included Ä in NFC and in NFD, ä, ß, SS, Σ, σ, ς,
İ, i, I, ı, é in NFC and NFD, and mixed-case ASCII.

**Observed algorithm:**
`hash = ~CRC32C(UTF-32LE(NFD(fold(name))))` with the standard initial value
0xFFFFFFFF, keeping the low 22 bits (stored as `name_len_and_hash >> 10`).

- **The terminating NUL is NOT hashed.** Spec §j_drec_hashed_key_t step 3
  says "null-terminated UTF-32 string", and hashing with the NUL never
  matched. AMBIGUOUS/contradicted: our implementation must leave the NUL out.
  Confidence: high.
- **Case-insensitive volumes:** `fold` is full Unicode case folding,
  equivalent to Python's `str.casefold()`, then NFD again. The hashes match
  that, and the collisions agree:
  - Readme/README collide.
  - Ä, ä and A+U+0308 collide.
  - ß collides with SS, which is full folding, not simple folding.
  - Σ, σ and ς collide.
  - I collides with i.
  - İ (U+0130) and ı (U+0131) stay distinct from i/I.

  So there is no Turkish special-casing. İ folds to i+U+0307.
- **Case-sensitive (normalization-insensitive) volumes:** no folding, NFD
  only. Ä and A+U+0308 collide. Ä and ä, Σ, σ and ς, and ß and SS are all
  distinct.
- **Stored form:** names are stored byte-for-byte as the caller gave them.
  NFC Ä is stored as `c3 84`. NFD é is stored as `65 cc 81`. There is no
  normalization on store. Confidence: high.
- SPEC-SILENT: which Unicode version the folding and NFD tables use. I tested
  only characters that have been stable for a long time.

## 6. Inline vs dstream xattrs

| value size (bytes) | storage | `xattr_val.flags` |
|---|---|---|
| 16 … 3800 | embedded | 0x2 (DATA_EMBEDDED) |
| 3801, 3802, 3803, 3804, 3805, 4096, 65536 | data stream | **0x11** |

The cutoff seen is: embedded when the value is ≤ 3800 bytes, for a 10-character
name (`user.sNNNN`).

- Spec `XATTR_MAX_EMBEDDED_SIZE` is 3804, so 3801–3804 behave differently
  from what the constant implies. AMBIGUOUS: the real limit may count the key
  (name) or record overhead; I did not vary the name length.
- Flag 0x10 is set alongside XATTR_DATA_STREAM. The spec defines only
  0x1/0x2/0x4/0x8 (§xattr_flags). SPEC-SILENT for 0x10.
- A dstream xattr gets its own `DSTREAM_ID` record (refcnt 1), `FILE_EXT`
  records keyed by `xattr_obj_id`, and a `PHYS_EXT` owned by that id.
  `alloced_size` is rounded up to whole blocks.

Confidence: high for the observed cutoff, medium for its cause.

Side observations:

- Every file created through the shell got a 11-byte `com.apple.provenance`
  xattr (embedded).
- The root directory has `purgeable-drecs-fixed` (4 bytes, value 2).
- The private-dir inode has `com.apple.system.Security` (68 bytes).
- Symlinks store their target in `com.apple.fs.symlink` (embedded).

## 7. decmpfs written by `ditto --hfsCompression`

These are content files of repeated single bytes, plus a random-content
file.

| source size | result (`ls -lO`) | decmpfs xattr | data |
|---|---|---|---|
| 100, 1000, 3000, 4000, 5000, 8000 | **not compressed** | none | normal extents |
| 20000 | compressed | `fpmc`, **type 7**, size 20000. The 178-byte `com.apple.decmpfs` value is itself stored as a **dstream** xattr | compressed payload follows the 16-byte header. An empty (0-byte, dstream) `com.apple.ResourceFork` is also left |
| 70000 / 200000 / 3000000 | compressed | `fpmc`, **type 8**, 16 bytes embedded | `com.apple.ResourceFork` dstream (558 / 1554 / 22988 bytes) |
| 300000 random | not compressed | none | an empty `com.apple.ResourceFork` dstream is left behind |

- **decmpfs header:** magic `fpmc` (bytes `66 70 6d 63`), u32 LE type, u64 LE
  uncompressed size. That matches `decmpfs_disk_header` in
  `Kernel/xnu/bsd/sys/decmpfs.h`. That header names only `CMP_Type1`
  explicitly. The meaning of types 7 and 8 (LZVN in the xattr, and LZVN in
  the resource fork) is UNVERIFIED-memory, not stated in any source read.
- **Type 8 resource-fork layout:** no classic resource-fork header. The fork
  is a table of n+1 little-endian u32 offsets, where n = ceil(size / 65536)
  chunks. The first entry equals the table length (4·(n+1)) and the last
  equals the fork length. Compressed chunks follow. Each chunk starts with the
  same bytes as the type-7 payload, so the same codec is used.
- The inode of a type-8 file has internal_flags 0x44000 (HAS_RSRC_FORK |
  HAS_UNCOMPRESSED_SIZE), `bsd_flags` 0x20 (UF_COMPRESSED), and
  `uncompressed_size` set. It has no `INO_EXT_TYPE_DSTREAM` xfield.

Confidence: high for the bytes. Low for why files of 8000 bytes or less are
skipped (probably a "would not save a block" heuristic in ditto, which is
SPEC-SILENT). Not checked: zlib (types 3 and 4) and LZFSE (11 and 12), which
ditto did not choose.

## 8. Clones (`cp -c`)

A whole-file clone does **not** copy any extent records. The clone's inode
has its own oid but `private_id` = the source's oid. Both inodes therefore
point at the same dstream. That dstream's `DSTREAM_ID` refcnt becomes 2. The
single `PHYS_EXT` (256 blocks) keeps refcnt 1. Both inodes get internal_flags
0x8410 (NO_RSRC_FORK | WAS_EVER_CLONED | WAS_CLONED). Confidence: high.
Still open: clone, then modify (which should split into per-inode extents
and raise the `PHYS_EXT` refcount), and partial-range clones.

## 9. Hard links

- A file with one link (`solo`) has **no** sibling records.
- At 3 links: the inode (nlink 3, `INO_EXT_TYPE_NAME` = "h1") has a
  `SIB_LINK` record for **every** link, including the first, with sibling ids
  allocated sequentially (40, 41, 42). There is one `SIB_MAP` per sibling id
  pointing back to the inode. Each directory record carries
  `DREC_EXT_TYPE_SIBLING_ID`.
- After unlinking the primary name p1 of a 3-link file: its `SIB_LINK` and
  `SIB_MAP` are removed, nlink drops to 2, and the inode's name xfield
  becomes **"p2"**. p2 is the surviving link with the lowest sibling id, and
  also the oldest. I cannot tell those two rules apart from this test. The
  inode keeps its oid; no inode is moved.

Confidence: high for the records, medium for the rule that picks the new
primary.

## 10. Sparse files

`mkfile -n 8m` followed by a 4-byte write at offset 4 MiB gives:

- **Holes are explicit `FILE_EXT` records with `phys_block_num` = 0**, for
  example [0, 4 MiB) and [4 MiB+16 KiB, 8 MiB−16 KiB).
- Data extents are 16 KiB (4 blocks), both around the 4-byte write and at
  the tail, so the kernel allocated whole 16 KiB units.
- The inode has `INODE_IS_SPARSE` (0x200) and `INO_EXT_TYPE_SPARSE_BYTES`
  (type 13) = 0x7f8000, which is the hole byte count.

Confidence: high.

## 11. Volume roles (`diskutil apfs addVolume -role X`)

This works **without root** on our own attached image. `diskutil` names the
container device (the synthesized disk), not the physical store. Added
volumes record `formatted_by = storagekitd (2632.80.1.0.1)`.

| `-role` | `apfs_role` | spec name |
|---|---|---|
| S | 0x0001 | SYSTEM |
| D | 0x0040 | DATA (1<<6) |
| B | 0x0010 | PREBOOT |
| R | 0x0004 | RECOVERY |
| V | 0x0008 | VM |
| T | 0x0180 | 6<<6 (BACKUP) |
| E | 0x00c0 | 3<<6 (UPDATE) |

The S volume got feature 0x10 (VOLGRP_SYSTEM_INO_SPACE) in run 1.
Confidence: high. Still open: the remaining role letters, and volume-group
ids (`-groupWith`).

## 12. fsck_apfs -n and checkpoint fallback

`fsck_apfs -n /dev/rdiskN` works on our own attached image **without root**.

| image | fsck exit | key output | mount (read-only) |
|---|---|---|---|
| clean | 0 | "appears to be OK" for both volume and container | ok |
| latest checkpoint nx_superblock, one byte flipped | **0** | `error: object (oid 0x1): o_cksum (...) is invalid for object`, `warning: checkpoint 7 fsck_obj_phys failed`, then checks "the checkpoint with transaction ID 3" | **ok: falls back to the previous checkpoint** (xid 3) and the file is visible |
| container omap leaf, one byte flipped (in the newest checkpoint's omap) | **0** | `warning: (oid 0xd6) om: bt: invalid o_cksum`, `Fix object ... checksum? NO`, `checkpoint 7 (xid 4) failed consistency check`, falls back to xid 3 | ok |
| volume fs-root leaf, one byte flipped | **8** | `warning: (oid 0x404) apfs_root: bt: invalid o_cksum`, `fsroot tree is invalid`, "found to be corrupt and cannot be repaired", "could not be verified completely" | the mount succeeds but the root directory lists empty |

In the fallback rows the "last modified by" string is blank: the xid 3
volume superblock predates the kext's first write. Both fsck and the kext
fall back to an older checkpoint whose objects verify; they do not stop at
the newest bad one. Confidence: high (single run each, deterministic).

## 13. Snapshots (needs root)

As a normal user, `fs_snapshot_create(2)` on our own image returned
`EPERM`. `tmutil localsnapshot` takes no target and would snapshot the host's
own volumes, so it is **deliberately not used**. `diskutil apfs` on 26.3 has
no snapshot-create verb; it has only `listSnapshots` and `deleteSnapshot`.
The `--root` mode of `run-probes.sh` builds `probes/snap.c` and calls
`fs_snapshot_create` twice on a 1 GiB image of its own. It then dumps the
image, and the parser decodes the snapshot-metadata tree records (types 1
and 11) and the omap snapshot fields. **Pending: needs root, for the owner to
run.** It may still fail without the snapshot entitlement; that result is
useful too.

## Not done / remaining

- Run the `--root` snapshot probe, then decode `snap_meta` / `omap_snapshot`
  and check how `revert_to_xid` behaves.
- Multi-level omap fanout; clone-then-modify refcounts; xattr cutoff vs name
  length; decmpfs zlib/LZFSE; more role letters and volume groups.
- Mount after a deliberately inconsistent but checksum-valid change.
- Encryption: `newfs_apfs -E`, the keybag location and tags, and testing the
  unwrap (AES key wrap vs XTS). Not attempted (lowest priority, out of time).
- Everything above on **macOS 26.5**.

## Sources

- Apple File System Reference, rev. 2020-06-22,
  https://developer.apple.com/support/downloads/Apple-File-System-Reference.pdf,
  read 2026-12-20. Apple documentation. Covers the struct layouts the parser
  uses, flag values, and the hash steps (§j_drec_hashed_key_t),
  `XATTR_MAX_EMBEDDED_SIZE`, and role and feature constants.
- `Kernel/xnu/bsd/sys/decmpfs.h` (xnu-12377.121.6, APSL), read 2026-12-20.
  Covers the decmpfs header magic and `CMP_Type1`.
- Man pages on macOS 26.3: `newfs_apfs(8)`, `fs_snapshot_create(2)`, `diskutil`
  and `tmutil` usage text, read 2026-12-20.
- Black-box observations: `run-probes.sh` and `apfsprobe.py` output on macOS
  26.3 (25D125), 2026-12-20.
## Root probe results (2026-12-20, macOS 26.3 25D125, run by the owner with sudo)

- `fs_snapshot_create(2)` on a volume in our own 1 GiB image returned `EPERM`
  for both calls even as root; `diskutil apfs listSnapshots` then reported no
  snapshots. Root is not enough, so the call is most likely gated by an
  entitlement held by Apple-signed callers (not established here). Snapshot
  records for the test corpus therefore have to come from Apple's own tools
  (`tmutil` on a volume set aside for it) or from the owner's macOS 26.5
  machine. Snapshot on-disk metadata is still unobserved.
- Every file our process wrote carried an embedded 11-byte
  `com.apple.provenance` xattr added by macOS. Read-parity manifests must
  allow for it.
- The first mount created `.fseventsd` (mode 0700) with an embedded
  `com.apple.system.Security` xattr and the `fseventsd-uuid` file.
- Checkpoint rotation matched the user-level probes: each transaction wrote
  one checkpoint-map block and one superblock (2 descriptor blocks) and
  advanced the xid by one; the 1 GiB container kept `max_fs` 2.
- Every object read back had a valid Fletcher-64 checksum, and every stored
  directory-record hash matched our no-NUL rule.

---

# Study of 2026-12-28 (macOS 26.3, not yet 26.5)

**Every result below is from macOS 26.3 (25D125, arm64), not from the 26.5
target.** `newfs_apfs`, `fsck_apfs` and `apfs_kext` have no version option; the
version they write into a volume, and that `fsck_apfs` prints back, is
2632.80.1.0.1. Repeat everything on 26.5 before treating it as the parity target.

## Method of this study

- **Same clean-room rules as above.** Documented commands and system calls only,
  and our own parser for the bytes. Nothing was disassembled, traced or dumped.
- **Images.** Each one is a sparse raw file that the harness created itself:

      truncate the file to its size, then
      hdiutil attach -imagekey diskimage-class=CRawDiskImage -nomount <image>
      newfs_apfs [options] -v <name> /dev/diskN
      hdiutil detach /dev/diskN
      hdiutil attach -imagekey diskimage-class=CRawDiskImage -owners on -mountrandom <dir> <image>

  Before each `newfs_apfs`, `fsck_apfs`, `diskutil` or mount command the harness
  looked the device up in `hdiutil info -plist` and stopped unless it belonged to
  an image in the study folder.
- **Before and after.** `cp -c <image> <copy>` takes a point-in-time copy, also
  while the volume is mounted: the copy holds what the driver has written so far.
  The copies are then compared block by block.
- **Every transaction.** Where a table lists consecutive transactions, a thread
  read the checkpoint ring of the live image every 4 ms and kept each new
  checkpoint's space manager before the ring overwrote it.
- **Block accounting.** For a copy, the parser walks everything the newest
  checkpoint reaches and compares it with the allocation bitmap and the free
  queues. "Accounted" below means that each allocated block had exactly one
  explanation, and that no explained block was free.
- **Confidence:** *high* = read directly from the bytes and the same in every
  run; *medium* = seen in one run, or partly inferred; *low* = inferred.
- "xid" is a transaction id; "queue" is a space-manager free queue. Block counts
  are 4096-byte blocks.

## A. Repeat of sections 1 to 13

Command: the original `run-probes.sh` and parser, unchanged, into an empty folder.
Repeated: one full run, on top of the run of 2026-12-20. Confidence: high.

**No differences in the measured results, but two of the older explanations were
wrong** and are corrected in D.2 (section 12, empty root directory) and H.2 (section 6,
`DSTREAM_ID` record). Checked one by one:

| Section | Compared | Result |
|---|---|---|
| 1 | geometry at 64 MiB, 256 MiB, 1 GiB, 10 GiB; object ids; feature words | same |
| 2 | next xid 3 after format, 5 after mount and unmount, 6 / 10 / 14 over write cycles; ring positions | same |
| 3 | node flags, table of contents size, tree flags; FS tree of 5 nodes, 4 of them leaves | same |
| 4 | feature words of case-insensitive and case-sensitive volumes | same |
| 5 | 287 stored name hashes recomputed; the same names collide | same, 0 mismatches |
| 6 | 3800 bytes inline and 3801 in a stream, for a 10-character name | same |
| 7 | which sizes `ditto` compresses, types 7 and 8, fork sizes 558 / 1554 / 22988 | same |
| 8, 9, 10 | clone, hard-link and sparse records | same |
| 11 | role values for S D B R V T E; the S volume has feature 0x10 | same |
| 12 | fsck exit codes and messages; fallback; empty root directory for a damaged FS root | same |
| 13 | not repeated here: it needs root (see G) | - |

## B. Space manager

### B.1 Bitmaps, and what "allocated" covers

Commands: format, mount, write files with `write(2)` and `sync`, unmount.
Repeated: 20 images from 16 MiB to 2 GiB were accounted in full. Confidence: high.

- In a chunk's bitmap, block *n* of the chunk is bit *n* mod 8 (least significant
  first) of byte *n* / 8. **1 = allocated, 0 = free.**
- The allocated blocks are exactly the union of four sets, with no block left over
  and no overlap:
  1. block 0, both checkpoint areas, the pool's bitmap ring and the whole internal pool;
  2. everything the newest checkpoint reaches (object maps, volume superblocks,
     trees, file data);
  3. everything in the main free queue;
  4. nothing else.
- So **a block in the main free queue is still allocated in the bitmap.** The bit
  is cleared when the entry leaves the queue.
- `ci_free_count` and `sm_free_count` count zero bits. `f_bavail` of `statfs`
  equals `sm_free_count` plus the main queue's `sfq_count`, to within 2 blocks.
- `ci_bitmap_addr` = 0 means the chunk has never been used and is all free. Once a
  chunk has a bitmap it kept it, also after all its blocks were freed again.
- `ci_xid` is the last transaction that changed the chunk; an untouched chunk keeps
  its CIB entry unchanged.
- `apfs_fs_alloc_count` counts the volume's blocks without the volume superblock and
  without the container's object map. On a fresh volume it is 5 (volume omap, its
  tree, FS root, extent-reference tree, snapshot tree) while
  `apfs_total_blocks_alloced` and `_freed` are both 0. The difference between
  alloc count and (alloced − freed) stayed 5 in every copy.

### B.2 The internal pool

Commands: 25 rewrites of one 40 KiB file, `fsync` and `sync` after each, a copy
after each. Repeated: 25 consecutive transactions. Confidence: high.

- The pool holds **only** the CIBs, the CABs and the chunk bitmaps. Pool blocks in
  use = those referenced + those in the pool's own free queue, in every copy.
- Pool size: `sm_ip_block_count` = 3 × (chunks + CIBs + CABs) at every size tried.
- A transaction that allocates or frees anything writes a new CIB and a new bitmap
  for each chunk it touched, into free pool blocks, taken in ascending order with
  wrap-around. The old ones enter the pool queue with the current xid.
- **The pool queue releases oldest-first only when a transaction needs pool blocks,
  and never before F + 2.** Both measurements, with their container sizes:
  - Probe B.2 above (256 MiB: 2 chunks, 1 CIB, 9-block pool) saw the queue hold
    xids T − 2, T − 1 and T at transaction T. B.2 did not write its image size
    down; three queued groups of two blocks plus two live blocks and one free
    block fit only a 9-block pool, which is the 2-chunk geometry (129–256 MiB;
    256 MiB is the size named elsewhere in this study).
  - Decoding every checkpoint of every `Tests/fixtures/apfs/*.raw.gz`:
    - the 11 images with a 6-block pool (1 chunk, 1 CIB; 32–64 MiB) hold only
      xids T − 1 and T: two live blocks and two queued groups of two, because a
      third group does not fit;
    - `roles.raw.gz` (576 MiB: 5 chunks, 1 CIB, 18-block pool), checkpoint 6,
      holds xids 2 to 6 (T − 4 to T) because 6 pool blocks are still free.

  Free pool blocks are used first; the queue grows while the allocator finds
  enough free blocks and the oldest group is released only when it does not,
  provided that group's xid F satisfies F + 2 <= the current xid. The queue
  length therefore follows the pool size: three groups for the 9-block pool, two
  for the 6-block pool, up to (18 − 2) / 2 = 8 for `roles.raw.gz`. The four newest
  checkpoints fit the smallest descriptor ring.
- Our own writer follows this rule (ADR-211) and fails stop on a failed barrier
  or write (ADR-212): the first barrier precedes the superblock, so a failure
  there leaves the old checkpoint on disk; a failure at the second barrier or
  any write poisons the writer and refuses further transactions. Every crash
  cut and every injected failure in `Tests/host/apfs_core/txn_checkpoint.c`
  reopens at exactly one committed state.
- The pool's own bitmap is not in the pool. It has a ring of `sm_ip_bm_block_count` =
  16 × `sm_ip_bm_size_in_blocks` blocks at `sm_ip_bm_base`. Each transaction writes
  it to the next free slot.
- Fields inside the space manager that the reference leaves open:

| Field | Meaning observed |
|---|---|
| `sm_ip_bm_xid_offset` | byte offset of an array of u64, one per pool-bitmap block: the xid that wrote it |
| `sm_ip_bitmap_offset` | byte offset of an array of u16: the ring slot that holds each pool-bitmap block now |
| `sm_ip_bm_free_next_offset` | byte offset of an array of u16, one per ring slot: the next free slot. 0xffff marks a slot that is in use, and the end of the list |
| `sm_ip_bm_free_head` / `_tail` | first and last free slot. A new bitmap takes the head; the slot released by this transaction is added at the tail |
| `sm_dev[i].sm_addr_offset` | byte offset of the array of CIB addresses, or of CAB addresses when there are CABs |

  The arrays start at 2520 (`sm_struct_size`) in that order, each padded to 8
  bytes, and the address array follows. With *s* pool-bitmap blocks:
  2520, 2520 + 8*s*, then + align8(2*s*), then + align8(32*s*). This gives the
  observed 2568, 2608, 2648 and 2776 for *s* = 1, 2, 3 and 6.

### B.3 When the main queue gives blocks back

Commands: random 4 KiB rewrites with `sync` on 64 MiB, 256 MiB and 1 GiB; one-file
deletes of 30, 31, 33, 60 MiB (1 GiB container) and 120, 132 MiB (4 GiB). Every
transaction captured: 26, 111 and 127 in a row. Repeated: 260 transactions of the
steady case, 25 early releases. Confidence: high for the numbers.

Freed blocks enter the queue under the xid that freed them, merged into runs. Two
rules explain every release seen:

1. **By age.** Transaction T releases everything freed in T − 33 or earlier. 229
   queue states in a row held exactly 33 xids, T−32 to T.
2. **By amount.** If the queue holds more than 1/32 of the container's blocks when a
   transaction starts, that transaction releases whole xids, oldest first, until at
   most 1/64 of the container is left.

| Container | 1/32 | Largest queue that did not trigger | Smallest that did |
|---|---|---|---|
| 64 MiB | 512 | 466 | 521 |
| 256 MiB | 2048 | 2045 | 2051 |
| 1 GiB | 8192 | 7735 | 8508 |
| 4 GiB | 32768 | 30782 | 64581 |

- Rule 2 was derived from the first two rows and then predicted the last two.
- An xid was never released in part.
- Rule 2 has no minimum age: the 33 MiB file freed in transaction 19 was released
  in transaction 20. **After a large delete, only the newest checkpoint and the one
  before it are sure to have all their blocks intact.** See D for what that does to
  fallback.
- A one-block extent is stored as a key with no value (value offset 0xffff).
- The node limit was never reached: at most 11 of 15 nodes at 256 MiB.

### B.4 Where new blocks go

Commands: one file at a time on 1 GiB, a copy after each, new blocks sorted by
owner. Repeated: 16 steps in one run; the fragmented case once. Confidence: medium.

- One moving position serves data and metadata. A transaction places file data
  first, then the extent-reference tree, the FS tree, the volume omap and its tree, the
  volume superblock, the container omap and its tree, in one ascending run.
- The position does not go back for blocks freed behind it. After a release that
  opened a large range it moved to the start of that range, passing over holes
  of 5 and 7 blocks before it.
- A 200 MiB and a 300 MiB file each became one run across chunk borders.
- With no hole large enough, the longest holes are used first. On a volume whose
  free space was 11358 holes, 9448 of them one block, a 20 MiB file got 1623
  extents of 23, 22, 21, 21, 20 … blocks. It never took a one-block hole while
  longer ones were left.
- `sm_datazone` was all zero in every image, up to 16 TiB.
- Overwriting 4 KiB, or 10 bytes, inside a 300 MiB file with no clone and no
  snapshot allocated no data block and left the extent-reference tree alone.
  **File data is overwritten in place**; only metadata is copied.

### B.5 A full volume, and deleting a large file

Commands: 64 KiB `write(2)` until an error, `fsync`, then 4 KiB files until an error,
`mkdir`, `unlink` of the large file. Repeated: once at each of 8 sizes, and three
fill-and-delete rounds at 64 MiB. Confidence: high for errno, medium for amounts.

| Container | `f_bavail` empty | left at first ENOSPC | 4 KiB files after that | `mkdir` | `unlink` |
|---|---|---|---|---|---|
| 16 MiB | 4004 | 274 | 7 | ok | ok |
| 32 MiB | 8028 | 314 | 6 | ok | ok |
| 64 MiB | 16184 | 470 | 13 | ok | ok |
| 128 MiB | 32423 | 790 | 9 | ok | ok |
| 256 MiB | 65161 | 2679 | 1124 | ENOSPC | ok |
| 512 MiB | 130633 | 1321 | 0 | ENOSPC | ok |
| 1 GiB | 261083 | 5673 | 271 | ok | ok |
| 2 GiB | 522223 | 8221 | 0 | ENOSPC | ok |

- Data writes stop with ENOSPC while blocks are still free. **Deleting always
  worked.** The rule for how much is held back is unknown: it is not a fixed
  share, and it changed between runs (566 and 470 at 64 MiB).
- `f_bavail` rises in the same call as the `unlink`, before any transaction.
- A 61 MiB file on 64 MiB entered the queue as one run of 15616 blocks and came
  back within two transactions, by rule 2.
- `fsck_apfs -n` exited 0 on all of them.

### B.6 Ageing

Commands: 400 rounds of 12 random creates or deletes, 1 byte to 4 MB, 256 MiB
container. Repeated: one run, 657 transactions. Confidence: medium.

- Free space stayed in 1 to 19 runs, the largest at least 58566 of 63836 blocks.
  Every file was one extent.
- FS-tree leaves were 43 to 71 % full.
- The highest block in use never passed 6969 of 65536: the allocator keeps
  returning to the low end.
- After the run every block was accounted and `fsck_apfs -n` exited 0.

### B.7 Geometry at more sizes

Commands: format only. Repeated: once for each size. Confidence: high.

| Size | desc | data | chunks | CIBs | CABs | pool | pool-bitmap blocks | node limits (pool, main) | space manager bytes |
|---|---|---|---|---|---|---|---|---|---|
| 4 MiB | 8 | 52 | 1 | 1 | 0 | 6 | 1 | 1, 1 | 4096 |
| 128 MiB | 8 | 304 | 1 | 1 | 0 | 6 | 1 | 1, 8 | 4096 |
| 2 GiB | 24 | 1964 | 16 | 1 | 0 | 51 | 1 | 1, 231 | 4096 |
| 16 GiB | 108 | 10256 | 128 | 2 | 0 | 390 | 1 | 1, 512 | 4096 |
| 64 GiB | 280 | 27672 | 512 | 5 | 0 | 1551 | 1 | 3, 512 | 4096 |
| 512 GiB | 280 | 27704 | 4096 | 33 | 0 | 12387 | 1 | 11, 512 | 4096 |
| 2 TiB | 280 | 27836 | 16384 | 131 | 0 | 49545 | 2 | 44, 512 | 4096 |
| 3000 GiB | 284 | 27924 | 24000 | 191 | 0 | 72573 | 3 | 64, 512 | 8192 |
| 4 TiB | 284 | 28020 | 32768 | 261 | 0 | 99087 | 4 | 88, 512 | 8192 |
| 7 TiB | 284 | 28280 | 57344 | 456 | 0 | 173400 | 6 | 153, 512 | 8192 |
| 8 TiB | - | - | 65536 | 521 | 2 | 198177 | - | - | 4096 |
| 16 TiB | - | - | 131072 | 1041 | 3 | 396348 | - | - | 4096 |

- One CIB describes 126 chunks. CABs were absent at 456 CIBs and present at 521; one
  CAB holds 507 addresses. With CABs the space manager is one block again.
- A space manager of 8192 bytes is a two-block ephemeral object with
  `cpm_size` = 8192, in two consecutive blocks of the data ring.
- "-" was not recorded. `fsck_apfs -n` exited 0 at 8, 9 and 16 TiB.

## C. Transactions

A 256 MiB container on a raw image. The newest valid xid in the descriptor ring was
read straight from the image file while the volume was mounted. A "crash copy" is a
copy of the image taken at that moment and mounted read-only. It shows what had
reached the image, not what would survive a power cut on a real drive.

### C.1 What each call causes

Commands: create a file, `write(2)` 5064 bytes, then one call. Repeated: 8 times
each, 3 crash copies each. Confidence: high.

| Call | Checkpoints when it returned | Data on the image | File in the crash copy |
|---|---|---|---|
| `write` only | 0 | 0 of 8 | absent |
| `fsync` | 0, and none in the next 1.5 s | 7 of 8 | **absent** |
| `fcntl(F_BARRIERFSYNC)` | 1 | 8 of 8 | complete |
| `fcntl(F_FULLFSYNC)` | 1 | 8 of 8 | complete |
| `sync` | 1 | 8 of 8 | complete |
| `fsync_volume_np` with flags 0, 1, 2 | 1 | 8 of 8 | complete |

- **`fsync` wrote file data but no checkpoint.** On a file that a checkpoint
  already held, 5 times each:

| Change, then `fsync` | Checkpoints | In the crash copy |
|---|---|---|
| overwrite 64 bytes inside the file | 0 | new content |
| append 64 bytes | 0 | old size |
| append 8 MiB | 0 | old size |
| create a file, `fsync` it and its directory | not measured by itself; xid stayed at 48 for all five | absent |

- One write to a file opened with `O_SYNC` caused no checkpoint, and the file was
  absent from the crash copy (once).
- `mkdir`, `rename`, `unlink`, `chmod`, setting an attribute and reading wrote
  nothing within 0.5 s (once each).
- `sync` with nothing changed wrote no checkpoint (5 of 5).
- Whether `F_BARRIERFSYNC` and `F_FULLFSYNC` differ in the flush they send to the
  drive is unknown: a disk image cannot show it. Their on-disk result was the same.

### C.2 Checkpoints without a call

- After one small create and no call, one checkpoint came after 1.2, 11.3, 21.3 and
  21.6 s (4 runs). The rule is unknown; do not rely on a fixed delay.
- An idle mounted volume wrote none in 30 s (once).
- Creating 20,000 empty files without a call took 40 checkpoints; deleting them
  took 20. Most of these freed 254 to 300 metadata blocks, so a transaction is
  closed by size too. One transaction freed 862. The rule is unknown.
- Writing 150 MiB to one file caused no checkpoint until `sync`.

### C.3 Mount and unmount

Commands: a copy before and after each step, compared block by block. Repeated: 3
rounds. Confidence: high.

| Step | New checkpoints | Blocks changed |
|---|---|---|
| attach without mounting, detach | 0 | 0 |
| mount read-only, unmount | 0 | 0 |
| mount read-write, copy after 0.5 s | 0 | 0, 0, and 1 (file data) |
| unmount, nothing else done | 2 the first time, then 3 | 31, 46, 48 |
| mount, create one file, unmount | 3 | 47, 49, 49 |

- **Mounting does not mark the volume as in use.** Nothing on the image tells a
  mounted volume from an unmounted one.
- Part of what unmount wrote is the log of the system's file-event service
  (`.fseventsd`), not the file system's own work.
- The last unmount changed `apfs_last_mod_time` (written as the unmount time),
  `apfs_modified_by[0]` (`apfs_kext (2632.80.1.0.1)` with the newest xid), and the
  usual roots and counters.
- **Block 0 is not written with each checkpoint.** During 10 live checkpoints (xid
  20 to 29) it stayed at 19. Unmount brought it to the newest xid (7 of 7 times).
  A reader must search the descriptor ring; block 0 only gives its place.

### C.4 What one checkpoint writes

Every small checkpoint wrote one checkpoint-map block and one container superblock
to the descriptor ring, and 4 blocks to the data ring: space manager, reaper and the
two free-queue trees. A longer free queue adds data blocks: 6 to 11 were seen. It
also wrote one pool bitmap, one CIB and one chunk bitmap for a change inside one
chunk, and new copies of the changed trees up to both object maps.

- `nx_counters[0]` grew by 21 to 22 for a pair of small checkpoints and by 35 to 37
  for three: it counts objects written.
- The order of the writes inside a checkpoint is unknown. Polling the image every
  4 ms showed only complete checkpoints.

## D. Crash recovery

Commands: a 64 MiB image with ten files, each added in its own checkpoint, copied
while mounted. Its ring holds xids 10 to 13. For each case one byte was changed at
offset 2000 of a block in a fresh copy ("damaged"), or the block was zeroed. Then
`fsck_apfs -n`, a read-only mount and a read-write mount (`diskutil mount`). The files
present show which checkpoint was mounted.
Repeated: each case mounted twice, once read-only and once read-write; seven
of them again on a cleanly unmounted image with the same outcome. Confidence: high.

### D.1 Results

"-1" means the checkpoint before the newest one was mounted.

| Damage in the newest checkpoint | `fsck_apfs -n` | mounts |
|---|---|---|
| none | 0 | newest |
| container superblock damaged, or zeroed | 0 | -1 |
| container superblock with a wrong magic and a correct checksum | 0 | -1 |
| checkpoint map damaged, or zeroed | 0 | -1 |
| checkpoint map without its LAST flag, checksum correct | 0 | -1 |
| checkpoint map with xid + 1, checksum correct | 0 | -1 |
| two newest container superblocks | 0 | -2 |
| newest superblock, and the map of the one before | 0 | -2 |
| three newest container superblocks | **8**, "Space manager is invalid" | -3, but see D.3 |
| all superblocks, or all maps, in the ring | 8, "Most recent checkpoint is invalid" | no volume appears |
| space manager | 0 | -1 |
| reaper | 0 | -1 |
| pool free queue, or main free queue | **8** | -1 |
| container object map, or its tree | 0 | -1 |
| volume superblock | 0 | -1 |
| volume object map, or its tree | **8** | -1 |
| FS-tree root | **8** | -1 |
| extent-reference tree | **8** | -1 |
| snapshot tree (one block shared by every checkpoint) | 8 | mount fails |
| CIB | **8** | -1 |
| chunk bitmap (has no checksum) | 8, "overallocation detected" | newest |
| pool bitmap (has no checksum; the changed bit was beyond its used part) | 0 | newest |
| block 0 damaged, or zeroed | 8, "Container superblock is invalid" | no volume appears |

- **Mount falls back in more cases than `fsck_apfs -n`.** fsck chooses a checkpoint
  by the ring, the space manager, the reaper, the container object map and the
  volume superblock. Damage below that is an error for fsck, while mount goes
  back one checkpoint.
- **Block 0 is required.** With a good ring but a bad block 0 nothing mounts.
- `fsck_apfs -n` can exit 0 on an image that lost its newest checkpoint. Its text then
  has `error:` or `warning:` lines, except when the superblock was zeroed: that
  left no trace in the text. A test that wants the newest checkpoint must read
  the text as well, and compare the contents.
- fsck exits 0 on changed file data. APFS keeps no checksum of it, and `read`
  returned the changed byte without an error (once).

### D.2 Mount checks the whole tree

Commands: one damaged leaf in images with 191, 224 and 6475 FS-tree leaves.
Repeated: 21 leaves. Confidence: high.

- **At mount every FS-tree node of a checkpoint is checked, and the newest
  checkpoint in which all are good is used.** A damaged leaf that only the newest
  three checkpoints contained made mount go back four, to an empty volume.
  Nothing told the user. With 100,000 files the same happened.
- If the damaged FS-tree leaf is in every checkpoint of the ring, the **newest**
  one is mounted all the same. The exception was the first leaf of the tree, which
  holds the root directory: there mount failed.
- Reading such a volume, repeated twice:

| Damaged | `readdir` | `stat` of the files it held |
|---|---|---|
| leaf with 14 inodes | complete | **ENOENT** for the 14 |
| leaf with 74 directory entries | **stops early without an error** (1500 of 3002 names) | ENOENT for 75 |
| level-1 index node | complete | ENOENT for 397, EILSEQ (92) for one open |

- Creating other files and `sync` still worked on such a volume. `unlink` of a file
  whose inode was in the damaged leaf returned ENOENT.

This corrects section 12, which says the root directory "lists empty" after damage
to the FS root. That image had an empty checkpoint in its ring, so an empty listing
is what a fallback shows.

### D.3 How deep a fallback can go

- Mounting after a fallback writes nothing by itself. The next checkpoint takes
  xid = (mounted xid + 1), so **an xid can be used twice**, and it takes the ring
  position after the mounted one. The unusable newer checkpoint is overwritten there
  (2 cases followed block by block).
- **-3 was not safe.** Three transactions later the pool blocks of that
  checkpoint had been reused (B.2). It mounted read-write and reads worked, but
  `F_FULLFSYNC` and a new file gave ENOSPC, `fsync` and `sync` reported success, and
  **a file written there was gone after a remount** (twice).
- An old checkpoint can also point at newer objects. 256 MiB image, a 100 MiB file
  deleted in xid 4, one small file made after it, then a fallback from xid 6 to 3:
  the blocks that held checkpoint 3's trees now held those of xid 5, valid
  and at the same addresses. Mount accepted them and showed the files of xid 5.
  `fsck_apfs -n` exited 8. A reader of ours should refuse an object whose xid is
  newer than its checkpoint.
- In 12 fallbacks of one to three steps around large deletes, file data was intact
  in every file that was visible.

## E. B-trees

### E.1 Splits

Commands: create empty files one at a time in one directory, `sync` after each, and
compare the leaves. Repeated: 1500 files, 93 splits. Confidence: high.

- **A full leaf is not cut in half.** The old leaf keeps all its records but the last,
  and the new right-hand leaf starts with only that record. This held in 20 of
  20 splits of directory-entry leaves, wherever the new entry was inserted (positions
  11 to 79 of 88):

| Old leaf (keys, free bytes) | After, left | After, right |
|---|---|---|
| 87, 30 | 87, 30 | 1, 3938 |
| 75, 29 | 75, 29 | 1, 3938 |

- When a record goes in at the end of the last leaf, as new inodes do, the old leaf
  stays as it was (44 keys, 92 free bytes) and the new leaf holds only the new
  records.
- So full leaves alternate with ones that are filling up: 87, 11, 87, 52, 87, 14 …
  A leaf with one record is normal and must be accepted.
- The next record that goes into a full leaf does not make another leaf: the last record
  moves to the right neighbour while that has room. Worked out, not seen one by one: only
  this rule gives both the row 87, 11, 87, 52, 87, 14 and the node counts of E.3. A model
  of it with 1,500 names in random order gives 87, 28, 87, 37, 87, 21 and a mean of 63 per
  leaf; a new leaf each time gives a mean below 6, and halves give no full leaves.
- When the root splits, the root keeps its object id and both halves get new ones.

### E.2 Merges

Commands: delete the same files in random order, one at a time. Repeated: 93 + 24
removed leaves. Confidence: high for the direction, medium for the trigger.

- **A leaf's records move into its left neighbour, and the leaf goes away, once
  the two fit in one node.** Examples (keys, free bytes):
  (44, 1920) + (44, 1920) → (87, 30); (23, 1956) + (23, 1886) → (44, 92).
- Most removed leaves were about half empty: 88 of 93 had 1730 to 2164 bytes free.
- The last leaf waited longer: one had 2876 bytes free before it was merged.
- Records were never moved between leaves without removing one of them.
- With one leaf left, the root became a leaf again with the same object id.

### E.3 100,000 files in one directory

Commands: create empty files `f000000` to `f099999`, `sync` at each count, then delete
9 of every 10, then the rest. Repeated: once. Confidence: high for the shapes.

| Files | FS tree, nodes per level from the root | keys per leaf (min, mean, max) | volume omap |
|---|---|---|---|
| 100 | 1, 7 | 8, 45, 75 | 1 |
| 1,000 | 1, 62 | 4, 49, 87 | 1 |
| 10,000 | 1, 5, 645 | 1, 47, 87 | 1, 7 |
| 100,000 | 1, 50, 6474 | 1, 46, 87 | 1, 61 |
| 10,000 left | 1, 14, 1050 | 2, 29, 85 | 1, 13 |
| 0 left | 1, 11 | 4, 35, 68 | 1, **1** |

- 87 % of the leaf space was in use at 100,000 files. FS-tree index nodes hold up to
  165 children.
- An omap leaf holds up to 111 entries and grows by the same split rule: the
  omap of 100,000 files has 61 leaves with 107 keys on average.
- **An omap root with a single child is allowed.** The omap did not go back to one
  node after the deletes, though 12 entries were left.
- Table space at the start of a node (`btn_table_space.len`) is always a multiple of 64
  in FS-tree nodes, from 64 to 1344. In omap nodes it is 448 for leaves
  and 576 for index nodes.
- `btn_longest_key` and `btn_longest_val` never went down after the deletes.
- `st_nlink` of a directory is its entry count + 2, limited to 65535. `st_size` is
  32 × (entries + 2).
- The container's object map never had more than one node here: it holds one entry
  for each volume.
- `fsck_apfs -n` exited 0 with all files and with none.

### E.4 Long names

Commands: create names of one repeated character. Repeated: once for each of 32
lengths, then 500 long names in two directories. Confidence: high.

- **The limit is 255 UTF-16 units, not bytes.** 256 units give ENAMETOOLONG (63).

| Character | Longest name accepted | UTF-8 bytes |
|---|---|---|
| ASCII | 255 | 255 |
| U+00E9, U+03B1 (2 bytes) | 255 | 510 |
| U+4E00, U+AC01 (3 bytes) | 255 | 765 |
| U+1F600 (4 bytes, 2 units) | 127 | 508 |

- 255 × U+00E9 is accepted though its decomposed form has 510 units, so the
  length is checked on the name as given.
- `pathconf(_PC_NAME_MAX)` is 255.
- A 765-byte name is a 778-byte key: 12 bytes, the name and a zero byte. The inode's
  name field holds it in full.
- Such names make deep trees: 500 files gave 5 levels, with index nodes of 2 to
  52 children. **An index node with two children is normal.**
- `fsck_apfs -n` exited 0.

## F. Clones

Commands: `clonefile(2)`, then `pwrite`, `truncate` and `unlink` with `sync` after each
step, and every record decoded each time. Repeated: the whole sequence of 40 steps
twice, on new images; both outputs were identical. Confidence: high.
`fsck_apfs -n` exited 0 on all twelve images.

### F.1 What is counted where

There are two counts:

1. **`DSTREAM_ID` record**: how many inodes use this data stream, that is, have it as
   `private_id`.
2. **`PHYS_EXT` record**: how many *streams* use these blocks. It is not the number of
   files.

| Step (file of 16 blocks) | source: stream, count | clone: stream, count | physical extents (offset, blocks, count) |
|---|---|---|---|
| created | 18, 1 | | (0, 16, 1) |
| cloned | 18, **2** | **18**, 2 | (0, 16, **1**) |
| write block 0 of the clone | 18, 1 | **20**, 1 | (0, 4, 1) (4, 12, **2**) (new, 4, 1) |
| write blocks 7 and 8 | 18, 1 | 20, 1 | (0, 12, 1) (12, 4, 2) (new, 4, 1) (new, 8, 1) |
| write block 15 | 18, 1 | 20, 1 | (0, 16, 1) (new, 4, 1) (new, 8, 1) (new, 4, 1) |
| delete the source | | 20, 1 | only the clone's three extents |

- **A clone shares the stream itself.** The new inode gets the source's `private_id`;
  no extent record is added and no physical count changes.
- **The first change to either file separates them.** That file gets a new stream id
  (the next object id) with a copy of all its extent records, and then the physical
  counts rise to 2 where blocks are still shared.
- **Shared blocks are copied in units of 16 KiB,** aligned in the file: writing 4 KiB
  replaced 4 blocks. This Mac's memory page is 16 KiB, so the unit may be the page
  size; other machines were not tried.
- Blocks that a file alone owns are overwritten in place, also in a former clone.
- `PHYS_EXT` records split and join so that each run has one count. Neighbours with
  the same owner and count were always one record.
- **A physical extent's owner is not kept up to date.** Extents written after the
  separation are owned by the *inode* id (19), not by the stream id (20). Extents left
  by a deleted file keep its id. Do not use the owner to find a file.
- Stream counters: `total_bytes_written` counts the bytes given to `write` and
  is copied to the clone. `alloced_size` counts shared blocks in full for each file.

### F.2 Inode flags

| Flag | Set | Cleared |
|---|---|---|
| 0x10 (WAS_CLONED) | on both files when cloned | on a file when it is written |
| 0x400 (WAS_EVER_CLONED) | on both files when cloned | never seen |

- Deleting the other file clears neither.
- A clone of an empty file, or of a symlink, is a plain new inode without a stream.
  Two empty files get 0x10 but not 0x400.

### F.3 Clone of a clone, and deletion

*b* = clone of *a*, *c* = clone of *b*: one stream, count 3. Writing to *b* gave it its
own stream (count 1; the others 2). *d* = clone of *b* shared *b*'s new stream. Then
*b*, *a*, *c* and *d* were deleted in that order: a stream's records went away when
its count reached 0, and the physical counts fell at that moment only. In the end the
allocated block count was back at its start.

Appending 2 blocks to a clone gave it its own stream and one new extent of 2 blocks, with
the 8 old blocks at count 2. Truncating it to 3 blocks split the extent at block 3.

### F.4 Directories and refused calls

- `clonefile` of a directory makes new inodes for everything in it and clones each
  file. **Hard links inside are not kept:** two links to one file became two separate
  files with link count 1 sharing one stream (count 3 with the source).
- A clone of a file with two links has link count 1.

| Call | Result |
|---|---|
| target exists | EEXIST (17) |
| a directory into itself | EINVAL (22) |
| fifo | EINVAL (22) |
| to another volume | EXDEV (18) |
| source missing | ENOENT (2) |
| source not readable | EACCES (13) |
| symlink | clones the file it points to |
| symlink with `CLONE_NOFOLLOW` | clones the link |

## G. Snapshots

**No documented tool made a snapshot of a test volume for a normal user.** So the bytes of
a snapshot, and deleting, mounting and reverting one, are **unknown**. No permission check
was worked around, and nothing was run as root: `sudo` on this Mac needs a password.

Commands: each tool against our own mounted 1 GiB image. Repeated: twice, the same
results. Confidence: high.

| Tool | What its manual says | Result |
|---|---|---|
| `fs_snapshot_create(2)` | needs root **and an entitlement** | EPERM (1) |
| `fs_snapshot_delete`, `_rename`, `_revert`, `_mount` | the same | EPERM, before the name is looked up |
| `fs_snapshot_list` | the same | **works without root**: 0 entries |
| `diskutil apfs` | only `listSnapshots` and `deleteSnapshot` | list exits 0; delete exits 1 (-69525, no snapshots) |
| `mount_apfs -s` | mounts an existing snapshot | exit 66, ENOENT |
| `apfs.util -R NAME device` | revert to a snapshot at the next mount | exit 254, ENOENT; wrote nothing |
| `bless --mount DIR --create-snapshot` | snapshot of a *system* volume | exit 22, "No preboot volume associated with device" |
| `tmutil localsnapshot` | all volumes in the Time Machine backup; takes no target | **not run**: it would snapshot the real disk |
| `asr restore` | copies snapshots that the source already has; needs root | not run |

Not tried: `fs_snapshot_create` as root. By its manual it still needs the
entitlement. The script `run-probes.sh --root` of section 13 does exactly that, and the
owner can run it.

## H. Extended attributes and resource forks

### H.1 The inline limit

Commands: `setxattr(2)` with every value size from 3660 to 3829 for 12 name lengths, then
3785 to 3805 for the 10 lengths from 118 to 127. Repeated: 2250 attributes, a clean cut in
every row. Confidence: high.

**With a name of *n* UTF-8 bytes, a value is stored inline up to
min(3800, 3921 − *n*) bytes.**

| Name bytes | Largest inline value |
|---|---|
| 1 to 121 | 3800 |
| 122 | 3799 |
| 123 | 3798 |
| 124 | 3797 |
| 125 | 3796 |
| 126 | 3795 |
| 127 | 3794 |

- For the long names this means key (10 + *n* + 1) + value (4 + size) ≤ 3936 bytes.
- The count is in bytes: 63 × U+00E9 (126 bytes) gave 3795.
- The next size up is stored as a stream. The record then has a 48-byte value.
- 3804, the constant in the 2020 reference, was never the limit.

### H.2 Attributes stored as streams

- Flags are 0x11 for ordinary attributes and **0x1 for `com.apple.ResourceFork`**. The
  meaning of 0x10 is unknown.
- **An attribute's stream has no `DSTREAM_ID` record**: 0 of 486 in nine images. **This
  corrects section 6**, which says it has one with count 1. It has `FILE_EXT` records
  under the stream id, and its physical extents are owned by the stream id.
- `total_bytes_written` is 0 for ordinary attributes; a resource fork counts it like
  file data.
- Setting a smaller value turns a stream back into an inline value, and the stream's
  records go away. Both directions, once each.
- An empty value is an inline record of length 0.

### H.3 Resource forks

- A resource fork is **always** a stream, even with 5 bytes.
- The inode flag is 0x4000 (HAS_RSRC_FORK) with a fork and 0x8000 (NO_RSRC_FORK)
  without. Removing the fork brings 0x8000 back.
- `..namedfork/rsrc` and the attribute are the same bytes. A write at an offset works
  only for the fork; on another name it gives EINVAL.
- Cloning a file gives the clone's fork a **new stream id at once**, with the same
  physical blocks. The data stream is shared (F.1), the fork's is not.

### H.4 Names, limits and errors

Repeated: once each. Confidence: high.

| Call | Result |
|---|---|
| name of 127 bytes | ok |
| name of 128 bytes | ENAMETOOLONG (63) |
| empty name; name that is not UTF-8 | EINVAL (22) |
| name with a slash | ok |
| `Key` and `key`; U+00E9 and `e` + U+0301 | separate attributes: **no folding and no normalisation** |
| `XATTR_CREATE`, exists | EEXIST (17) |
| `XATTR_REPLACE`, missing; get or remove, missing | ENOATTR (93) |
| both flags | EINVAL (22) |
| `com.apple.FinderInfo` not 32 bytes long | ERANGE (34) |
| `com.apple.FinderInfo` of 32 zero bytes | returns 0, but **nothing is stored** (get gives ENOATTR) |
| resource fork on a directory | EPERM (1) |
| `com.apple.system.Security` | EPERM (1) |
| value of 128 MiB | ok |
| value of 128 MiB + 1 | ENOSPC (28), on a 1 GiB volume with space left |

- Setting `com.apple.FinderInfo` sets inode flag 0x100. It stayed set in the later copies.
- **A file whose Finder information has the invisible bit (0x4000 in the flags at byte 8) is
  shown with `UF_HIDDEN`**, though the inode's flags are 0. Seen with the image `plain-1` of
  `Tests/host/apfs_files`: of its eight names with Finder information, macOS added the flag to
  the one with the bit. The macOS part of that suite asks for the rest by itself, on the runner:
  - Setting such information sets the flag, and it stays when the information is removed or
    changed to one without the bit.
  - `chflags nohidden` clears the bit as well. Information with nothing else in it is then gone
    (ENOATTR).
  - `chflags hidden` makes no Finder information.
  Whether the flag is in the inode after the first of these was not looked at; ours puts it there.
- A symlink's own attributes work with `XATTR_NOFOLLOW`, next to `com.apple.fs.symlink`
  (flags 0x6).
- 200 attributes of 3000 bytes on one file were accepted.

## I. Compression

Only documented tools were used. Two can write compressed files: `ditto
--hfsCompression` and `tar -x --hfsCompression`. **No ordinary write was ever compressed**:
`cp` of the same files wrote plain extents. Repeated: 160 files for each
tool (32 sizes from 0 to 5,000,000 bytes, 5 kinds of invented content). All read back
equal, and `fsck_apfs -n` exited 0. Confidence: high.

### I.1 Types written

| Type | Written by | Where the data is | Codec |
|---|---|---|---|
| 3 | `tar` | in `com.apple.decmpfs`, after the 16-byte header | zlib, or raw after byte 0xff |
| 4 | `tar` | resource fork, classic header | zlib in 64 KiB chunks, or raw after byte 0xff |
| 7 | `ditto` | in `com.apple.decmpfs`, after the header | LZVN |
| 8 | `ditto` | resource fork, table of offsets | LZVN in 64 KiB chunks, or raw after byte 0x06 |

- No other type (LZFSE, 11 and 12, for one) was written by either tool.
- **Types 7 and 8 are LZVN.** Section 7 left this unverified. Each chunk was put into an LZFSE
  stream as a `bvxn` block and decoded to the exact length by Apple's public
  `compression_decode_buffer` with `COMPRESSION_LZFSE`.
- Type 3 or 7 is used while the value fits (up to 3802 bytes was seen), type 4 or 8
  above that or above 65536 bytes of content.

### I.2 Which files

`ditto`:

- Files of 16384 bytes or less were never compressed; from 16385 on they were.
- Random data was not compressed. It leaves an empty resource fork **record** behind, and
  the inode then has neither 0x4000 nor 0x8000. Type 7 files have the same empty
  record.
- A text of 16385 bytes became type 8, though it had one chunk.

`tar`:

- Everything from 1 byte up was compressed, except some random files.
- A 1-byte file is type 3 with a raw payload. Raw storage is used even when the result is
  larger than the file: 4096 random bytes became a 4419-byte fork.
- Not compressed: random files of 3786 to 4095, 8000, 8191, 65535, 1,000,000 and
  5,000,000 bytes. The rule was not worked out.

### I.3 Bytes

- `com.apple.decmpfs` has its own inline limit: **a value of up to 128 bytes is inline,
  129 bytes and more is a stream** with flags 0x1, not 0x11.
- Inode flags: 0x40000 (HAS_UNCOMPRESSED_SIZE) always, plus 0x4000 when the fork holds data.
  Type 3 has 0x48000. The BSD flag is 0x20 and `uncompressed_size` is set.
- Type 8 fork: *n* + 1 little-endian u32 offsets from the start of the fork, then *n* chunks.
- Type 4 fork, big-endian classic header:

| Offset | Content |
|---|---|
| 0 | u32 0x100, u32 map offset, u32 data length, u32 map length (50) |
| 256 | u32 data length (big-endian) |
| 260 | u32 number of chunks, **little-endian**; then for each chunk u32 offset and u32 length, little-endian, offsets counted from 260 |
| after the table | chunks |
| last 50 bytes | resource map |

### I.4 Changing a compressed file

Repeated: once each. Confidence: high.

| Action | Result |
|---|---|
| `open` for writing, no write | **decompressed at once**; both attributes removed; extents allocated for whole 64 KiB chunks (262144 bytes for 200000) |
| write, append | the same, then the change |
| truncate to 1000 or to 0 | plain file of that size |
| chmod, rename | stays compressed |
| `clonefile` | the clone is compressed; both get flag 0x410 |
| `chflags 0` | flag 0x40000 and the size are cleared, both attributes stay, **the file reads as empty** |
| `chflags UF_COMPRESSED` on that file | compressed again, right size |
| `chflags UF_COMPRESSED` on a plain file | returns 0, flag not set |
| `cp`, `ditto --nopreserveHFSCompression` | plain copy |
| `cp -c`, `ditto` | compressed copy |
| `afscexpand` | plain |

- `getxattr` and `listxattr` hide `com.apple.decmpfs` **and the resource fork** of a
  compressed file (ENOATTR). `XATTR_SHOWCOMPRESSION` shows them.
- `stat` gives the uncompressed size, and `st_blocks` those of the fork (176 for 88464
  bytes).

## J. Encryption

Invented passwords on our own images. No attempt was made to find a cipher or a key
derivation; both are **unknown**. Repeated: the format case, the password change and the
added volume once each, in-place encryption on battery twice, on power once. Confidence: high for the
fields, which are read from plain blocks.

### J.1 An encrypted volume

Commands: `newfs_apfs -E -S PASSWORD`; and `diskutil apfs addVolume … -passphrase` next
to a plain volume.

| Field | Plain volume | Encrypted volume |
|---|---|---|
| `nx_flags` | 0 | 0x4 (CRYPTO_SW), for the whole container |
| `nx_keylocker` | 0, 0 | address and length (1 block) of the container keybag |
| `apfs_fs_flags` | 0x1 (UNENCRYPTED) | 0x8 (ONEKEY) |
| volume omap: flags of the FS-root entry | 0x0 | 0x4 (ENCRYPTED) |
| `apfs_meta_crypto` | the same bytes in both | |

| Readable without the password | Not readable |
|---|---|
| volume superblock with the **volume name**, both object maps, extent-reference tree, snapshot tree, space manager | FS-tree nodes, file data, attributes, both keybags, the password hint |

- The keybag blocks are encrypted in full, header included: neither the checksum nor the
  type field is readable (entropy 7.95 to 7.96 bits per byte). This is not key wrap of
  single entries.
- An FS-tree node's checksum fails when the raw block is read, so it has to be decrypted
  before it is checked.
- 64 KiB of zeros was stored as 128 different 512-byte sectors.
- `mkb` (the media-key field at 1392) stayed 0.

### J.2 Password, hint and lock

- `changePassphrase` wrote one checkpoint and 11 blocks: a **new container keybag block at
  a new address**, one other new encrypted block (taken to be the volume keybag), and
  the usual space-manager blocks. The volume superblock, the FS tree and file data did not
  change, so **the data is not encrypted again**.
- `setPassphraseHint` did the same with 11 blocks. The hint was not found in plain text.
- `lockVolume` and `unlockVolume`: a wrong or an old password gives exit 1. An encrypted volume
  on a **read-only** attachment can be unlocked and mounted.
- **Recovery key: none of the 24 `diskutil apfs` verbs adds one** to a volume like
  this. `listUsers` showed one user of type "Disk User", whose UUID is the volume's UUID.
  A volume with a recovery key was not produced, so its bytes are unknown.

### J.3 fsck_apfs -n

| State | Exit |
|---|---|
| any encrypted volume in the container locked | **66**, "failed to enable crypto I/O mode for container" |
| unlocked, not mounted | 0 |
| mounted for writing | 65, "is mounted with write access; please re-run with -l" |

A check script must unlock every volume before fsck, or it fails on a good image.

### J.4 Encrypting a volume in place

Commands: `diskutil apfs encryptVolume … -user disk` on a mounted volume with 200 MiB,
then 40 MiB of files.

- The switch took 3 checkpoints and 0.5 s: first a container keybag, then `fs_flags`
  0x1 → **0x8 at once**, `apfs_incompatible_features` 0x1 → **0x5** (bit 0x4, ENC_ROLLED), and
  `apfs_er_state_oid`, which is a **block address**. All FS-tree nodes were rewritten
  encrypted.
- Then the file data is converted in the background. **On battery macOS showed "Encryption
  Progress: 12.0% (Paused)"** for as long as we watched, 232 s and 220 s.
- **On power the same image finished**: 40 MiB in 5.7 s and 41 checkpoints (once). At the end
  `apfs_er_state_oid` is 0, `fs_flags` 0x8, incompatible features still 0x5, and no
  searched plain text was left, old or new.
- While it is paused, old file data and **the contents and names of deleted files stay
  readable on the image**. New files are written encrypted. All content read back correctly,
  also after a remount.
- The state object: type 0x18, checksum valid, magic `BALF`, version 2. Words of 8 bytes from offset
  40, while paused: 0x1029, 0, 0x10, 0x100000, 0x100, 0x2801, a bitmap address, 0x13.
  Block types 0x19, 0x1a, 0x1b and 0x1c appear with it. While it runs, the word at offset 64
  is the number of bytes done and the one at 72 the same in blocks; the one at 80 is the
  number of blocks to do.
- `decryptVolume` during a paused conversion is refused: exit 1, error -69573. After the end it
  worked (once): 2.3 s, 41 checkpoints, `fs_flags` 0x8 → 0x1 and state object 0 at
  the end. While it runs, the first word is 0x5022 instead of 0x1021. **0x4 of the
  incompatible features and `nx_flags` 0x4 stay set**, so neither says that the volume is
  encrypted now. All content read back, and `fsck_apfs -n` exited 0.
- So `fs_flags` alone does not say that all data is encrypted. Bit 0x4 of the
  incompatible features with a non-zero `apfs_er_state_oid` marks a volume in between.

## K. File operations, volumes and refused calls

Commands: the named system calls as a normal user on our own images, `sync`, and the
records decoded after each step. Repeated: once each, unless a line says more.
Confidence: high for errno and records, medium for rules taken from them.
`fsck_apfs -n` exited 0 on every image.

### K.1 Hard links

- Every name gets a `SIB_LINK` record, a `SIB_MAP` record and an extended field in its
  directory entry with the sibling id. The first link made to a file also gives the
  original name its records.
- Deleting the first name sets the inode's name field to the next remaining name.
- **With one name left the sibling records stay**, with link count 1.

| Call | Result |
|---|---|
| link to a directory | EPERM (1) |
| link to an existing name | EEXIST (17) |
| link to another volume | EXDEV (18) |

### K.2 Sparse files

- A hole is a `FILE_EXT` record with address 0, and the extent list has no gaps. The inode
  gets flag 0x200 (IS_SPARSE) and a field with the number of sparse bytes.
  `alloced_size` counts the holes.
- `truncate` upwards always makes a hole, even of 12 KiB in an empty file.
- **Holes follow 16 KiB steps on this Mac.** One byte written in the middle of a hole
  allocated the 16 KiB around it. A second byte 8 or 12 KiB after the first left no
  hole; one 16 KiB after it left a hole of 12 KiB.
- `SEEK_HOLE` from the last data returns the file size, and `SEEK_DATA` past the end ENXIO (6).

### K.3 F_PUNCHHOLE

| Request | Result |
|---|---|
| offset and length multiples of 4096 | ok, unit 4096 |
| offset or length not a multiple, negative offset | EINVAL (22) |
| range past the end of the file; length 0 | ok, no effect |
| `fp_flags` = 1 | EPERM (1) |
| `reserved` = 1 | EINVAL (22) |
| descriptor open for reading only | EPERM (1) |

The extent is split and the range becomes a hole. File size and `alloced_size` stay.

### K.4 F_PREALLOCATE

| Request | Result |
|---|---|
| 1 MiB, `F_PEOFPOSMODE`, with or without `F_ALLOCATECONTIG` | ok; a repeated call adds another 1 MiB each time |
| more than the free space, with or without `F_ALLOCATEALL` | ENOSPC (28); **never a part** |
| `F_VOLPOSMODE`; offset 100; negative length; unknown mode | EINVAL (22) |
| length 0 | ok, 0 bytes |

- Real extents are added after the end of file. Size does not change; `alloced_size` does.
- They were still there after `close`, also without `F_ALLOCATEPERSIST`. With that flag the
  inode has flag **0x8000000**, which is not in the 2020 reference.
- After `ftruncate` over preallocated blocks they are ordinary data extents. No flag on
  disk marks them as never written.

### K.5 Renames

| Call | Result |
|---|---|
| `RENAME_SWAP`, two files; file and directory; across directories | ok: the two entries change places, inode ids stay with their content, both name fields change |
| `RENAME_SWAP` with itself | ok |
| `RENAME_SWAP` with a missing name | ENOENT (2) |
| `RENAME_SWAP`, directory with its own child | EINVAL (22) |
| `RENAME_EXCL`, target exists | EEXIST (17) |
| `RENAME_EXCL`, changing only case; same name | ok |
| `RENAME_SWAP` with `RENAME_EXCL`; unknown flags 0x8, 0x100 | EINVAL (22) |
| `RENAME_SECLUDE` | ok: the new name is a **new inode**, a clone; the old inode has link count 0 and moves to the private directory |
| onto a directory that is not empty | ENOTEMPTY (66) |
| directory onto file | ENOTDIR (20) |
| file onto directory | EISDIR (21) |
| directory into itself | EINVAL (22) |
| name onto a hard link of the same file | ok, and **both names stay** |
| `exchangedata` | ENOTSUP (45) |

### K.6 Deleted but open files

- A file that is unlinked while open has link count 0. Its entry moves to the private
  directory (inode 3) as `0x<inode id in hex>-dead`.
- A copy of the image in that state passed `fsck_apfs -n`. **Mounting the copy for writing
  removed the entry** within a second. That is the recovery of orphans after a crash.

### K.7 Directory statistics

`apfs.util -M DIR` turns them on, and `-S DIR` reads them.

- The directory gets flags 0x2 (MAINTAIN_DIR_STATS) and 0x4 (DIR_STATS_ORIGIN) and an extended
  field with the id of a `DIR_STATS` record: children, size, chained key, generation.
- **A new subdirectory gets flag 0x2 and the same record id.** One record covers the tree.
- A file with two links in the tree counted once. The size is allocated blocks × 4096. The
  generation rose with each change, from 9 to 14 for one delete and one move.
- It also works on a directory with content, which is counted then. On a file: EINVAL.
- A directory without them reports 0.

### K.8 Quotas and reserves

Commands: `diskutil apfs addVolume` with `-quota` and `-reserve` on 2 GiB, then each
volume filled.

- `apfs_fs_quota_block_count` and `apfs_fs_reserve_block_count` are the bytes divided by 4096,
  rounded up. `sm_fs_reserve_block_count` is the sum of the reserves, and
  `sm_fs_reserve_alloc_count` is how much of them is in use.
- `statfs`: a volume with a quota shows the quota as its size. Every other volume shows the
  container without the other volumes' reserves.
- With the container filled by one volume, the reserved volumes still took their data:
  76624 blocks for a reserve of 73243, 48208 blocks for one of 48829.
- The errno is ENOSPC (28) for a full quota as well; EDQUOT was not seen.
- A quota of 24415 blocks took 24032 blocks of data. The rest was held back.
- A container takes one volume for each 512 MiB, rounded up (`nx_max_file_systems`).

| Refused | Error |
|---|---|
| reserve larger than quota | -69621 |
| reserve larger than the free space | -69605 |
| fifth volume on 2 GiB | -69493 |

### K.9 Roles and volume groups

| `-role` | `apfs_role` | | `-role` | `apfs_role` |
|---|---|---|---|---|
| S | 0x1 | | D | 0x40 |
| R | 0x4 | | E | 0xc0 |
| V | 0x8 | | H | **0x140** |
| B | 0x10 | | T | 0x180 |
| I | 0x20 | | C | **0x1c0** |
| X, Y | refused, -69624 | | S and D together | refused, -69599 |

- Two volumes with role S in one container are allowed.
- **A volume group:** `addVolume -role S -groupWith` on a volume that has role D worked. The other
  orders tried (S first; no role) failed with -69624.
- Both volumes then hold the same `apfs_volume_group_id`, the UUID of the **Data** volume, and
  both have feature 0x10 (VOLGRP_SYSTEM_INO_SPACE). Without a group the field is zero.
- A volume with role S numbers its new inodes from 1152921500311879696 (0x0fffffff00000010).
- After a *failed* `-groupWith` macOS did not let go of the image any more: `hdiutil
  detach` gave "Resource busy" 3 times of 3, also with `-force`. More than an hour later all
  three detached normally. The cause is unknown.

### K.10 Firmlinks, special files and flags

| Call | Result |
|---|---|
| set `com.apple.fs.firmlink` on a directory, also on a volume with role S | EPERM (1) |
| `mknod` of a device | EPERM (1) |
| symlink of 1023 bytes; 1024 bytes | ok; ENAMETOOLONG (63) |
| open for writing with `UF_IMMUTABLE` or `UF_APPEND` | EPERM (1) |
| unlink with either | EPERM (1) |
| `SF_ARCHIVED`, `SF_IMMUTABLE`, `SF_RESTRICTED` as a normal user | EPERM (1) |

- **Firmlinks could not be made** without a permission we do not have, so their bytes are
  unknown.
- `UF_NODUMP`, `UF_OPAQUE`, `UF_TRACKED`, `UF_DATAVAULT` and `UF_HIDDEN` can be set and are
  stored as given.
- Directory-entry types seen: 1 fifo, 4 directory, 8 file, 12 socket.

## L. Names over every Unicode block

Commands: one empty file named after each code point (after a hexadecimal prefix), on a
volume of each kind (`newfs_apfs -i` and `-e`); 20,000 random runs of 2 to 6 combining
marks; 20,000 random words of 2 to 12 characters. Every stored hash was read back and
compared with `apfs_name_hash_utf8` from `Kernel/libapfs`, compiled as it is.
Code points: all of planes 0 to 3, U+E0000 to U+E0FFF, and samples of the other planes,
266,197 in all, without surrogates, NUL and `/`. Repeated: once per volume kind, 196,477
names on each. Confidence: high. `fsck_apfs -n` exited 0 on both.

### L.1 The tables are Unicode 16.0 (answers A-3)

- **macOS refuses names with an unassigned character: EILSEQ (92).** Both volume kinds
  refused the same number.
- Of the fully tested ranges it refused 4,803 characters that Unicode 17.0 assigns, and
  accepted none that 17.0 does not. 4,803 is the number of characters 17.0 added. Characters
  new in 16.0 (U+0897, U+1C89, U+10D50, U+1E5D0) are accepted. So the set is that of
  **Unicode 16.0**.
- Noncharacters (U+FDD0, U+FFFE) and all samples of planes 15 and 16 are refused. The
  6,400 private-use characters of plane 0 are accepted.
- Looking up a name with an unassigned character gives ENOENT, not EILSEQ.

### L.2 The hash

| Compared with | Case-insensitive | Case-sensitive |
|---|---|---|
| our library, single characters | 0 wrong | 0 wrong |
| our library, sequences and words | **59 wrong** | 0 wrong |
| NFD, then fold, then NFD (Python, Unicode 17.0) | 0 wrong | 0 wrong |

- **The order is NFD, fold, NFD.** Section 5 gives `NFD(fold(name))`, which is not enough.
- All 59 wrong names hold U+0345 next to other combining marks. Folding turns U+0345 (class
  240) into U+03B9 (class 0). Folding first fixes its place too early; macOS sorts the
  marks first. Shortest example: U+0345 U+034B.
- **`Kernel/libapfs/src/hash.c` folds first, so it has this error.** Such a name would not be
  found, or would be written in the wrong place. It is not changed here.
- `APFS_UNICODE_VERSION` is 17.0.0 there. The hashes agree for every name macOS accepts, but
  our code also accepts names macOS refuses.

### L.3 Which names are the same (case-insensitive)

| Same | Different |
|---|---|
| ß, ẞ and ss | ı and i |
| ﬁ (U+FB01) and fi | Ａ (U+FF21) and A |
| K (U+212A) and k | ① and 1 |
| Ω (U+2126) and ω | a and a + U+200D |
| µ (U+00B5) and μ | a and a + U+FE0F |
| İ and i + U+0307 | |
| Ꭰ (U+13A0) and U+AB70 | |
| Ꙋ (U+A64A) and U+1C88 | |
| 가 and its two jamo | |
| ᾴ (U+1FB4) and ά + ι | |

The second name of each "same" pair gave EEXIST (17).

### L.4 Bytes and length

| Name | Result |
|---|---|
| invalid or truncated UTF-8, overlong form, surrogate, above U+10FFFF | EILSEQ (92) |
| `\`, `:`, newline, U+007F | ok, stored as given |
| 127 × (e + U+0301), 254 units | ok |
| 128 × (e + U+0301), 256 units | ENAMETOOLONG (63) |
| 255 × U+0390, 765 units when decomposed | ok |

The limit counts the name as given, not its decomposed form (see also E).

## M. Limits, attributes and capabilities

Commands: `pathconf`, `statfs` and `getattrlist`, one attribute per call, on a new 256 MiB
volume of each kind holding one file (5000 bytes), one directory with one file, and one
symlink. Names are those of the public SDK headers. Repeated: once per volume kind; where
the two kinds differ, both values are given. Confidence: high.

### M.1 pathconf

The same for file and directory.

| Name | Value | | Name | Value |
|---|---|---|---|---|
| LINK_MAX | 32767 | | ALLOC_SIZE_MIN | 1 |
| MAX_CANON, MAX_INPUT, VDISABLE | EINVAL (22) | | ASYNC_IO | 1 |
| NAME_MAX, NAME_CHARS_MAX | 255 | | FILESIZEBITS | 56 |
| PATH_MAX | 1024 | | PRIO_IO, SYNC_IO | 0 |
| PIPE_BUF | 512 | | REC_INCR_XFER_SIZE | 4096 |
| CHOWN_RESTRICTED, NO_TRUNC | 200112 | | REC_MAX_XFER_SIZE | 65536 |
| CASE_SENSITIVE | 0 with `-i`, 1 with `-e` | | REC_MIN_XFER_SIZE, REC_XFER_ALIGN | 4096 |
| CASE_PRESERVING | 1 | | SYMLINK_MAX | 255 |
| EXTENDED_SECURITY_NP | 1 | | XATTR_SIZE_BITS | 56 |
| AUTH_OPAQUE_NP | 0 | | MIN_HOLE_SIZE | 4096 |
| 2_SYMLINKS | 1 | | | |

SYMLINK_MAX says 255, but a symlink of 1023 bytes works (K.10). MIN_HOLE_SIZE says 4096,
but writes fill holes in 16 KiB steps (K.2).

### M.2 statfs

| Field | Value |
|---|---|
| f_bsize, f_iosize | 4096, 2097152 |
| f_blocks | 65536, the whole container |
| f_bfree, f_bavail | equal: 65159 (`-i`), 65157 (`-e`) |
| f_ffree | exactly 40 × f_bfree |
| f_files | f_ffree + 6 |
| f_type | 26 |
| f_fssubtype | **1 with `-i`, 0 with `-e`** |
| f_fstypename | `apfs` |
| f_flags | 0x4809218: NOSUID, NODEV, REMOVABLE, LOCAL, DOVOLFS, JOURNALED, MULTILABEL; read-only adds 0x1 |
| f_flags_ext | 0 |

NOSUID and NODEV are there because a normal user mounted the image.

### M.3 Volume capabilities

| | Valid | Set |
|---|---|---|
| Format | 0x7ffffff | 0x9b6edf with `-i`, 0x9b6fdf with `-e` |
| Interfaces | 0x1ffffff | 0x1af6fc7 |
| Reserved words | 0 | 0 |

- **Format, set:** PERSISTENTOBJECTIDS, SYMBOLICLINKS, HARDLINKS, JOURNAL, JOURNAL_ACTIVE, SPARSE_FILES,
  ZERO_RUNS, CASE_PRESERVING, FAST_STATFS, 2TB_FILESIZE, HIDDEN_FILES, PATH_FROM_ID,
  DECMPFS_COMPRESSION, 64BIT_OBJECT_IDS, DOCUMENT_ID, WRITE_GENERATION_COUNT, SHARED_SPACE;
  CASE_SENSITIVE only with `-e`.
- **Format, valid but not set:** NO_ROOT_TIMES, OPENDENYMODES, NO_VOLUME_SIZES, DIR_HARDLINKS,
  NO_IMMUTABLE_FILES, NO_PERMISSIONS, VOL_GROUPS, SEALED, CLONE_MAPPING.
- **Interfaces, set:** SEARCHFS, ATTRLIST, NFSEXPORT, ALLOCATE, VOL_RENAME, ADVLOCK, FLOCK,
  EXTENDED_SECURITY, USERACCESS, NAMEDSTREAMS, EXTENDED_ATTR, CLONE, SNAPSHOT, RENAME_SWAP,
  RENAME_EXCL, RENAME_SECLUDE, PUNCHHOLE, BARRIERFSYNC.
- **Interfaces, valid but not set:** READDIRATTR, EXCHANGEDATA, COPYFILE, MANLOCK, RENAME_OPENFAIL,
  ATTRIBUTION_TAG, and bit 0x8000, which has no public name.

### M.4 Volume attributes

| Attribute | Value |
|---|---|
| FSTYPE, FSTYPENAME, FSSUBTYPE | 26, `apfs`, 1 or 0 as in statfs |
| SIGNATURE | 0x4244 |
| SIZE | 268435456 |
| SPACEFREE, SPACEAVAIL | equal, f_bfree × 4096 |
| MINALLOCATION, ALLOCATIONCLUMP | 4096 |
| IOBLOCKSIZE | 2097152 |
| OBJCOUNT, FILECOUNT, DIRCOUNT | 6, 3, 2 |
| MAXOBJCOUNT | 4294967295 |
| MOUNTFLAGS, MOUNTEXTFLAGS | as f_flags, 0 |
| ENCODINGSUSED | all 64 bits set |

ATTR_VOL_ATTRIBUTES, which attributes the volume supports:

| | common | volume | directory | file | fork |
|---|---|---|---|---|---|
| valid | 0xffffffff | 0x709fffff | 0x7 | 0x362f | 0x1ffc |
| native | 0x3efffeff | 0x7086fffd | 0x7 | 0x62f | 0x1ffc |

### M.5 File and directory attributes

- Every common attribute from NAME to DATA_PROTECT_FLAGS was answered for a file, a directory and a
  symlink. GEN_COUNT and DOCUMENT_ID give EINVAL without `FSOPT_ATTR_CMN_EXTENDED`. With
  it the file gave 2 and 0.
- OBJTAG is 25. OBJID, OBJPERMANENTID and FILEID are the inode id. OBJTYPE is 1 file, 2 directory,
  5 symlink. The parent of a file in the root is 2.
- Directory: LINKCOUNT 1, ENTRYCOUNT 1, MOUNTSTATUS 0, ALLOCSIZE 0, IOBLOCKSIZE 4096, DATALENGTH 96.
- File of 5000 bytes: TOTALSIZE and DATALENGTH 5000, ALLOCSIZE and DATAALLOCSIZE 8192, IOBLOCKSIZE
  4096, LINKCOUNT 1, DEVTYPE 0, resource fork 0.
- Extended: PRIVATESIZE 8192, LINKID and CLONEID the inode id, CLONE_REFCNT 1, EXT_FLAGS,
  RECURSIVE_GENCOUNT and ATTRIBUTION_TAG 0. Bits outside 0x1ffc give EINVAL.

## N. Speed

Mac15,6, Apple M3 Pro, 18 GiB, macOS 26.3. A new 4 GiB raw image, attached with
`hdiutil`, on the internal disk. One C program run 5 times on the same image; its files are
deleted between runs. Median, then lowest and highest of the 5.

**Read these as rough, not as a target.** The Mac was not idle: other programs kept the
load average at 14 to 18 on 11 cores, and it went from battery to power during the
first run. Every figure also includes the disk-image layer and the host volume below it. The
spread is up to a factor of 6, and of 97 for `fsync`. Confidence: low for the absolute
numbers, medium for the order of the sync calls. A quiet Mac should repeat this.

| Test | Unit | Median | Lowest to highest |
|---|---|---|---|
| sequential write 1 GiB, `F_NOCACHE` | MiB/s | 124 | 46.6 to 297 |
| sequential read 1 GiB, `F_NOCACHE` | MiB/s | 189 | 110 to 328 |
| random read 4 KiB, `F_NOCACHE` | per second | 817 | 210 to 928 |
| random write 4 KiB, `F_NOCACHE` | per second | 201 | 179 to 259 |
| sequential write 1 GiB, cached | MiB/s | 367 | 246 to 1101 |
| sequential read 1 GiB, cached | MiB/s | 521 | 346 to 895 |
| random read 4 KiB, cached | per second | 306,000 | 148,000 to 541,000 |
| random write 4 KiB, cached | per second | 274 | 262 to 988 |
| `clonefile` of 1 GiB | µs | 194 | 184 to 202 |
| write 4 KiB | µs | 2.85 | 2.59 to 9.20 |
| write 4 KiB, `fsync` | µs | 1717 | 35.7 to 3459 |
| write 4 KiB, `F_BARRIERFSYNC` | µs | 41,200 | 25,300 to 49,400 |
| write 4 KiB, `F_FULLFSYNC` | µs | 36,200 | 24,600 to 50,700 |
| create 100,000 empty files in one directory | s | 140 | 92.1 to 162 |
| list their names | ms | 70.1 | 65.5 to 174 |
| `lstat` each | s | 1.24 | 0.59 to 2.45 |
| delete them | s | 116 | 96.3 to 140 |

- Writes of 1 GiB, and the 20,000 random writes, include one `F_FULLFSYNC` at the end; creating
  and deleting include a `sync`. Random tests are one request at a time.
- "Cached" reads may partly come from memory. `clonefile` was the steadiest result.
- `F_BARRIERFSYNC` was not faster than `F_FULLFSYNC` on an image.
- `fsck_apfs -n` afterwards: exit 0.

## O. IOKit classes and properties (for A-1)

Command: `ioreg -r -w0 -l -c AppleAPFSContainerScheme`, read only for the container of
one of our images. Repeated: once. Confidence: high for what is shown. **Which of these
`diskutil` or DiskArbitration require is unknown**; no test removed any.

From the image's whole-disk `IOMedia` downwards:

| Class | Parent | Properties of its own |
|---|---|---|
| `AppleAPFSContainerScheme` | `IOMedia`, matched on `Whole` = Yes, score 2000 | `APFSComposited`, `Statistics` |
| `AppleAPFSMedia` | the scheme | BSD Name `disk5`, `UUID` (container), `Content` and `Content Hint` (EF57347C-0000-11AA-AA11-00306543ECAC), `Whole` Yes, `Leaf` No, `Size`, `Writable`, `Ejectable`, `Removable`, `EncryptionBlockSize` 512, block sizes 4096, `IOStorageFeatures` with `Unmap` |
| `AppleAPFSMediaBSDClient` | the media | match category `IOMediaBSDClient` |
| `AppleAPFSContainer` | the media, matched on `Content Hint`, score 1000 | `UUID`, `ContainerBlockSize` 4096, `Status` "Online", `Statistics` |
| `AppleAPFSVolume`, named after the volume, location index + 1 | the container | below |
| `AppleAPFSVolumeBSDClient` | the volume | match category `IOMediaBSDClient` |

A volume has the `IOMedia` properties (BSD Name `disk5s1`, `Whole` No, `Leaf` Yes,
`Content` and `Content Hint` 41504653-0000-11AA-AA11-00306543ECAC, `Size` of the whole
container) and these:

`FullName`, `UUID`, `VolGroupUUID`, `RoleValue` (`apfs_role`), `CaseSensitive`, `Sealed`
("No"), `Status` ("Online"), `IncompatibleFeatures` (the on-disk field), `FormattedBy` (the
string in the superblock), `Statistics`.

## P. What this study could not find out

- **Snapshots:** no documented tool takes one of a test volume as a normal user (G). Their
  bytes, deletion, mounting and reverting are not recorded.
- **Encryption:** the cipher, the key derivation and the bytes of a recovery key (J).
- **Seals, firmlinks:** their bytes (A-7, K.10).
- **Long runs of combining marks:** L.2 tried runs of 2 to 6. Whether macOS takes a name with more
  than 32 of them in a row, and what hash it gives it, is not known. Our reader lists such a name
  and does not look it up or make one.
- **A name that is there, spelled with more than 255 units:** L.4 and E tried long names that were
  new. Where the composed form of 255 units exists, our lookup also finds it by its decomposed form
  of 256 and above, and making that name gives `EEXIST`, not `ENAMETOOLONG`; nothing changes.
  R27 in `Tests/probes/REQUESTS.md` asks a Mac.
- **LZFSE blocks with the header `bvx1`:** no fixture has one, and Apple's published encoder writes
  `bvx2`. A file with one is not read (`ENOTSUP`).
- **Everything here is macOS 26.3**, not 26.5, on one Mac. Two parts depend on the machine: the
  16 KiB steps of K.2 match its page size, and the speeds of N.

## Q. newfs_apfs and fsck_apfs, on macOS 15

Measured by `Tools/apfs/probe-tools.sh` in CI on **macOS 15.8.3 (24H241)**, not on 26.3; both tools
are of version 2332.140.13.704.3. *high* unless noted.

### Q.1 newfs_apfs

- It prints nothing when it succeeds. A wrong use prints one line and its usage, and exits 64:
  `missing argument`, `unknown option '-Z'`, `invalid value for '-b'` (512, 5000), the same for
  `'-R'`, `unrecognized option 'bogus'` (`-o`), `quota must be larger than reserve`.
- 66: `unable to open /missing: No such file or directory`, `<directory>: Is a directory`, and with
  `-A` `<device> is not an APFS container`. 73: `unable to format volume inside <device>: No space
  left on device`; block 0 is then still zero, so it is written last.
- `-s`, `-q` and `-r` take bytes, also with a unit (`1g`). `-s` sets both the quota and the reserve.
- Block 0 is a copy of the superblock of checkpoint 2, with an `nx_counters` value of its own.
  `-C` leaves one checkpoint, xid 1.
- `nx_newest_mounted_version` is 2332140013704003 in checkpoint 2, and `nx_ephemeral_info[0]` is
  0x0000000400040001.
- Containers of 1, 2, 3, 4, 5 and 8 MiB are all formatted, and the kernel mounts them.
- Larger blocks: 64 MiB with `-b` 8192, 16384 and 65536 has 8 descriptor blocks, 52 data blocks and
  a limit of one node for each free queue. With 8192 that rules out the 142 records of a leaf that
  B.7 gives for 4096: a larger node has more.
- A volume with a reserve counts what it has against it at once: `sm_fs_reserve_alloc_count` is 5 in
  a new container. With 0 there `fsck_apfs` warns, and exits 0.
- `-D` gives the volume the UUID `61706673-7575-6964-RRRR-766F6C756D00` ("apfsuuid", the role,
  "volum"). `-D -R D` made the role 0x280, not the 0x40 that `diskutil` gives a Data volume (K.9);
  the numbers of the other letters are not known yet.
- `-o conformance` sets bit 0x2 of `apfs_readonly_compatible_features`, and the file-system tree has
  one record more.

### Q.2 fsck_apfs

- 64 with the usage: no device, an unknown option, `-l` without `-n` or `-q` (`Missing required
  option`), `-o` with `-n` or `-q` and `-y` with `-n` or `-l` (`Conflicting options`).
- 66: `error: unable to access /missing: No such file or directory`.
- `-f` and `-p`: `warning: option -f is not implemented, ignoring`, and it goes on.
- A device without a container: a dump of block 0, `error: Device does not contain a valid APFS
  container.`, `Container superblock is invalid.`, exit 8.
- `-q` ends with `** QUICKCHECK ONLY; FILESYSTEM CLEAN` and 0, or `DIRTY` and 3. It does not read the
  space manager or the trees of files.
- `-s` adds a table after `Verifying allocated space.` with the blocks of the container, the space
  manager, the object maps, the trees and the volumes.
- Containers of 1, 2 and 3 MiB: `error: device /dev/rdisk6 failed to open with error: Result too
  large`, exit 66, also for those of Apple's own `newfs_apfs`.
- **Exit 0 does not mean that nothing is wrong.** Some damage is a `warning:` that a repair puts
  right. The volume is then `found to be corrupt and needs to be repaired`, `** Performing deferred
  repairs.` follows, the container `appears to be OK`, and the exit code is 0: a wrong name hash, a
  stream or an extent that is counted more often than it is used, a mode without a type. A wrong
  count of the main free queue is a warning for the container.
- A link count that is too high is not noticed. The type of a directory record that no file can have
  is a warning, and the volume `appears to be OK`.
- `-g` prints `(S,"<format>",<number of arguments>)`, with `E` for what is invalid or corrupt, and
  each argument on a line; `-x` prints one property list for each message, with the type, number,
  format and arguments. Warnings and errors have type ERROR, number 0 and verbosity 1. The numbers are in
  `Commands/apfs_cmds/check/message.c`.

### Q.3 Where our tools differ on purpose

- `newfs_apfs` refuses with 69 what it cannot make as macOS does: encryption, `-F`, `-D`,
  `-o conformance`, and formatting one volume of a container again.
- `fsck_apfs` repairs nothing: `-y` checks, and damage is `cannot be repaired`. It does not dump
  block 0, and writes no log in `/var/log` unless `-E` names one.
- It exits as Apple's does, 0 included, for damage that Apple's calls repairable, and says so in the
  same words. It exits 8 where Apple's exits 0 for three kinds: a wrong link count (deleting one name
  would lose the file, or keep it for ever), a directory record with another type than its file, and
  an inode whose mode has no type, for which a repair can only guess.
- When it had to go back to an older checkpoint it says which one was lost (A-2). The exit code is
  Apple's.

### Q.4 The third run: other block sizes and the letters of `-R`

Same machine as Q.1. New containers, the checkpoint areas and the node limits of the two queues:

| Block | Size | Descriptor | Data | Volumes | Pool queue | Main queue |
|---|---|---|---|---|---|---|
| 8192 | 128 MiB | 8 | 124 | 1 | 1 | 3 |
| 8192 | 512 MiB | 8 | 304 | 1 | 1 | 8 |
| 8192 | 2 GiB | 12 | 1268 | 4 | 1 | 57 |
| 8192 | 5 GiB | 20 | 3148 | 10 | 1 | 143 |
| 16384 | 256 MiB | 8 | 52 | 1 | 1 | 1 |
| 16384 | 2 GiB | 8 | 1072 | 4 | 1 | 8 |
| 16384 | 5 GiB | 12 | 2720 | 10 | 1 | 36 |
| 65536 | 512 MiB | 8 | 52 | 1 | 1 | 1 |
| 65536 | 2 GiB | 8 | 148 | 4 | 1 | 1 |
| 65536 | 5 GiB | 8 | 988 | 10 | 1 | 3 |
| 65536 | 20 GiB | 12 | 10292 | 40 | 1 | 9 |

The node limits follow the number of blocks, not of bytes. One leaf counts for `(block - 112) / 28`
records, a record of the main queue for 32 blocks, from 262144 blocks on for 16 and from 1048576 on
for 8, a record of the pool queue for 8. That gives every row here and in B.7.

- **The table of a B-tree node with keys and values of fixed size** has
  `(block - 56) / (key + value + 4) * 4` bytes, rounded down to 8, in a root too: 448, 904, 1808 and
  7272 for an object map with the four block sizes, and 576, 1160, 2328 and 9352 for a free queue.
  Apple's `fsck_apfs` refused our 8192-byte container for a table of 896 bytes (`invalid
  btn_table_space`), and took longer ones.
- **The letters of `-R`** are not those of `diskutil`, and the case matters: `s` 0x1 (with feature
  0x10), `r` 0x4, `v` 0x8, `b` 0x10, `i` 0x20, `d` 0x40, `p` 0xc0, `h` 0x140, `k` 0x180, `S` 0x1c0,
  `D` 0x280. `a`, `e`, `n`, `o` and `u` are known but exit 73, `x` exits 77, and every other letter
  exits 64. What those six need is open; ours refuses them with 69.
- `newfs_apfs -A` on a container that is attached as a disk image fails with `unable to format volume
  inside /dev/disk6: Result too large` and 73.

### Q.5 What macOS says to our kernel's volumes, and two of its rules

`Tests/boot/apfswrite/macos.sh` in CI on **macOS 15.8.3**, run once. *high* for the verdicts,
*medium* for the rules.

- `fsck_apfs -n` exits 0 without a warning for the eight volumes that our kernel wrote: the root and
  the data volume, x86_64 and arm64, after the first start and after the power cut. macOS mounts the
  data volumes with the contents, holes, owners, flags, times and attributes that were written.
- **The time of the last read** moves when it is older than that of the last write, for a file and a
  folder. A file with a later one kept it, though it was from 2020 and the change time was new, and
  so did one of 25 hours ago. A second read moved nothing. A file whose two times are equal kept
  its own as well (a later run, same macOS): "older" is meant strictly, as Apple's reference says.
- **Setting `com.apple.ResourceFork` or `com.apple.decmpfs` on a compressed file** succeeds and
  decompresses it: the flag 0x20 is gone, the contents are the same, and the only attribute is then
  the one that was set.
- Not tried: removing `com.apple.decmpfs` from a compressed file with `XATTR_SHOWCOMPRESSION`. Our
  kernel refuses it (EPERM), because the size of the file is in that attribute.

### Q.6 The names of a file with several, and a container that is cut

`Tools/apfs/probe-tools.sh` and `Tests/probes/syscall/links` (R28) in CI on **macOS 15.8.3**, run
once each. *high* for what is listed, *medium* for the rules.

- **Each name has a number.** `getattrlist` by path gives as `ATTR_CMNEXT_LINKID`, and as the object
  number too, the inode's own number while a file has one name. With three names each has another
  one, in the order in which they were made: the sibling ids of section 9. `ATTR_CMN_FILEID` is the
  inode's in every case, and name and parent are those of the name that was asked for. When one
  name is left its number is the inode's again, though the sibling records stay (K.1).
- **`fsgetpath` of a link's number** gives the path of that link, and ENOENT once the name is gone.
  Of the inode's number it gives the name by which the file was reached last, and after that
  one is gone another: of two that were left, the one with the lower number.
- **`fsctl` with `APFSIOC_NEXT_LINK`** (`_IOWR('J', 10, uint64_t)`, in xnu's `vfs_fsevents.c`) gives an
  ordinary user EACCES, whatever the number. For root it goes from the inode's number to the link
  with the lowest, from each link to the next higher, and from the last to 0. A file with one name
  and a folder give 0 at once, also when that name has a sibling record from the time when there were
  more. The number of a link that is gone, and 0, give ENOENT.
- **A container of 64 MiB on a device of 32:** the mount fails with EILSEQ (92), read-only and for
  writing, and the kernel's log has the same number. With the whole device there the same mount of the
  same container gets further, to ENOENT: the device of the container is not that of a volume.
  `fsck_apfs -n` exits 8 after `warning: nx_block_count is 16384, while device block count is 8192`.
