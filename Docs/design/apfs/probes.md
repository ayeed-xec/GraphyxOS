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