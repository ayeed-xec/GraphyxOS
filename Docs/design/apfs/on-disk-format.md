<!-- SPDX-License-Identifier: BSD-2-Clause -->
<!-- Copyright (c) 2026 The GRAPHYX Authors -->

# APFS on-disk format

This is the on-disk format of the Apple File System, written in our own words
for the GRAPHYX clean-room implementation. It goes structure by structure and
gives each field's offset, size, type and rules.

## Basis and conventions

**Primary source.** This document is based on the *Apple File System Reference*
(called "AFSR" below), the revision dated **2020-06-22**. That date is in its
footer, and the newest entry in its Revision History (p. 179) also reads
2020-06-22. We downloaded it on 2026-12-20 from
<https://developer.apple.com/support/downloads/Apple-File-System-Reference.pdf>.
The server reported `Last-Modified: Fri, 30 Jan 2026`, a size of 532,193 bytes
and SHA-256 `74c3db58…aea79cc`. The PDF metadata gives a creation date of
2020-06-23. The 2026 re-upload therefore did not change the content: the
reference still describes macOS 11 era features and nothing newer. We read all
181 pages. Page numbers given as "p. N" are the numbers printed on the pages.

**Our own observations.** The reference leaves some fields silent or gets them
wrong. Where we could check one, we checked it against a container made by
Apple's own tools on this machine. These observations are labelled
**OBSERVED-26.3**. The setup:

- macOS 26.3, build 25D125.
- The container was made with `hdiutil create -size 40m -fs APFS -layout NONE`.
  Its volume records `newfs_apfs (2632.80.1.0.1)` as its formatter.
- We read the raw image with our own Python and C scripts, kept in the
  scratchpad, not in the repo.

We disassembled no binaries. These observations come from macOS 26.3, not
26.5, so they must be repeated on 26.5 (see test-plan.md).

**What this document contains.** No GPL-licensed sources were used here. Every
fact comes from the AFSR or from OBSERVED-26.3, so nothing in this file is
"GPL-observed". Field tables and offsets are ours. We computed the offsets with
a C program built from our own declarations, using the packing attributes the
AFSR states. The space-manager size we computed (2520 bytes) matches the
`sm_struct_size` that Apple's tools wrote to disk, which cross-checks that
layout.

**Markers used in this document:**

- **SPEC-SILENT:** the reference does not define this.
- **AMBIGUOUS:** the reference contradicts itself, or reads two ways.
- **ERRATUM:** the reference is visibly wrong. Each erratum names the evidence
  against it.
- **UNVERIFIED-memory:** a statement from prior knowledge that we have not
  checked against a source.

**General rules (AFSR p. 7–10):**

- All integers are little-endian.
- Container-layer structures are padded so that 64-bit fields are naturally
  aligned.
- File-system records are packed, usually with `__attribute__((packed))`.
- Objects are never modified in place. Every modification is written to a new
  location.
- When writing an object, zero-fill the unused part of its block. Later
  versions of the format append fields, and a zero value marks a field as not
  in use (p. 10).
- Fields documented as "Reserved" or "pad": write 0 when creating, and keep
  the existing value when modifying (this rule recurs throughout the AFSR).

Basic types (p. 9–12):

| Type | Size | Meaning |
|---|---|---|
| `paddr_t` | 8, signed | Physical block address. Negative values are invalid. It is signed to match IOKit. |
| `prange_t` | 16 | Start `paddr_t` at offset 0, then block count `u64` at offset 8. |
| `uuid_t` | 16 | Raw bytes. |
| `oid_t` | 8 | Object id. For a physical object it is the block address. For an ephemeral or virtual object it is a number. |
| `xid_t` | 8 | Transaction id. 0 is never valid on disk. Values increase monotonically, are never reused, and running out is a fatal error. |

Timestamps throughout the format are `u64` nanoseconds since 1970-01-01 UTC,
ignoring leap seconds (for example p. 53 and p. 75).

---

## 1. Object header and object types

### 1.1 `obj_phys_t` (32 bytes; AFSR p. 10–11)

| Off | Size | Field | Rule |
|---|---|---|---|
| 0 | 8 | `o_cksum` | Fletcher-64 checksum of the object (§17). `MAX_CKSUM_SIZE` = 8. |
| 8 | 8 | `o_oid` | Object id. |
| 16 | 8 | `o_xid` | The last transaction that modified the object. |
| 24 | 4 | `o_type` | Low 16 bits hold the type. High 16 bits hold flags. |
| 28 | 4 | `o_subtype` | What the structure holds; for example, a B-tree's record kind. |

Object ids are unique within a storage class across the whole container. A
virtual object and a physical object may share an id (p. 10). A new ephemeral
or virtual id comes from `nx_next_oid` and must increase monotonically. Apple
draws both kinds of id from that one counter, but the AFSR says this is not
required (p. 12).

Reserved ids (p. 12–13):

| Constant | Value | Meaning |
|---|---|---|
| `OID_INVALID` | 0 | No object. |
| `OID_NX_SUPERBLOCK` | 1 | The container superblock's ephemeral id. |
| `OID_RESERVED_COUNT` | 1024 | Ids below 1024 are reserved by Apple. |

OBSERVED-26.3: the first id allocated was 1024, the space manager.

### 1.2 Type masks (p. 13–14)

| Mask | Value |
|---|---|
| `OBJECT_TYPE_MASK` | `0x0000ffff` |
| `OBJECT_TYPE_FLAGS_MASK` | `0xffff0000` |
| `OBJ_STORAGETYPE_MASK` | `0xc0000000` |
| `OBJECT_TYPE_FLAGS_DEFINED_MASK` | `0xf8000000` |

### 1.3 Object types (p. 14–19)

| Value | Name | Notes |
|---|---|---|
| 0x00 | `INVALID` | As a subtype it means "none". |
| 0x01 | `NX_SUPERBLOCK` | `nx_superblock_t` |
| 0x02 | `BTREE` | B-tree root node. |
| 0x03 | `BTREE_NODE` | Non-root B-tree node. |
| 0x05 | `SPACEMAN` | `spaceman_phys_t` |
| 0x06 | `SPACEMAN_CAB` | `cib_addr_block_t` |
| 0x07 | `SPACEMAN_CIB` | `chunk_info_block_t` |
| 0x08 | `SPACEMAN_BITMAP` | Free-space bitmap. Stored without a header. |
| 0x09 | `SPACEMAN_FREE_QUEUE` | Subtype only. Tree from `spaceman_free_queue_key_t` to a u64 count. |
| 0x0a | `EXTENT_LIST_TREE` | Subtype only. Tree from `paddr_t` to `prange_t`. |
| 0x0b | `OMAP` | As a type, `omap_phys_t`. As a subtype, an omap tree. |
| 0x0c | `CHECKPOINT_MAP` | `checkpoint_map_phys_t` |
| 0x0d | `FS` | `apfs_superblock_t` |
| 0x0e | `FSTREE` | Subtype only. File-system records. |
| 0x0f | `BLOCKREFTREE` | Subtype only. Extent-reference tree. |
| 0x10 | `SNAPMETATREE` | Subtype only. Snapshot metadata tree. |
| 0x11 | `NX_REAPER` | `nx_reaper_phys_t` |
| 0x12 | `NX_REAP_LIST` | `nx_reap_list_phys_t` |
| 0x13 | `OMAP_SNAPSHOT` | Subtype only. Tree from `xid_t` to `omap_snapshot_t`. |
| 0x14 | `EFI_JUMPSTART` | `nx_efi_jumpstart_t` |
| 0x15 | `FUSION_MIDDLE_TREE` | Subtype only. |
| 0x16 | `NX_FUSION_WBC` | `fusion_wbc_phys_t` |
| 0x17 | `NX_FUSION_WBC_LIST` | `fusion_wbc_list_phys_t` |
| 0x18 | `ER_STATE` | `er_state_phys_t` |
| 0x19 | `GBITMAP` | `gbitmap_phys_t` |
| 0x1a | `GBITMAP_TREE` | Subtype only. Tree from u64 to u64. |
| 0x1b | `GBITMAP_BLOCK` | `gbitmap_block_phys_t` |
| 0x1c | `ER_RECOVERY_BLOCK` | `er_recovery_block_phys_t` |
| 0x1d | `SNAP_META_EXT` | `snap_meta_ext_obj_phys_t` |
| 0x1e | `INTEGRITY_META` | `integrity_meta_phys_t` |
| 0x1f | `FEXT_TREE` | Subtype only. Sealed-volume file extents. |
| 0x20 | `RESERVED_20` | Reserved. |
| 0xff | `TEST` | Must never appear on disk. Non-Apple code may use it in tests. |
| `'keys'` | `CONTAINER_KEYBAG` | `media_keybag_t` |
| `'recs'` | `VOLUME_KEYBAG` | `media_keybag_t` |
| `'mkey'` | `MEDIA_KEYBAG` | `media_keybag_t` |

**AMBIGUOUS:** the three keybag types are C multi-character constants. Their
32-bit values depend on the compiler, and they collide with the "low 16 bits
are the type" rule. SPEC-SILENT on how the byte order lands on disk. The
encrypted test images must settle it (see test-plan.md).

### 1.4 Object type flags (p. 20–21)

| Value | Name | Meaning |
|---|---|---|
| `0x00000000` | `OBJ_VIRTUAL` | Neither storage bit is set. Look the object up through an object map. |
| `0x80000000` | `OBJ_EPHEMERAL` | Kept in memory and saved in each checkpoint. |
| `0x40000000` | `OBJ_PHYSICAL` | The id is the block address. |
| `0x20000000` | `OBJ_NOHEADER` | No `obj_phys_t`. Used by space-manager bitmaps, for example. |
| `0x10000000` | `OBJ_ENCRYPTED` | |
| `0x08000000` | `OBJ_NONPERSISTENT` | Must never appear on disk. Non-Apple code may use `NONPERSISTENT\|EPHEMERAL` for runtime-only objects. |

Rule: setting both `EPHEMERAL` and `PHYSICAL` is invalid.

OBSERVED-26.3 storage classes:

- Physical: the omap, the omap trees, the extent-reference tree, the
  snapshot-metadata tree and the CIBs, all type `0x4000xxxx`.
- Ephemeral: the space manager, the reaper and the free-queue trees, all
  `0x8000xxxx`.
- Virtual: the volume superblock and the root FS tree.

---

## 2. EFI jumpstart and partition type (AFSR p. 22–25)

`nx_efi_jumpstart_t` is a physical object at the address in `nx_efi_jumpstart`.

| Off | Size | Field | Rule |
|---|---|---|---|
| 0 | 32 | `nej_o` | Header, checksummed. |
| 32 | 4 | `nej_magic` | `'RDSJ'`, which appears as "JSDR" in a hex dump. |
| 36 | 4 | `nej_version` | Always 1. |
| 40 | 4 | `nej_efi_file_len` | Driver length in bytes. |
| 44 | 4 | `nej_num_extents` | Number of extents that follow. |
| 48 | 128 | `nej_reserved[16]` | u64 values. Write 0, keep existing values. |
| 176 | 16×n | `nej_rec_extents[]` | `prange_t`. Concatenate the extents in order to get the driver. |

The GPT partition type GUID for an APFS container is
`7C3457EF-0000-11AA-AA11-00306543ECAC`.

**SPEC-SILENT:** how a driver longer than one block of extents is handled. The
array must fit in the jumpstart block. **SPEC-SILENT:** whether the driver's
last block is padded.

OBSERVED-26.3: `nx_efi_jumpstart` was 0 on the `hdiutil` image, so a
non-bootable container does not need a jumpstart.

**ERRATUM (minor):** the sample code on p. 23 compares a whole 8-byte array
with `==` and passes `&superblock` rather than the block itself. Treat it as
pseudocode.

---

## 3. Container superblock `nx_superblock_t` (AFSR p. 26–39)

Magic: `NX_MAGIC` = `'BSXN'`, stored as the bytes "NXSB". Size: 1408 bytes,
with 64-bit alignment throughout. OBSERVED-26.3: block 0 matches this layout.

| Off | Size | Field | Rule / meaning |
|---|---|---|---|
| 0 | 32 | `nx_o` | Type `NX_SUPERBLOCK\|EPHEMERAL`, oid 1. OBSERVED-26.3: `0x80000001`. |
| 32 | 4 | `nx_magic` | `'BSXN'` |
| 36 | 4 | `nx_block_size` | 4096 to 65536. It may be a multiple of the device sector size. |
| 40 | 8 | `nx_block_count` | Total logical blocks. |
| 48 | 8 | `nx_features` | Optional features. Unknown bits are ignored. |
| 56 | 8 | `nx_readonly_compatible_features` | Unknown bit set: mount read-only. |
| 64 | 8 | `nx_incompatible_features` | Unknown bit set: refuse to mount. |
| 72 | 16 | `nx_uuid` | Container UUID. It is also the key that wraps the container keybag (§13). |
| 88 | 8 | `nx_next_oid` | Next ephemeral or virtual oid. |
| 96 | 8 | `nx_next_xid` | Next xid. |
| 104 | 4 | `nx_xp_desc_blocks` | Size of the descriptor area. Bit 31 set means the area is not contiguous. |
| 108 | 4 | `nx_xp_data_blocks` | Size of the data area. Bit 31 means the same. |
| 112 | 8 | `nx_xp_desc_base` | If contiguous, the first block. Otherwise the physical oid of a tree mapping block offset to `prange_t`. |
| 120 | 8 | `nx_xp_data_base` | Same rule, for the data area. |
| 128 | 4 | `nx_xp_desc_next` | Next free index in the descriptor ring. |
| 132 | 4 | `nx_xp_data_next` | Next free index in the data ring. |
| 136 | 4 | `nx_xp_desc_index` | First descriptor block of this checkpoint. |
| 140 | 4 | `nx_xp_desc_len` | Descriptor blocks in this checkpoint, superblock included. |
| 144 | 4 | `nx_xp_data_index` | First data block of this checkpoint. |
| 148 | 4 | `nx_xp_data_len` | Data blocks in this checkpoint. |
| 152 | 8 | `nx_spaceman_oid` | Ephemeral. |
| 160 | 8 | `nx_omap_oid` | Physical. The container object map. |
| 168 | 8 | `nx_reaper_oid` | Ephemeral. |
| 176 | 4 | `nx_test_type` | Always 0 on disk. |
| 180 | 4 | `nx_max_file_systems` | ceil(container size ÷ 512 MiB), capped at 100. |
| 184 | 800 | `nx_fs_oid[100]` | Virtual oids of the volume superblocks. |
| 984 | 256 | `nx_counters[32]` | Debug counters: index 0 counts checksums set, index 1 counts checksum failures. |
| 1240 | 16 | `nx_blocked_out_prange` | Range the allocator must avoid while shrinking. A count of 0 means none. |
| 1256 | 8 | `nx_evict_mapping_tree_oid` | Physical. Tree from `paddr_t` to `evict_mapping_val_t`, used only while shrinking. |
| 1264 | 8 | `nx_flags` | Container flags (§3.1). |
| 1272 | 8 | `nx_efi_jumpstart` | Physical address of the jumpstart. |
| 1280 | 16 | `nx_fusion_uuid` | 0 when not Fusion. The low 127 bits are shared by both devices. The top bit is 1 on the main (SSD) device and 0 on tier 2. |
| 1296 | 16 | `nx_keylocker` | `prange_t` of the container keybag. |
| 1312 | 32 | `nx_ephemeral_info[4]` | See below. |
| 1344 | 8 | `nx_test_oid` | Always 0 on disk. |
| 1352 | 8 | `nx_fusion_mt_oid` | Physical. Fusion middle tree, or 0. |
| 1360 | 8 | `nx_fusion_wbc_oid` | Ephemeral. Fusion write-back cache state, or 0. |
| 1368 | 16 | `nx_fusion_wbc` | `prange_t` of the write-back cache area. |
| 1384 | 8 | `nx_newest_mounted_version` | Written by Apple only. Other implementations must not change it. |
| 1392 | 16 | `nx_mkb_locker` | `prange_t`, the wrapped media key. |

**`nx_ephemeral_info[0]` (p. 34).** The value is built from three parts:

- bits 32–63: `min_block_count`. This is 8 (`NX_EPH_MIN_BLOCK_COUNT`) when the
  container is larger than 128 MiB. Otherwise it is the main free queue's
  `sfq_tree_node_limit`.
- bits 16–31: `NX_MAX_FILE_SYSTEM_EPH_STRUCTS` (4).
- bits 0–15: `NX_EPH_INFO_VERSION_1` (1).

OBSERVED-26.3: the value was `0x0000000300040001` on the 40 MiB image, with
`sm_fq[SFQ_MAIN].sfq_tree_node_limit` = 3. This confirms the rule. Entries
[1..3] are **SPEC-SILENT** and were observed as 0.

`NX_TX_MIN_CHECKPOINT_COUNT` = 4: the data area must hold at least four
checkpoints. **SPEC-SILENT:** the exact formula Apple uses to size the
checkpoint areas. OBSERVED-26.3 on a 10240-block container:

- descriptor area: 8 blocks at block 1;
- data area: 124 blocks at block 9.

**`nx_newest_mounted_version`.** The AFSR describes it as a fixed-point
decimal, `aaaaaaa.bbb.ccc.ddd.eee`. OBSERVED-26.3: the decimal value
2632080001000001 corresponds to `2632.80.1.0.1`, the same version string the
volume records for `newfs_apfs`.

**Fields of non-checkpoint copies.** In a superblock that is not part of a
checkpoint (block 0 is the example), the `nx_xp_*_next/index/len` fields are
meaningless. Write 0 in them (p. 31).

**ERRATUM.** The text for `nx_incompatible_features` (p. 29) says "read-only
feature". The intended meaning is an incompatible feature.

**AMBIGUOUS.** The documented layout of `nx_fs_oid` matches the disk, but the
AFSR's sentence that those objects "are all `OBJECT_TYPE_BTREE` / `FSTREE`"
(p. 32) is wrong. They are `apfs_superblock_t` objects of type `FS`.
OBSERVED-26.3: the type at that oid is `0x0000000d`.

### 3.1 Container flags, features and sizes (p. 36–39)

**`nx_flags`:**

| Value | Name | Rule |
|---|---|---|
| 0x1 | `NX_RESERVED_1` | Do not set it, but keep it if present. |
| 0x2 | `NX_RESERVED_2` | Do not set it. Keep it while reading, and clear it when modifying the container. |
| 0x4 | `NX_CRYPTO_SW` | Software crypto: every file extent's `crypto_id` is `CRYPTO_SW_ID`. A container with no volumes never has this flag. For a new volume, consult the I/O Registry. |

**`nx_features`:**

| Value | Name | Meaning |
|---|---|---|
| 0x1 | `NX_FEATURE_DEFRAG` | |
| 0x2 | `NX_FEATURE_LCFD` | Low-capacity Fusion Drive. |

The supported mask is `0x3`.

**`nx_readonly_compatible_features`:** none are defined. The mask is 0.

**`nx_incompatible_features`:**

| Value | Name | Meaning |
|---|---|---|
| 0x1 | `VERSION1` | macOS 10.12 prerelease format. Not described by the AFSR; refuse it. |
| 0x2 | `VERSION2` | The current format. |
| 0x100 | `FUSION` | |

The supported mask is `0x102`. OBSERVED-26.3: 26.3 writes exactly `0x2`.

**Sizes:**

| Constant | Value |
|---|---|
| Minimum block size | 4096 |
| Default block size | 4096 |
| Maximum block size | 65536 (B-tree offsets are 16-bit) |
| Minimum container size | 1 MiB (1048576 bytes) |

**Counters:** `NX_NUM_COUNTERS` = 32.

`evict_mapping_val_t` (packed, 16 bytes) holds `dst_paddr` (`paddr_t`) and
`len` (u64 blocks).

---

## 4. Checkpoints (AFSR p. 26–27, 40–42)

### 4.1 `checkpoint_mapping_t` (40 bytes)

| Off | Size | Field | Rule |
|---|---|---|---|
| 0 | 4 | `cpm_type` | Same meaning as `o_type`. |
| 4 | 4 | `cpm_subtype` | |
| 8 | 4 | `cpm_size` | Object size in bytes. |
| 12 | 4 | `cpm_pad` | 0. |
| 16 | 8 | `cpm_fs_oid` | Virtual oid of the owning volume. **SPEC-SILENT:** what value is used for container-level objects. UNVERIFIED-memory: 0. |
| 24 | 8 | `cpm_oid` | Ephemeral oid. |
| 32 | 8 | `cpm_paddr` | Address inside the data area. **ERRATUM:** declared as `oid_t`, but it is an address. |

### 4.2 `checkpoint_map_phys_t`

| Off | Size | Field | Rule |
|---|---|---|---|
| 0 | 32 | `cpm_o` | Type `CHECKPOINT_MAP\|PHYSICAL`. OBSERVED-26.3: `0x4000000c`, with oid equal to its block number. |
| 32 | 4 | `cpm_flags` | `CHECKPOINT_MAP_LAST` (0x1) marks the last map block of a checkpoint. |
| 36 | 4 | `cpm_count` | Number of entries. |
| 40 | 40×n | `cpm_map[]` | Entries. At 4 KiB this gives (4096−40)/40 = 101 per block (our arithmetic). |

### 4.3 Areas and mount selection

The descriptor area and the data area are each a ring buffer, stored either as
a contiguous range or through a fragment tree (§3).

A checkpoint consists of:

- one or more map blocks, stored contiguously in the descriptor ring with the
  last one flagged `CHECKPOINT_MAP_LAST`;
- the superblock that follows them;
- the ephemeral objects in the data ring that the map blocks point to.

Mount procedure (p. 26):

1. Read block 0 and use it only to find the descriptor area.
2. Scan every descriptor block.
3. Pick the superblock with the highest `o_xid` that has a valid magic and a
   valid checksum.
4. Walk back from it, wrapping around the ring, to collect its
   `nx_xp_desc_len` blocks.
5. Load its ephemeral objects. If any of them is malformed, the whole
   checkpoint is invalid; fall back to the next-older superblock.

OBSERVED-26.3: right after `newfs`, the descriptor ring held:

| Block | Contents |
|---|---|
| 1 | Map, xid 1 |
| 2 | Superblock, xid 1 |
| 3 | Map, xid 2 |
| 4 | Superblock, xid 2 |

with `desc_next` = 4, `desc_index` = 2 and `desc_len` = 2. Block 0 was the
xid 2 copy.

Gaps in the spec:

- **SPEC-SILENT:** whether the ephemeral objects listed by the map must be
  contiguous in the data ring, and how an object larger than a block is laid
  out across the ring's wrap point.
- **SPEC-SILENT:** how a writer chooses the order of the map blocks and the
  superblock. The AFSR implies map blocks come first and the superblock last.
- **AMBIGUOUS:** "largest transaction identifier" does not say whether
  `nx_next_xid` must also be checked for consistency.

---

## 5. Object map (AFSR p. 44–50)

**Lookup** (p. 44). Volume-internal objects are found through the volume's
omap; everything else goes through the container's omap. To find a virtual
object, take the entry with matching `ok_oid` and the greatest `ok_xid` that is
≤ the requested xid.

**Tree shape.** Omap B-trees are sorted by oid, then by xid (p. 123).

### 5.1 `omap_phys_t` (88 bytes)

| Off | Size | Field | Rule |
|---|---|---|---|
| 0 | 32 | `om_o` | OBSERVED-26.3: `0x4000000b` (physical). |
| 32 | 4 | `om_flags` | See below. |
| 36 | 4 | `om_snap_count` | |
| 40 | 4 | `om_tree_type` | OBSERVED-26.3: `0x40000002` (physical B-tree). |
| 44 | 4 | `om_snapshot_tree_type` | OBSERVED-26.3: `0x40000002`. |
| 48 | 8 | `om_tree_oid` | **ERRATUM:** the AFSR calls this a "virtual" oid. OBSERVED-26.3 shows it physical (the type field says so, and the oid equals the block address). |
| 56 | 8 | `om_snapshot_tree_oid` | Same erratum. It is 0 when there are no snapshots. |
| 64 | 8 | `om_most_recent_snap` | xid. |
| 72 | 8 | `om_pending_revert_min` | xid. |
| 80 | 8 | `om_pending_revert_max` | xid. |

**`om_flags`:**

| Value | Name | Rule |
|---|---|---|
| 0x1 | `OMAP_MANUALLY_MANAGED` | No snapshots. Must be set on the container omap and must not be set on a volume omap. OBSERVED-26.3: container omap 0x1, volume omap 0x0. |
| 0x2 | `OMAP_ENCRYPTING` | Encryption in progress. |
| 0x4 | `OMAP_DECRYPTING` | Decryption in progress. |
| 0x8 | `OMAP_KEYROLLING` | Key change in progress. |
| 0x10 | `OMAP_CRYPTO_GENERATION` | Toggled whenever the encryption configuration changes. |

The valid mask is `0x1f`. `OMAP_MAX_SNAP_COUNT` is `UINT32_MAX`.

### 5.2 Keys and values

**`omap_key_t`** (16 bytes):

| Off | Size | Field |
|---|---|---|
| 0 | 8 | `ok_oid` |
| 8 | 8 | `ok_xid` |

**`omap_val_t`** (16 bytes):

| Off | Size | Field | Rule |
|---|---|---|---|
| 0 | 4 | `ov_flags` | See below. |
| 4 | 4 | `ov_size` | Bytes. A multiple of the block size, at least one block. |
| 8 | 8 | `ov_paddr` | |

**`ov_flags`:**

| Value | Name | Meaning |
|---|---|---|
| 0x1 | `DELETED` | Placeholder for a deleted object. |
| 0x2 | `SAVED` | Used only with a manually managed omap, and never used by Apple. |
| 0x4 | `ENCRYPTED` | |
| 0x8 | `NOHEADER` | |
| 0x10 | `CRYPTO_GENERATION` | If it differs from the omap's flag, decrypt the object with the old configuration. |

OBSERVED-26.3: omap trees use `bt_flags` = `0x12` (`SEQUENTIAL_INSERT` |
`PHYSICAL`), 16-byte keys and 16-byte values, and leaf nodes flagged
`ROOT|LEAF|FIXED_KV_SIZE`.

**`omap_snapshot_t`** (16 bytes) is the value in the snapshot tree. The key is
the snapshot's xid.

| Off | Size | Field | Rule |
|---|---|---|---|
| 0 | 4 | `oms_flags` | `OMAP_SNAPSHOT_DELETED` 0x1, `OMAP_SNAPSHOT_REVERTED` 0x2. |
| 4 | 4 | `oms_pad` | |
| 8 | 8 | `oms_oid` | Reserved, write 0. |

Omap reaper phases: `OMAP_REAP_PHASE_MAP_TREE` = 1,
`OMAP_REAP_PHASE_SNAPSHOT_TREE` = 2.

**SPEC-SILENT:** the semantics of revert (`om_pending_revert_*`) and the
procedure for deleting a snapshot from the omap. Only the cleanup-state
structure is given (§15).

---

## 6. B-trees (AFSR p. 122–134)

All trees use one node layout. Nodes have no parent or sibling pointers;
values live in the leaves, which makes these B+ trees; index-node values are
child oids.

### 6.1 `btree_node_phys_t` (56-byte header, then `btn_data`)

| Off | Size | Field | Rule |
|---|---|---|---|
| 0 | 32 | `btn_o` | Root: `BTREE`. Others: `BTREE_NODE`. All zero if `BTNODE_NOHEADER`. |
| 32 | 2 | `btn_flags` | Node flags (below). |
| 34 | 2 | `btn_level` | 0 for a leaf. Tree height = root level + 1. |
| 36 | 4 | `btn_nkeys` | Keys in this node. |
| 40 | 4 | `btn_table_space` | `nloc_t`. TOC offset and length, relative to the start of `btn_data`. |
| 44 | 4 | `btn_free_space` | `nloc_t`. Shared free space, offset from the start of the key area. |
| 48 | 4 | `btn_key_free_list` | `nloc_t`. Head offset from the key area start; `len` is the total free. |
| 52 | 4 | `btn_val_free_list` | `nloc_t`. Head offset counted back from the value area end; `len` is the total free. |
| 56 | … | `btn_data` | TOC, then keys, then free space, then values, then `btree_info_t` in a root node. |

**Regions.** All offsets are relative to the start of `btn_data` (byte 56):

- The TOC begins at `btn_table_space.off` and is `btn_table_space.len` bytes
  long.
- The key area begins where the TOC ends. A key at `k.off` sits at
  `56 + table_space.off + table_space.len + k.off`.
- The value area ends at the end of the node; in a root node it ends at
  `node_size − 40`, because `btree_info_t` takes the last 40 bytes. A value at
  `v.off` starts at `value_area_end − v.off`.

**Free lists.** Each free chunk begins with an `nloc_t`: `len` is the chunk's
size and `off` points to the next chunk. `BTOFF_INVALID` (0xffff) ends the
list.

**Alignment.** Keys and values are padded to 8 bytes unless
`BTREE_KV_NONALIGNED` is set. The TOC records the length without padding.

**TOC growth.** It grows or shrinks in steps of `BTREE_TOC_ENTRY_INCREMENT` (8)
entries, and at most `BTREE_TOC_ENTRY_MAX_UNUSED` (16) entries are left unused.
The AFSR says these are Apple's choices, not rules (p. 131). When the TOC
grows, the key area is moved, and key offsets stay valid because they are
relative to the key area.

**Fixed-size TOC.** With `FIXED_KV_SIZE`, Apple allocates the full TOC up
front. OBSERVED-26.3: the omap root leaf's `table_space` was (0, 448), which
is 112 `kvoff_t` entries.

**Key order** (p. 123):

- Omap trees: oid, then xid.
- Free-queue trees: xid, then paddr.
- FS trees: the rules in §8.1.

**SPEC-SILENT:** the order of the snapshot-metadata tree (FS rules,
presumably), the extent-reference tree (FS rules on paddr), the fext tree
(`private_id`, then `logical_addr`, presumably), and the Fusion and gbitmap
trees (u64). For each of these, the order must be confirmed on images.

### 6.2 TOC entry types

| Type | Size | Layout |
|---|---|---|
| `nloc_t` | 4 | `off` u16 at offset 0, `len` u16 at offset 2. |
| `kvloc_t` | 8 | `k` (`nloc_t`) at offset 0, `v` (`nloc_t`) at offset 4. Used when the node is not fixed-size. |
| `kvoff_t` | 4 | `k` u16 at offset 0, `v` u16 at offset 2. Used with `BTNODE_FIXED_KV_SIZE`; lengths come from `btree_info`. |

A *ghost* is a TOC entry whose value offset is `BTOFF_INVALID`. Ghosts are
allowed only with `BTREE_ALLOW_GHOSTS`. In free queues a ghost means a
one-block extent.

### 6.3 `btree_info_t` (40 bytes, at the end of the root node only)

| Off (in info) | Size | Field | Rule |
|---|---|---|---|
| 0 | 4 | `bt_flags` | Tree flags (below). |
| 4 | 4 | `bt_node_size` | All nodes in the tree share this size. Default 4096. |
| 8 | 4 | `bt_key_size` | 0 means variable. If 0, no node may be `FIXED_KV_SIZE`. |
| 12 | 4 | `bt_val_size` | 0 means variable. Leaves are then not fixed, but index nodes still are, because their values are oids. |
| 16 | 4 | `bt_longest_key` | Longest key ever stored. |
| 20 | 4 | `bt_longest_val` | Longest value ever stored. |
| 24 | 8 | `bt_key_count` | Keys in the whole tree. |
| 32 | 8 | `bt_node_count` | Nodes in the whole tree. |

The first 16 bytes form `btree_info_fixed_t`, the part that never changes.

**Tree flags (`bt_flags`):**

| Value | Name | Meaning |
|---|---|---|
| 0x1 | `UINT64_KEYS` | Hint: keys compare as u64. |
| 0x2 | `SEQUENTIAL_INSERT` | Hint: append new nodes rather than split, which keeps nodes nearly full. |
| 0x4 | `ALLOW_GHOSTS` | Ghost entries allowed. |
| 0x8 | `EPHEMERAL` | Children are ephemeral oids. Excludes `PHYSICAL`. |
| 0x10 | `PHYSICAL` | Children are physical oids. With neither flag set, children are virtual. |
| 0x20 | `NONPERSISTENT` | Needs `EPHEMERAL`. In memory only. |
| 0x40 | `KV_NONALIGNED` | Keys and values are not padded to 8 bytes. |
| 0x80 | `HASHED` | Index values are `btn_index_node_val_t`. |
| 0x100 | `NOHEADER` | Nodes have no `obj_phys_t`. |

**Node flags (`btn_flags`):**

| Value | Name | Meaning |
|---|---|---|
| 0x1 | `ROOT` | |
| 0x2 | `LEAF` | |
| 0x4 | `FIXED_KV_SIZE` | Required when both keys and values are fixed size. |
| 0x8 | `HASHED` | |
| 0x10 | `NOHEADER` | |
| 0x8000 | `CHECK_KOFF_INVAL` | In memory only, never on disk. |

Rules:

- A tree with a single node has `ROOT|LEAF` set and type `BTREE`.
- Any other leaf has type `BTREE_NODE` and must not have `ROOT` set.

**Inconsistency over hashed trees.**

- On p. 131, `BTREE_HASHED` means "all nodes have `BTNODE_HASHED`".
- On p. 150, `BTNODE_HASHED` is on the non-root nodes, and `BTREE_HASHED` is
  on the root.

**AMBIGUOUS:** whether the root node itself carries `BTNODE_HASHED`. A
validator should accept either.

OBSERVED-26.3 tree configurations:

| Tree | `bt_flags` | Meaning | Key / value size |
|---|---|---|---|
| Root FS tree | `0x42` | `SEQUENTIAL_INSERT\|KV_NONALIGNED` | variable / variable |
| Extent-reference tree | `0x52` | `SEQUENTIAL_INSERT\|PHYSICAL\|KV_NONALIGNED` | variable / variable |
| Snapshot-metadata tree | `0x52` | as above | variable / variable |
| Omap tree | `0x12` | `SEQUENTIAL_INSERT\|PHYSICAL` | 16 / 16 |

### 6.4 `btn_index_node_val_t` (hashed trees; 72 bytes)

| Off | Size | Field | Rule |
|---|---|---|---|
| 0 | 8 | `binv_child_oid` | |
| 8 | 64 | `binv_child_hash` | Hash of the entire child node object, using `im_hash_type`. Bytes past the hash length are padding: zero when new, kept when modifying. |

`BTREE_NODE_HASH_SIZE_MAX` = 64.

**SPEC-SILENT:** what "the entire child node object" means when the node has
no header: whether the hash covers the full `bt_node_size` bytes, and whether
anything is excluded.

### 6.5 Size limits

`BTREE_NODE_MIN_ENTRY_COUNT` = 4: an index node must hold at least four
entries. The AFSR gives the maximum key size as a formula (p. 133):

    max_key = ((node_size − 56 − 40 − 8×8) ÷ 4) − 8

For a 4096-byte node this is 976 bytes (our arithmetic).

The FS record limits are tighter:

| Constant | Value |
|---|---|
| `JOBJ_MAX_KEY_SIZE` | 832 |
| `JOBJ_MAX_VALUE_SIZE` | 3808 |

(p. 98.)

---

## 7. Volume superblock `apfs_superblock_t` (AFSR p. 51–70)

Magic: `APFS_MAGIC` = `'BSPA'`, stored as the bytes "APSB". Size: 1056 bytes.
Virtual object of type `FS`, found through the container omap.

| Off | Size | Field | Rule |
|---|---|---|---|
| 0 | 32 | `apfs_o` | OBSERVED-26.3: type `0x0000000d`. |
| 32 | 4 | `apfs_magic` | |
| 36 | 4 | `apfs_fs_index` | Index into `nx_fs_oid`. Unreliable during volume deletion. |
| 40 | 8 | `apfs_features` | Optional features. |
| 48 | 8 | `apfs_readonly_compatible_features` | None defined. Unknown bit: mount read-only. |
| 56 | 8 | `apfs_incompatible_features` | Unknown bit: refuse to mount. |
| 64 | 8 | `apfs_unmount_time` | ns. |
| 72 | 8 | `apfs_fs_reserve_block_count` | Blocks guaranteed to this volume. |
| 80 | 8 | `apfs_fs_quota_block_count` | Maximum blocks for this volume. |
| 88 | 8 | `apfs_fs_alloc_count` | Blocks currently allocated. |
| 96 | 20 | `apfs_meta_crypto` | `wrapped_meta_crypto_state_t` (§13.3). |
| 116 | 4 | `apfs_root_tree_type` | Typically `VIRTUAL\|BTREE` (subtype `FSTREE`). OBSERVED-26.3: `0x2`. |
| 120 | 4 | `apfs_extentref_tree_type` | Typically `PHYSICAL\|BTREE` (subtype `BLOCKREFTREE`). |
| 124 | 4 | `apfs_snap_meta_tree_type` | `PHYSICAL\|BTREE`. **ERRATUM:** the AFSR says the subtype is `BLOCKREF`. OBSERVED-26.3: the subtype is `0x10`, `SNAPMETATREE`. |
| 128 | 8 | `apfs_omap_oid` | Physical. The volume omap. |
| 136 | 8 | `apfs_root_tree_oid` | Virtual. Resolved through the volume omap. |
| 144 | 8 | `apfs_extentref_tree_oid` | Physical. On snapshot, it moves to the snapshot and a new empty tree replaces it. |
| 152 | 8 | `apfs_snap_meta_tree_oid` | **ERRATUM:** the AFSR says "virtual". OBSERVED-26.3: physical (type `0x40000002`, oid = block address). |
| 160 | 8 | `apfs_revert_to_xid` | If non-zero at mount, revert to that snapshot, then clear the field. |
| 168 | 8 | `apfs_revert_to_sblock_oid` | Physical. Used only if `revert_to_xid` is 0. |
| 176 | 8 | `apfs_next_obj_id` | Next inode or object number. OBSERVED-26.3: 16 on a fresh volume. |
| 184 | 8 | `apfs_num_files` | Regular files. |
| 192 | 8 | `apfs_num_directories` | |
| 200 | 8 | `apfs_num_symlinks` | |
| 208 | 8 | `apfs_num_other_fsobjects` | Everything else. |
| 216 | 8 | `apfs_num_snapshots` | |
| 224 | 8 | `apfs_total_blocks_alloced` | Only ever increases. |
| 232 | 8 | `apfs_total_blocks_freed` | Only ever increases. The two totals are equal when the volume is empty. |
| 240 | 16 | `apfs_vol_uuid` | Volume UUID. It is also the key that wraps the volume keybag. |
| 256 | 8 | `apfs_last_mod_time` | ns. |
| 264 | 8 | `apfs_fs_flags` | Volume flags (§7.1). |
| 272 | 48 | `apfs_formatted_by` | `apfs_modified_by_t`. Written once, at creation. |
| 320 | 384 | `apfs_modified_by[8]` | Newest entry at index 0. Shift the others down when adding. A duplicate of the latest entry may be added or skipped. |
| 704 | 256 | `apfs_volname[256]` | NUL-terminated UTF-8. Always UTF-8, even with `NON_UTF8_FNAMES`. |
| 960 | 4 | `apfs_next_doc_id` | Valid ids satisfy `MIN_DOC_ID` (3) < id < `UINT32_MAX−1`. Never reused. |
| 964 | 2 | `apfs_role` | Volume role (§7.2). |
| 966 | 2 | `reserved` | |
| 968 | 8 | `apfs_root_to_xid` | Snapshot to boot ("root") from. 0 means normal. |
| 976 | 8 | `apfs_er_state_oid` | Encryption-rolling state, or 0. **SPEC-SILENT:** its storage class. |
| 984 | 8 | `apfs_cloneinfo_id_epoch` | Added in 10.13.3. See `INODE_WAS_EVER_CLONED`. |
| 992 | 8 | `apfs_cloneinfo_xid` | Added in 10.13.3. Set to the latest xid at unmount. |
| 1000 | 8 | `apfs_snap_meta_ext_oid` | Virtual. Added in 10.15. |
| 1008 | 16 | `apfs_volume_group_id` | Must be non-zero exactly when `VOLGRP_SYSTEM_INO_SPACE` is set. Added in 10.15. |
| 1024 | 8 | `apfs_integrity_meta_oid` | Virtual. Non-zero requires `SEALED_VOLUME`. Added in macOS 11. |
| 1032 | 8 | `apfs_fext_tree_oid` | **AMBIGUOUS:** called "virtual" here, while its type is "typically `PHYSICAL`" (next row). Requires `SEALED_VOLUME`. |
| 1040 | 4 | `apfs_fext_tree_type` | Typically `PHYSICAL\|BTREE` (subtype `FEXT_TREE`). |
| 1044 | 4 | `reserved_type` | |
| 1048 | 8 | `reserved_oid` | |

**`apfs_modified_by_t`** (48 bytes):

| Off | Size | Field | Meaning |
|---|---|---|---|
| 0 | 32 | `id` | Program name and version (`APFS_MODIFIED_NAMELEN`). |
| 32 | 8 | `timestamp` | ns. |
| 40 | 8 | `last_xid` | The last xid this program wrote. |

OBSERVED-26.3: `formatted_by` = `"newfs_apfs (2632.80.1.0.1)"`, and
`modified_by[0]` was empty before the first mount. **SPEC-SILENT:** whether
the `id` string must be NUL-terminated when it is exactly 32 bytes long.
**SPEC-SILENT:** what string a non-Apple implementation should write. We
should choose a distinctive one (architecture.md).

**`INODE_WAS_EVER_CLONED` trust rule (p. 58, 91).** Trust the flag only if both
hold:

- the inode's id is greater than `apfs_cloneinfo_id_epoch`; and
- `apfs_cloneinfo_xid` "matches `apfs_modified_by`".

**AMBIGUOUS:** which element and field of `apfs_modified_by` it must match. Our
reading is `apfs_modified_by[0].last_xid`.

### 7.1 Volume flags `apfs_fs_flags` (p. 61–63)

| Value | Name | Rule |
|---|---|---|
| 0x1 | `UNENCRYPTED` | OBSERVED-26.3: set on a plain volume. |
| 0x2 | `RESERVED_2` | Keep it. |
| 0x4 | `RESERVED_4` | Keep it. |
| 0x8 | `ONEKEY` | Every file uses the VEK. macOS only. |
| 0x10 | `SPILLEDOVER` | Fusion: the volume ran out of space on the SSD. |
| 0x20 | `RUN_SPILLOVER_CLEANER` | The spillover cleaner must run. |
| 0x40 | `ALWAYS_CHECK_EXTENTREF` | Always consult the extent-reference tree before overwriting an extent. |
| 0x80 | `RESERVED_80` | |
| 0x100 | `RESERVED_100` | |

**AMBIGUOUS (masks).** The AFSR lists each mask twice, and the listings
disagree:

- `APFS_FS_FLAGS_VALID_MASK` once includes all nine bits, and once omits
  `SPILLEDOVER`, `RESERVED_80` and `RESERVED_100`.
- `APFS_FS_CRYPTOFLAGS` once is `UNENCRYPTED|ONEKEY`, and once
  `UNENCRYPTED|RESERVED_2|ONEKEY`.

Treat the union as valid, and preserve unknown bits.

### 7.2 Volume roles `apfs_role` (p. 63–66)

There are two encodings:

- Old: one bit each, using bits 0–5.
- New: an enumeration value `n << 6` (`APFS_VOLUME_ENUM_SHIFT` = 6). Values
  other than `DATA` and `BASEBAND` require 10.15 / iOS 13 or later.

A volume has at most one role.

| Value | Role | Notes |
|---|---|---|
| 0x0000 | NONE | |
| 0x0001 | SYSTEM | Mounted at `/`. Read-only from 10.15. |
| 0x0002 | USER | |
| 0x0004 | RECOVERY | |
| 0x0008 | VM | Mounted at `/var/vm`. |
| 0x0010 | PREBOOT | |
| 0x0020 | INSTALLER | |
| 0x0040 | DATA | 1<<6 |
| 0x0080 | BASEBAND | 2<<6, iOS only |
| 0x00c0 | UPDATE | 3<<6, iOS only |
| 0x0100 | XART | 4<<6, iOS only |
| 0x0140 | HARDWARE | 5<<6, iOS only |
| 0x0180 | BACKUP | 6<<6, Time Machine, macOS only |
| 0x01c0 | RESERVED_7 | 7<<6 |
| 0x0200 | RESERVED_8 | 8<<6 |
| 0x0240 | ENTERPRISE | 9<<6 |
| 0x0280 | RESERVED_10 | 10<<6 |
| 0x02c0 | PRELOGIN | 11<<6, macOS only |

**ERRATUM:** the AFSR heads entry 7 `RESERVED_7` but defines it as
`APFS_VOL_ROLE_SIDECAR`. **SPEC-SILENT:** any role newer than macOS 11.

### 7.3 Volume features (p. 67–70)

**Optional (`apfs_features`):**

| Value | Name | Meaning |
|---|---|---|
| 0x1 | `DEFRAG_PRERELEASE` | Must never be set. |
| 0x2 | `HARDLINK_MAP_RECORDS` | The volume has sibling-map records. OBSERVED-26.3: set by `newfs_apfs`. |
| 0x4 | `DEFRAG` | Ignored before 10.14. |
| 0x8 | `STRICTATIME` | Update atime on every read. Without it, update only when atime is older than mtime. |
| 0x10 | `VOLGRP_SYSTEM_INO_SPACE` | The data volume uses ids below `UNIFIED_ID_SPACE_MARK`, and the system volume uses ids at or above it. |

**Read-only compatible:** none defined.

**Incompatible (`apfs_incompatible_features`):**

| Value | Name | Meaning |
|---|---|---|
| 0x1 | `CASE_INSENSITIVE` | OBSERVED-26.3: this is `hdiutil`'s default. |
| 0x2 | `DATALESS_SNAPS` | |
| 0x4 | `ENC_ROLLED` | The encryption key has changed at least once. |
| 0x8 | `NORMALIZATION_INSENSITIVE` | Selects hashed directory keys (§8.3). |
| 0x10 | `INCOMPLETE_RESTORE` | |
| 0x20 | `SEALED_VOLUME` | |
| 0x40 | `RESERVED_40` | |

**AMBIGUOUS:** the two listings of `APFS_SUPPORTED_INCOMPAT_MASK` differ: one
includes `SEALED_VOLUME` and `RESERVED_40`, one omits them (p. 69 vs p. 70).
**SPEC-SILENT:** the meaning of `RESERVED_40`.

**SPEC-SILENT:** a flag `APFS_INCOMPAT_NON_UTF8_FNAMES` is mentioned on p. 57
but never defined anywhere in the AFSR.

---

## 8. File-system records (AFSR p. 71–101)

FS-tree records are key/value pairs. Every key starts with `j_key_t`.

### 8.1 `j_key_t` (8 bytes) and sort order

| Field | Bits | Meaning |
|---|---|---|
| `obj_id_and_type` | 0–59 | Object id (`OBJ_ID_MASK` `0x0fffffffffffffff`). |
| | 60–63 | Record type (`OBJ_TYPE_MASK`, shift 60). |

`SYSTEM_OBJ_ID_MARK` = `0x0fffffff00000000`. In a volume group, ids at or
above it belong to the system volume (p. 73).

**Sort order (p. 71):**

1. Object id.
2. Record type.
3. For xattr and dirent records, the name, compared lexicographically.

**SPEC-SILENT:** the third key for the other compound keys: file-extent
`logical_addr`, sibling `sibling_id`, file-info `info_and_lba`, and the
snapshot-name key. Ordering them numerically is the natural reading, but
images must confirm it.

**AMBIGUOUS:** for hashed dirent keys, the AFSR says "compare names", yet the
point of hashing is to order by hash and then by name. This must be confirmed
on normalization-insensitive images. UNVERIFIED-memory: the order is by the
whole `name_len_and_hash` u32, then by name.

**Record types (`j_obj_types`):**

| Value | Type | Key | Value |
|---|---|---|---|
| 0 | `ANY` | Searches only, never on disk. | |
| 1 | `SNAP_METADATA` | `j_snap_metadata_key_t` | `j_snap_metadata_val_t` |
| 2 | `EXTENT` | `j_phys_ext_key_t` | `j_phys_ext_val_t` |
| 3 | `INODE` | `j_inode_key_t` | `j_inode_val_t` |
| 4 | `XATTR` | `j_xattr_key_t` | `j_xattr_val_t` |
| 5 | `SIBLING_LINK` | `j_sibling_key_t` | `j_sibling_val_t` |
| 6 | `DSTREAM_ID` | `j_dstream_id_key_t` | `j_dstream_id_val_t` |
| 7 | `CRYPTO_STATE` | `j_crypto_key_t` | `j_crypto_val_t` |
| 8 | `FILE_EXTENT` | `j_file_extent_key_t` | `j_file_extent_val_t` |
| 9 | `DIR_REC` | `j_drec_key_t` or `j_drec_hashed_key_t` | `j_drec_val_t` |
| 10 | `DIR_STATS` | `j_dir_stats_key_t` | `j_dir_stats_val_t` |
| 11 | `SNAP_NAME` | `j_snap_name_key_t` | `j_snap_name_val_t` |
| 12 | `SIBLING_MAP` | `j_sibling_map_key_t` | `j_sibling_map_val_t` |
| 13 | `FILE_INFO` | `j_file_info_key_t` | `j_file_info_val_t` |
| 15 | `INVALID` | Also `APFS_TYPE_MAX`. | |

`APFS_TYPE_MAX_VALID` is 13.

**ERRATUM (p. 86):** the AFSR gives `DIR_STATS`'s value as `j_drec_val_t`. It
means `j_dir_stats_val_t`. On p. 81, the key text also says the type is
`DIR_REC`; it means `DIR_STATS`.

`CRYPTO_STATE` records are iOS-only, apart from the placeholder whose id is
`CRYPTO_SW_ID` (p. 85).

**Which records make up which object (p. 71–72):**

| Object | Records |
|---|---|
| File | INODE (required), CRYPTO_STATE, DSTREAM_ID, EXTENT, FILE_EXTENT, SIBLING_LINK, XATTR |
| Directory | INODE (required), CRYPTO_STATE, DIR_REC, DIR_STATS, XATTR |
| Symlink | INODE and an XATTR named `com.apple.fs.symlink` (both required), plus CRYPTO_STATE, DSTREAM_ID, EXTENT, FILE_EXTENT |
| Snapshot | SNAP_METADATA and SNAP_NAME (required), CRYPTO_STATE, EXTENT |
| Sibling map | SIBLING_MAP |

**AMBIGUOUS:** in which tree `EXTENT` (physical extent) records live. The
records list above suggests the FS tree, but `BLOCKREFTREE` is described as
the tree of `j_phys_ext` records (p. 17). Images must confirm; we expect the
extent-reference tree.

**Record kinds (`j_obj_kinds`, p. 87).** Used only in `j_phys_ext_val_t`:

| Value | Kind | On disk? |
|---|---|---|
| 0 | `ANY` | No. |
| 1 | `NEW` | Yes. Data that belongs to no snapshot. |
| 2 | `UPDATE` | Yes. Changes data that belongs to a snapshot. |
| 3 | `DEAD` | No, internal only. |
| 4 | `UPDATE_REFCNT` | No, internal only. |
| 255 | `INVALID` | No. |

### 8.2 Inode: `j_inode_key_t` and `j_inode_val_t` (packed; base 92 bytes)

The key is a bare `j_key_t` with type `INODE`; its id is the inode number.

**ERRATUM:** the typedef on p. 73 names `struct j_inode_key_t`, which is a
typo.

| Off | Size | Field | Rule |
|---|---|---|---|
| 0 | 8 | `parent_id` | Parent directory. For a hard link, the primary link's parent. |
| 8 | 8 | `private_id` | Data-stream id, used as `owning_obj_id` in extents. Equal to the inode's own id when it has no data. |
| 16 | 8 | `create_time` | ns. |
| 24 | 8 | `mod_time` | ns. |
| 32 | 8 | `change_time` | ns. |
| 40 | 8 | `access_time` | ns. |
| 48 | 8 | `internal_flags` | `j_inode_flags` (§8.2.1). |
| 56 | 4 | `nchildren` or `nlink` | A union of two `int32` fields. Directories store entry count; other inodes store link count. |
| 60 | 4 | `default_protection_class` | `cp_key_class_t`. |
| 64 | 4 | `write_generation_counter` | Bumped on every change. May wrap. |
| 68 | 4 | `bsd_flags` | `chflags(2)` flags. |
| 72 | 4 | `owner` | uid. |
| 76 | 4 | `group` | gid. |
| 80 | 2 | `mode` | `mode_t` (u16). |
| 82 | 2 | `pad1` | |
| 84 | 8 | `uncompressed_size` | Meaningful only with `INODE_HAS_UNCOMPRESSED_SIZE`; otherwise padding. |
| 92 | … | `xfields` | An `xf_blob_t` (§9). |

**AMBIGUOUS:** p. 76 lists hard-link invariants and refers to "the `name`
field", but `j_inode_val_t` has no such field. Our reading is that the
primary link's name lives in the `INO_EXT_TYPE_NAME` xfield. The text,
however, says that xfield holds the name of "this link". This must be
confirmed on images with hard links.

**SPEC-SILENT:** whether an inode value may be shorter than 92 bytes, for
example one written before 10.15 that omits `uncompressed_size`.

#### 8.2.1 Inode flags `internal_flags` (p. 88–94)

| Value | Flag | Rule |
|---|---|---|
| 0x1 | `IS_APFS_PRIVATE` | Hidden, implementation-private. Only its creator may modify it. |
| 0x2 | `MAINTAIN_DIR_STATS` | Directories only. Inherited by subdirectories. |
| 0x4 | `DIR_STATS_ORIGIN` | Dir stats set explicitly here, not inherited. |
| 0x8 | `PROT_CLASS_EXPLICIT` | |
| 0x10 | `WAS_CLONED` | |
| 0x20 | `FLAG_UNUSED` | Leave unset; keep if present. |
| 0x40 | `HAS_SECURITY_EA` | Has an ACL. |
| 0x80 | `BEING_TRUNCATED` | Finish the truncation after a crash. |
| 0x100 | `HAS_FINDER_INFO` | |
| 0x200 | `IS_SPARSE` | Has a `SPARSE_BYTES` xfield. |
| 0x400 | `WAS_EVER_CLONED` | Check refcounts before freeing. See the trust rule in §7. |
| 0x800 | `ACTIVE_FILE_TRIMMED` | iOS overprovisioning. |
| 0x1000 | `PINNED_TO_MAIN` | Fusion. |
| 0x2000 | `PINNED_TO_TIER2` | Fusion. |
| 0x4000 | `HAS_RSRC_FORK` | Mutually exclusive with `NO_RSRC_FORK`. Neither set means no fork. |
| 0x8000 | `NO_RSRC_FORK` | |
| 0x10000 | `ALLOCATION_SPILLEDOVER` | |
| 0x20000 | `FAST_PROMOTE` | |
| 0x40000 | `HAS_UNCOMPRESSED_SIZE` | Ignored before 10.15 / iOS 13.1. |
| 0x80000 | `IS_PURGEABLE` | |
| 0x100000 | `WANTS_TO_BE_PURGEABLE` | |
| 0x200000 | `IS_SYNC_ROOT` | Keep it, and do not add or remove it. Refuse renames into or out of the sync hierarchy. |
| 0x400000 | `SNAPSHOT_COW_EXEMPTION` | Keep it, and do not add or remove it. |

Flag groups:

| Mask | Members |
|---|---|
| Inherited | `MAINTAIN_DIR_STATS`, `SNAPSHOT_COW_EXEMPTION` |
| Kept on clone | `HAS_RSRC_FORK`, `NO_RSRC_FORK`, `HAS_FINDER_INFO`, `SNAPSHOT_COW_EXEMPTION` |
| Valid | All of the above except `FLAG_UNUSED` (0x20). The valid mask is therefore `0x7fffdf` (our arithmetic). |
| Pinned (`APFS_INODE_PINNED_MASK`) | `0x3000` |

#### 8.2.2 Reserved inode numbers (p. 96–97)

| Number | Name | Meaning |
|---|---|---|
| 0 | `INVALID_INO_NUM` | |
| 1 | `ROOT_DIR_PARENT` | Sentinel; no such inode exists on disk. |
| 2 | `ROOT_DIR_INO_NUM` | Root directory. |
| 3 | `PRIV_DIR_INO_NUM` | Directory named `private-dir`. It must be created with every new volume. |
| 6 | `SNAP_DIR_INO_NUM` | Snapshot inodes live in the snapshot-metadata tree. |
| 7 | `PURGEABLE_DIR_INO_NUM` | Reserved. There is no real directory, and its dirents must not be modified. |
| 16 | `MIN_USER_INO_NUM` | Everything below 16 is reserved. |

`UNIFIED_ID_SPACE_MARK` = `0x0800000000000000`. In a volume group, the system
volume uses the numbers above plus this mark.

**AMBIGUOUS:** two marks are defined. `SYSTEM_OBJ_ID_MARK` is
`0x0fffffff00000000` and `UNIFIED_ID_SPACE_MARK` is `0x0800000000000000`, and
both are described as the smallest id the system volume uses (p. 73 vs
p. 97). Inodes probably follow the unified mark. Images must confirm which
mark applies to which ids.

**SPEC-SILENT:** where `private-dir` lives (presumably as a child of the root
directory), and what the parent of inode 3 is.

#### 8.2.3 File modes and dirent types (p. 98–101)

`mode_t` is a u16 using the standard `<sys/stat.h>` values. The file type is
`mode & 0170000`:

| Mode value | Type | Dirent `DT_*` value |
|---|---|---|
| 0010000 | FIFO | 1 |
| 0020000 | CHR | 2 |
| 0040000 | DIR | 4 |
| 0060000 | BLK | 6 |
| 0100000 | REG | 8 |
| 0120000 | LNK | 10 |
| 0140000 | SOCK | 12 |
| 0160000 | WHT (whiteout) | 14 |

`DT_UNKNOWN` is 0. The dirent type equals the mode's type bits shifted right
by 12.

### 8.3 Directory entries (p. 78–80)

There are two key forms.

**`j_drec_key_t`:**

| Off | Size | Field |
|---|---|---|
| 0 | 8 | `hdr` |
| 8 | 2 | `name_len` (includes the NUL) |
| 10 | n | `name` (UTF-8, NUL-terminated) |

**`j_drec_hashed_key_t`:**

| Off | Size | Field |
|---|---|---|
| 0 | 8 | `hdr` |
| 8 | 4 | `name_len_and_hash` |
| 12 | n | `name` |

In `name_len_and_hash`:

- bits 0–9 hold the length, including the NUL (`J_DREC_LEN_MASK` `0x3ff`);
- bits 10–31 hold the 22-bit hash (`J_DREC_HASH_MASK` `0xfffffc00`, shift 10).

**ERRATUM:** the AFSR prints `J_DREC_HASH_MASK` as `0xfffff400`. That value
includes bit 10 but leaves bit 11 out of the mask, which contradicts the stated "22-bit"
hash and the shift of 10. The correct mask is `0xfffffc00`. This must be
confirmed by decoding hashes on real images.

**Computing the hash (p. 79):**

1. Take the name as UTF-8.
2. Normalize it to NFD.
3. Convert it to UTF-32. AFSR p.79 step 3 says to represent the name "as a
   null-terminated UTF-32 string"; see the note below.
4. Compute CRC-32C over the UTF-32 bytes.
5. Complement the result.
6. Keep the low 22 bits.

A hand-written CRC that skips the usual final inversion can also skip step 5.

The two inversions leave a lot unstated, and all of the following must be
pinned down with test vectors from real macOS images:

- **AMBIGUOUS:** whether the NUL terminator itself is hashed. Step 3 calls the
  string null-terminated, and step 4 hashes "the UTF-32 string", which can be
  read with or without the terminator. OBSERVED-26.3 (probes.md L): the stored
  hash matches only *without* the NUL, over UTF-32LE.
- **SPEC-SILENT:** the byte order of the UTF-32 code units. Observed: UTF-32LE.
- **SPEC-SILENT:** the CRC's initial value. Observed: `0xffffffff` and a final
  complement, i.e. standard CRC-32C, low 22 bits kept.
- **SPEC-SILENT:** which Unicode version's NFD tables are used. Observed: Unicode 16.0
  (probes.md L.1). Creation refuses characters unassigned in 16.0, noncharacters and
  private-use planes 15 and 16.
- **SPEC-SILENT:** for case-insensitive volumes, the case folding applied
  before hashing. Observed order: NFD(name), full case fold, NFD again (probes.md
  L.2). Our decomposition and folding tables are 17.0 and agree with macOS 26.3 for
  every name it accepts (ADR-210).

**SPEC-SILENT (key form):** which volumes use the hashed key form. The AFSR
ties hashing only to normalization insensitivity (p. 69). UNVERIFIED-memory:
macOS uses hashed keys whenever a volume is case-insensitive or
normalization-insensitive, which on macOS means almost every volume, and the
plain form only on case-sensitive iOS volumes. This must be checked on images.

**ERRATUM:** the `j_drec_key_t` field description is headed
`name_len_and_hash` (u32), while the struct declares `name_len` (u16).

**`j_drec_val_t`** (packed, 18 bytes, then xfields):

| Off | Size | Field | Rule |
|---|---|---|---|
| 0 | 8 | `file_id` | Target inode. |
| 8 | 8 | `date_added` | ns. Not updated by a rename within the same directory. |
| 16 | 2 | `flags` | Bits 0–3 (`DREC_TYPE_MASK` 0xf) hold the `DT_*` type. 0x10 (`RESERVED_10`) must never be set. The other bits are reserved: write 0, keep existing. |
| 18 | … | `xfields` | Present only if the value is longer than 18 bytes. Holds `DREC_EXT_TYPE_SIBLING_ID` for hard links. |

### 8.4 Directory statistics (p. 80–81)

The key is a bare `j_key_t` with type `DIR_STATS`. **SPEC-SILENT:** which id
the key carries. The xfield `INO_EXT_TYPE_DIR_STATS_KEY` suggests the inode
stores a key to a separate record.

**`j_dir_stats_val_t`** (32 bytes):

| Off | Size | Field | Rule |
|---|---|---|---|
| 0 | 8 | `num_children` | |
| 8 | 8 | `total_size` | Bytes, recursive. Hard links count in every directory they appear in. |
| 16 | 8 | `chained_key` | The parent directory's id. |
| 24 | 8 | `gen_count` | Bumped on any change below this directory. Overflow is fatal. |

**AMBIGUOUS:** `INO_EXT_TYPE_DIR_STATS_KEY` is documented as holding a
`j_dir_stats_val_t` (p. 111). It is unclear whether the 32-byte statistics
live inline in the inode or in a separate record.

### 8.5 Extended attributes (p. 82–83, 94–98)

**`j_xattr_key_t`:**

| Off | Size | Field |
|---|---|---|
| 0 | 8 | `hdr` |
| 8 | 2 | `name_len` (includes the NUL) |
| 10 | n | `name` (UTF-8, NUL-terminated) |

**`j_xattr_val_t`:**

| Off | Size | Field | Rule |
|---|---|---|---|
| 0 | 2 | `flags` | Exactly one of `STREAM` or `EMBEDDED`. |
| 2 | 2 | `xdata_len` | Length when embedded; ignored when streamed. |
| 4 | n | `xdata` | Embedded: the data itself. Streamed: a `j_xattr_dstream_t`. |

**Xattr flags:**

| Value | Name | Rule |
|---|---|---|
| 0x1 | `XATTR_DATA_STREAM` | |
| 0x2 | `XATTR_DATA_EMBEDDED` | |
| 0x4 | `XATTR_FILE_SYSTEM_OWNED` | For example, the symlink target. |
| 0x8 | `XATTR_RESERVED_8` | Do not add it; keep it. |

**AMBIGUOUS:** for a streamed xattr, p. 83 says `xdata` holds "the identifier
(`uint64_t`)" of a data stream, but `j_xattr_dstream_t` (48 bytes) is an id
followed by a `j_dstream_t`. The real size of `xdata` must be confirmed.

**AMBIGUOUS:** an embedded value must be "smaller than"
`XATTR_MAX_EMBEDDED_SIZE` (3804). It is unclear whether a value of exactly
3804 bytes is allowed.

**Well-known xattr names:**

| Constant | Name | Meaning |
|---|---|---|
| `SYMLINK_EA_NAME` | `com.apple.fs.symlink` | Value is the symlink target. **SPEC-SILENT:** whether the value is NUL-terminated. |
| `FIRMLINK_EA_NAME` | `com.apple.fs.firmlink` | Value is the firmlink target. **SPEC-SILENT:** the value's format. |
| `APFS_COW_EXEMPT_COUNT_NAME` | `com.apple.fs.cow-exempt-file-count` | Do not add or modify it; keep it. **SPEC-SILENT:** its encoding. |

**SPEC-SILENT:** the formats used for compression (`com.apple.decmpfs`) and
for resource forks (`com.apple.ResourceFork`). The AFSR describes neither;
see behaviour.md.

---

## 9. Extended fields (AFSR p. 108–114)

Inodes and dirents may carry an `xf_blob_t` after their fixed fields. They
have one exactly when the value is longer than the base structure.

**`xf_blob_t`** (4-byte header):

| Off | Size | Field | Meaning |
|---|---|---|---|
| 0 | 2 | `xf_num_exts` | Number of fields. |
| 2 | 2 | `xf_used_data` | Bytes used. **AMBIGUOUS:** said to cover both the `x_field_t` array and the data, but the 4-byte blob header is not mentioned. |
| 4 | … | `xf_data` | An array of `x_field_t`, then the data for each field in the same order. |

Each field's data starts on an 8-byte boundary.

- **SPEC-SILENT:** what the alignment is relative to: the start of `xf_data`,
  the start of the value, or the start of the node.
- **SPEC-SILENT:** whether the padding after the last field is counted in
  `xf_used_data`.

UNVERIFIED-memory: each field's `x_size` excludes padding, and data is padded
to 8 bytes relative to the start of the data area. Images must confirm.

**`x_field_t`** (4 bytes):

| Off | Size | Field | Meaning |
|---|---|---|---|
| 0 | 1 | `x_type` | Unique within the blob. |
| 1 | 1 | `x_flags` | |
| 2 | 2 | `x_size` | Data size in bytes. |

**Extended-field types.** The type numbers are separate namespaces for dirents
and inodes.

| Type | Name | Data |
|---|---|---|
| 1 (dirent) | `DREC_EXT_TYPE_SIBLING_ID` | u64. Hard links only. Matches `j_sibling_key_t.sibling_id`. |
| 1 | `INO_EXT_TYPE_SNAP_XID` | `xid_t` |
| 2 | `INO_EXT_TYPE_DELTA_TREE_OID` | Virtual `oid_t` of an `FSTREE` holding a snapshot's extent delta list. |
| 3 | `INO_EXT_TYPE_DOCUMENT_ID` | u32. Preserved across atomic-save replacement. |
| 4 | `INO_EXT_TYPE_NAME` | NUL-terminated UTF-8. Hard links only. |
| 5 | `INO_EXT_TYPE_PREV_FSIZE` | u64. After a crash, truncate back to this size. |
| 6 | `RESERVED_6` | Do not create; keep. |
| 7 | `INO_EXT_TYPE_FINDER_INFO` | 32 opaque bytes. |
| 8 | `INO_EXT_TYPE_DSTREAM` | `j_dstream_t` (40 bytes). |
| 9 | `RESERVED_9` | Do not create; keep. |
| 10 | `INO_EXT_TYPE_DIR_STATS_KEY` | `j_dir_stats_val_t` (see §8.4). |
| 11 | `INO_EXT_TYPE_FS_UUID` | `uuid_t` of a volume auto-mounted here. |
| 12 | `RESERVED_12` | Must never appear. |
| 13 | `INO_EXT_TYPE_SPARSE_BYTES` | u64. |
| 14 | `INO_EXT_TYPE_RDEV` | u32 `st_rdev`. |
| 15 | `INO_EXT_TYPE_PURGEABLE_FLAGS` | Reserved. Do not create it, and drop it when duplicating. **SPEC-SILENT:** its size. |
| 16 | `INO_EXT_TYPE_ORIG_SYNC_ROOT_ID` | Inode number. **SPEC-SILENT:** its width (u64 presumed). |

**Extended-field flags (`x_flags`):**

| Value | Name | Rule |
|---|---|---|
| 0x1 | `DATA_DEPENDENT` | Must be updated when file data changes. If the implementation cannot update it, remove the field. |
| 0x2 | `DO_NOT_COPY` | Omit on copy. |
| 0x4 | `RESERVED_4` | Keep. |
| 0x8 | `CHILDREN_INHERIT` | Copied to new entries in the directory. |
| 0x10 | `USER_FIELD` | Added from user space. |
| 0x20 | `SYSTEM_FIELD` | Added by the system; user space may not change it. |
| 0x40 | `RESERVED_40` | Keep. |
| 0x80 | `RESERVED_80` | Keep. |

**SPEC-SILENT:** whether fields must appear in increasing type order, and
which flags Apple sets on each standard field.

---

## 10. Data streams and extents (AFSR p. 102–107)

### 10.1 Physical extents: `j_phys_ext_key_t` and `j_phys_ext_val_t`

The key is a `j_key_t` of type `EXTENT`, whose id is the extent's starting
physical block.

**Value** (packed, 20 bytes):

| Off | Size | Field | Rule |
|---|---|---|---|
| 0 | 8 | `len_and_kind` | Bits 0–59: length in blocks. Bits 60–63: kind (`NEW` or `UPDATE`). Always `NEW` when the volume has no snapshots. |
| 8 | 8 | `owning_obj_id` | The inode's `private_id`, or the xattr's record id. |
| 16 | 4 | `refcnt` | int32. Free the extent when it reaches 0. |

The masks are `PEXT_LEN_MASK` `0x0fffffffffffffff` and `PEXT_KIND_MASK`
`0xf000000000000000` (shift 60).

**File-system object constants (p. 98):**

| Constant | Value |
|---|---|
| `OWNING_OBJ_ID_INVALID` | `~0` |
| `OWNING_OBJ_ID_UNKNOWN` | `~1` |

**SPEC-SILENT:** when each `OWNING_OBJ_ID` constant is used.

### 10.2 File extents: `j_file_extent_key_t` and `j_file_extent_val_t`

**Key** (16 bytes):

| Off | Size | Field | Meaning |
|---|---|---|---|
| 0 | 8 | `hdr` | Type `FILE_EXTENT`. Id = the owning data stream (see below). |
| 8 | 8 | `logical_addr` | Byte offset within the file. |

**AMBIGUOUS:** the AFSR says the header's id is "the file-system object's
identifier". From `owning_obj_id` it should be the data stream id, that is the
inode's `private_id`, which may differ for clones. Images with clones must
settle this.

**Value** (packed, 24 bytes):

| Off | Size | Field | Rule |
|---|---|---|---|
| 0 | 8 | `len_and_flags` | Bits 0–55: length in bytes, a multiple of the block size. Bits 56–63: flags; none are defined. |
| 8 | 8 | `phys_block_num` | Starting block. **SPEC-SILENT:** sparse holes, presumably shown by a 0 value or by a missing extent. |
| 16 | 8 | `crypto_id` | With `ONEKEY`: the AES-XTS tweak. Otherwise: the id of the `CRYPTO_STATE` record. It defaults to the dstream's `default_crypto_id`. |

The masks are `J_FILE_EXTENT_LEN_MASK` `0x00ffffffffffffff` and
`J_FILE_EXTENT_FLAG_MASK` `0xff00000000000000` (shift 56).

The constant `FEXT_CRYPTO_ID_IS_TWEAK` = 0x01 is defined on p. 98 with no
explanation. **SPEC-SILENT:** where this flag is stored. Probably in the
`len_and_flags` flag bits, despite "no flags defined".

**ERRATUM:** the prose on p. 104 names the field `len_and_kind`; the struct
calls it `len_and_flags`.

**SPEC-SILENT:** the tweak's unit (block or sector) and the AES-XTS data-unit
size. These belong in security.md.

### 10.3 Data-stream records and `j_dstream_t`

**`j_dstream_id_key_t`:** a `j_key_t` of type `DSTREAM_ID`.

**`j_dstream_id_val_t`:** a u32 `refcnt`. The record may be deleted when the
count reaches 0.

**`j_dstream_t`** (aligned to 8, packed, 40 bytes):

| Off | Size | Field | Rule |
|---|---|---|---|
| 0 | 8 | `size` | Logical size in bytes. |
| 8 | 8 | `alloced_size` | Allocated bytes. |
| 16 | 8 | `default_crypto_id` | `CRYPTO_SW_ID` on software-encryption volumes. |
| 24 | 8 | `total_bytes_written` | May wrap. |
| 32 | 8 | `total_bytes_read` | May wrap. |

**`j_xattr_dstream_t`** (48 bytes):

| Off | Size | Field | Meaning |
|---|---|---|---|
| 0 | 8 | `xattr_obj_id` | Id whose `FILE_EXTENT` records hold the xattr data. |
| 8 | 40 | `dstream` | `j_dstream_t` |

---

## 11. Siblings (hard links) (AFSR p. 115–116)

Each hard link has a sibling id. The sibling with the lowest id is the
primary link.

| Record | Key | Value |
|---|---|---|
| Sibling link (type 5) | `hdr` (id = the inode) + `sibling_id` u64, 16 bytes | `parent_id` u64, `name_len` u16 (includes NUL), `name` UTF-8 |
| Sibling map (type 12) | `hdr` (id = the sibling id) | `file_id` u64, the target inode |

Each link's dirent carries a `DREC_EXT_TYPE_SIBLING_ID` xfield equal to the
sibling id.

**ERRATUM:** p. 115 says the `sibling_id` "matches the object identifier for
the sibling map record (`j_sibling_key_t`)". It means `j_sibling_map_key_t`.

**SPEC-SILENT:** how sibling ids are allocated. They are presumably drawn from
`apfs_next_obj_id`.

---

## 12. Snapshot metadata (AFSR p. 117–121)

These records live in the snapshot-metadata tree (`apfs_snap_meta_tree_oid`).

**`j_snap_metadata_key_t`:** a `j_key_t` of type `SNAP_METADATA` whose id is
the snapshot's xid.

**`j_snap_metadata_val_t`** (packed, 50 bytes, then the name):

| Off | Size | Field | Rule |
|---|---|---|---|
| 0 | 8 | `extentref_tree_oid` | Physical (corrected in the 2019-02-07 revision). |
| 8 | 8 | `sblock_oid` | Physical. The volume superblock frozen at snapshot time. |
| 16 | 8 | `create_time` | ns. |
| 24 | 8 | `change_time` | ns. |
| 32 | 8 | `inum` | **SPEC-SILENT** ("no overview available"). |
| 40 | 4 | `extentref_tree_type` | |
| 44 | 4 | `flags` | `SNAP_META_PENDING_DATALESS` 0x1, `SNAP_META_MERGE_IN_PROGRESS` 0x2. **SPEC-SILENT:** what either flag means. |
| 48 | 2 | `name_len` | Includes the NUL. |
| 50 | n | `name` | UTF-8. |

**Snapshot name record:**

- Key: `hdr`, whose id is always `~0` (all 60 id bits set) and whose type is
  `SNAP_NAME`, then `name_len` u16, then `name`.
- Value: `snap_xid`, the last xid included in the snapshot.

**ERRATUM:** the name-key field text says "extended attribute's name".

**`snap_meta_ext_obj_phys_t`.** An object header, then one `snap_meta_ext_t`.
Found through `apfs_snap_meta_ext_oid`.

**`snap_meta_ext_t`** (packed, 40 bytes):

| Off | Size | Field | Meaning |
|---|---|---|---|
| 0 | 4 | `sme_version` | |
| 4 | 4 | `sme_flags` | |
| 8 | 8 | `sme_snap_xid` | |
| 16 | 16 | `sme_uuid` | |
| 32 | 8 | `sme_token` | Opaque. |

**SPEC-SILENT:** the version values, the flags, how many snapshots one object
covers (it holds a single entry), and the meaning of `sme_token`.

**ERRATUM:** the typedef lines on p. 120 are malformed.

**SPEC-SILENT:** the inode records under `SNAP_DIR_INO_NUM` "stored in the
snapshot metadata tree" (p. 97). Their exact form is not described.

---

## 13. Encryption structures (AFSR p. 135–149)

The AFSR describes **software encryption only**. It explicitly does not
describe hardware (T2 / Apple-silicon) per-file encryption (p. 135).

### 13.1 Crypto-state records

**`j_crypto_key_t`:** a `j_key_t` of type `CRYPTO_STATE`. Its id is a crypto
id.

**`j_crypto_val_t`** (aligned to 4, packed):

| Off | Size | Field | Rule |
|---|---|---|---|
| 0 | 4 | `refcnt` | **AMBIGUOUS:** declared u32 in the struct, `int32_t` in the field text. |
| 4 | 20+n | `state` | `wrapped_crypto_state_t`. For FS-tree (metadata) use it is a `wrapped_meta_crypto_state_t`, keyed by the VEK. |

### 13.2 `wrapped_crypto_state_t` (aligned to 2, packed; 20-byte header)

| Off | Size | Field | Rule |
|---|---|---|---|
| 0 | 2 | `major_version` | 5. |
| 2 | 2 | `minor_version` | 0. **ERRATUM:** the field text calls it "major". |
| 4 | 4 | `cpflags` | `crypto_flags_t`; none are defined. |
| 8 | 4 | `persistent_class` | Masked with `CP_EFFECTIVE_CLASSMASK` `0x1f`. Other bits are reserved and must be kept. |
| 12 | 4 | `key_os_version` | `cp_key_os_version_t`, see below. |
| 16 | 2 | `key_revision` | 1 when created, +1 on each key roll. |
| 18 | 2 | `key_len` | ≤ `CP_MAX_WRAPPEDKEYSIZE` (128). |
| 20 | n | `persistent_key` | The wrapped key. |

### 13.3 `wrapped_meta_crypto_state_t` (20 bytes)

The same as `wrapped_crypto_state_t`, except the last u16 is `unused` and no
key follows.

OBSERVED-26.3, on an unencrypted volume, the bytes were
`05 00 | 00 00 | 00000000 | 06000000 | 7d004419 | 0100 | 0000`, which decode
as:

| Field | Value |
|---|---|
| major | 5 |
| minor | 0 |
| cpflags | 0 |
| class | 6 (F) |
| `key_os_version` | `0x1944007d` |
| revision | 1 |

**`cp_key_os_version_t`.** **ERRATUM / resolved AMBIGUOUS:** the AFSR (p. 141)
describes a layout of "two bytes major, two bytes letter, four bytes build",
which adds up to 8 bytes in a 32-bit type. The disk shows a different layout:

| Bits | Content | Example |
|---|---|---|
| 24–31 | Major version | 0x19 = 25 |
| 16–23 | ASCII letter | 0x44 = 'D' |
| 0–15 | Build number | 0x007d = 125 |

The example decodes to **25D125**, the exact build of the Mac that formatted
the image. The AFSR's own worked example (18A391 → `0x12410187`) also fits
this 8/8/16 layout.

**Protection classes (p. 142–143):**

| Value | Class | Meaning |
|---|---|---|
| 0 | `DIR_NONE` | iOS only. Use the directory's default class. |
| 1 | A | Complete protection. |
| 2 | B | Protected unless open. |
| 3 | C | Protected until first user authentication. |
| 4 | D | No protection. |
| 6 | F | No protection, key not persisted. |
| 14 | M | **SPEC-SILENT.** |

The data types are `cp_key_class_t` u32, `cp_key_os_version_t` u32,
`cp_key_revision_t` u16 and `crypto_flags_t` u32.

**Encryption identifiers:**

| Constant | Value | Meaning |
|---|---|---|
| `CRYPTO_SW_ID` | 4 | Placeholder for software encryption. Every field of its value is zero. |
| `CRYPTO_RESERVED_5` | 5 | Never create it. |
| `APFS_UNASSIGNED_CRYPTO_ID` | `~0` | Set on a fresh clone, which shares the original's crypto state until it is first written. |

### 13.4 Keybags (p. 144–149)

**`kb_locker_t`** (16-byte header, then entries):

| Off | Size | Field | Rule |
|---|---|---|---|
| 0 | 2 | `kl_version` | `APFS_KEYBAG_VERSION` = 2. Version 1 is a prototype; treat it as a bug. |
| 2 | 2 | `kl_nkeys` | Number of entries. |
| 4 | 4 | `kl_nbytes` | Bytes of entries. |
| 8 | 8 | `padding` | |
| 16 | … | `kl_entries[]` | |

**`keybag_entry_t`** (24-byte header, then data):

| Off | Size | Field | Rule |
|---|---|---|---|
| 0 | 16 | `ke_uuid` | In the container keybag: a volume UUID. In a volume keybag: a user's Open Directory UUID. |
| 16 | 2 | `ke_tag` | See below. |
| 18 | 2 | `ke_keylen` | Less than `APFS_VOL_KEYBAG_ENTRY_MAX_SIZE` (512). |
| 20 | 4 | `padding` | |
| 24 | n | `ke_keydata` | |

**SPEC-SILENT:** the alignment between entries. UNVERIFIED-memory: each entry
is padded to 16 bytes.

`media_keybag_t` is an `obj_phys_t` (`mk_obj`) followed by a `kb_locker_t`
(`mk_locker`). The object type is `'keys'` for the container keybag and
`'recs'` for a volume keybag.

**Keybag tags:**

| Tag | Name | Data |
|---|---|---|
| 0 | `UNKNOWN` | Never on disk. Apple uses it as a wildcard in memory. |
| 1 | `RESERVED_1` | Keep. |
| 2 | `VOLUME_KEY` | Container keybag only: the wrapped VEK. |
| 3 | `VOLUME_UNLOCK_RECORDS` | Container keybag: a `prange_t` locating the volume keybag. Volume keybag: a wrapped KEK. macOS only. |
| 4 | `VOLUME_PASSPHRASE_HINT` | Volume keybag only. Plain text, macOS only. |
| 5 | `WRAPPING_M_KEY` | iOS. |
| 6 | `VOLUME_M_KEY` | iOS. |
| 0xF8 | `RESERVED_F8` | Keep. |

The personal recovery key uses the fixed user UUID
`EBC6C064-0000-11AA-AA11-00306543ECAC`.

**Unlock chain (p. 136–137):**

1. Unwrap the container keybag with RFC 3394 AES key wrap, using the container
   UUID.
2. Find the entry with tag `VOLUME_KEY` and the volume's UUID: this is the
   wrapped VEK. The entry with tag `VOLUME_UNLOCK_RECORDS` gives the volume
   keybag's location.
3. Unwrap the volume keybag with RFC 3394, using the volume UUID.
4. Find the user's `VOLUME_UNLOCK_RECORDS` entry: this is the wrapped KEK.
5. Unwrap the KEK with the password, then the VEK with the KEK, both with
   RFC 3394.
6. Decrypt FS-tree blocks and file data with AES-XTS keyed by the VEK. For
   file data, the tweak is the `crypto_id`.

Gaps in this chain:

- **AMBIGUOUS / SPEC-SILENT:** "unwrap the keybag using the UUID" cannot be
  RFC 3394 as written, because a 16-byte UUID is not a wrapped key. The keybag
  bytes are in fact encrypted, by some scheme keyed from the UUID, which the
  AFSR does not specify.
- **SPEC-SILENT:** how a password becomes a key (KDF, salt, iteration count).
  The KEK and VEK blobs inside `ke_keydata` have a structure the AFSR does
  not give.

Both are the domain of security.md, and they block software-FileVault
interoperability until they can be documented from allowed sources.

---

## 14. Space manager (AFSR p. 159–163)

The chapter consists almost entirely of declarations, with "no overview
available" for most items. Everything below about meaning, beyond the field
names, is **SPEC-SILENT** unless marked OBSERVED.

### 14.1 `spaceman_phys_t` (ephemeral; 2520 bytes)

| Off | Size | Field |
|---|---|---|
| 0 | 32 | `sm_o`. OBSERVED-26.3: `0x80000005`, oid 1024. |
| 32 | 4 | `sm_block_size` |
| 36 | 4 | `sm_blocks_per_chunk` |
| 40 | 4 | `sm_chunks_per_cib` |
| 44 | 4 | `sm_cibs_per_cab` |
| 48 | 96 | `sm_dev[2]` (`spaceman_device_t`: index 0 = `SD_MAIN`, 1 = `SD_TIER2`) |
| 144 | 4 | `sm_flags` (`SM_FLAG_VERSIONED` 0x1) |
| 148 | 4 | `sm_ip_bm_tx_multiplier` |
| 152 | 8 | `sm_ip_block_count` |
| 160 | 4 | `sm_ip_bm_size_in_blocks` |
| 164 | 4 | `sm_ip_bm_block_count` |
| 168 | 8 | `sm_ip_bm_base` |
| 176 | 8 | `sm_ip_base` |
| 184 | 8 | `sm_fs_reserve_block_count` |
| 192 | 8 | `sm_fs_reserve_alloc_count` |
| 200 | 120 | `sm_fq[3]` (`spaceman_free_queue_t`: `SFQ_IP` 0, `SFQ_MAIN` 1, `SFQ_TIER2` 2) |
| 320 | 2 | `sm_ip_bm_free_head` |
| 322 | 2 | `sm_ip_bm_free_tail` |
| 324 | 4 | `sm_ip_bm_xid_offset` |
| 328 | 4 | `sm_ip_bitmap_offset` |
| 332 | 4 | `sm_ip_bm_free_next_offset` |
| 336 | 4 | `sm_version` |
| 340 | 4 | `sm_struct_size` |
| 344 | 2176 | `sm_datazone` (`[2][8]` of `spaceman_allocation_zone_info_phys_t`) |

OBSERVED-26.3 on a 10240-block, 4 KiB container (checks: our layout's size
equals `sm_struct_size` = 2520; `sm_version` = 1; `sm_flags` = 1):

| Field | Value | Derivation |
|---|---|---|
| `blocks_per_chunk` | 32768 | One bitmap block's bits (4096 × 8). |
| `chunks_per_cib` | 126 | (4096 − 40) ÷ 32, rounded down (our derivation). |
| `cibs_per_cab` | 507 | (4096 − 40) ÷ 8, rounded down (our derivation). |
| `sm_dev[0]` | block_count 10240, chunk_count 1, cib_count 1, cab_count 0, free_count 10075, addr_offset 2568 | |
| `ip_bm_tx_multiplier` | 16 | Equals `SPACEMAN_IP_BM_TX_MULTIPLIER`. |
| `ip_block_count` | 6 | |
| `ip_bm_size_in_blocks` | 1 | |
| `ip_bm_block_count` | 16 | |
| `ip_bm_base` | 133 | |
| `ip_base` | 149 | |
| Free-queue node limits | IP 1, MAIN 3 | |

The blocks at 133–134 and 150 and 152 held data with no object header, so they
are presumably the bitmaps. UNVERIFIED-memory: `sm_addr_offset` is the byte
offset of the CIB/CAB address array inside this structure, and 2568 would be
the end of the structure rounded up. Note that 2568 lies past 2520, so this
needs checking. **SPEC-SILENT:** how chunk counts and the CIB/CAB hierarchy
scale. When a device needs more CIBs than fit in the spaceman block, CABs are
used (cab_count > 0).

### 14.2 Subordinate structures

**`spaceman_device_t`** (48 bytes):

| Off | Size | Field |
|---|---|---|
| 0 | 8 | `sm_block_count` |
| 8 | 8 | `sm_chunk_count` |
| 16 | 4 | `sm_cib_count` |
| 20 | 4 | `sm_cab_count` |
| 24 | 8 | `sm_free_count` |
| 32 | 4 | `sm_addr_offset` |
| 36 | 4 | `sm_reserved` |
| 40 | 8 | `sm_reserved2` |

**`spaceman_free_queue_t`** (40 bytes):

| Off | Size | Field |
|---|---|---|
| 0 | 8 | `sfq_count` |
| 8 | 8 | `sfq_tree_oid`. Ephemeral B-tree of subtype `SPACEMAN_FREE_QUEUE`. |
| 16 | 8 | `sfq_oldest_xid` |
| 24 | 2 | `sfq_tree_node_limit` |
| 26 | 2 | `sfq_pad16` |
| 28 | 4 | `sfq_pad32` |
| 32 | 8 | `sfq_reserved` |

**Free-queue tree records:**

- Key `spaceman_free_queue_key_t` (16 bytes): `sfqk_xid`, then `sfqk_paddr`.
- Value: a u64 block count. A ghost entry means a count of 1.
- `spaceman_free_queue_entry_t` is the key followed by the count.

**`chunk_info_t`** (32 bytes):

| Off | Size | Field |
|---|---|---|
| 0 | 8 | `ci_xid` |
| 8 | 8 | `ci_addr` |
| 16 | 4 | `ci_block_count` |
| 20 | 4 | `ci_free_count` |
| 24 | 8 | `ci_bitmap_addr` |

**SPEC-SILENT:** whether `CI_COUNT_MASK` (`0x000fffff`) and
`CI_COUNT_RESERVED_MASK` (`0xfff00000`) apply to `ci_block_count`,
`ci_free_count`, or both.

**`chunk_info_block_t`** (CIB, physical, type 7):

| Off | Size | Field |
|---|---|---|
| 0 | 32 | Header |
| 32 | 4 | `cib_index` |
| 36 | 4 | `cib_chunk_info_count` |
| 40 | 32×n | `cib_chunk_info[]` |

**`cib_addr_block_t`** (CAB, type 6):

| Off | Size | Field |
|---|---|---|
| 0 | 32 | Header |
| 32 | 4 | `cab_index` |
| 36 | 4 | `cab_cib_count` |
| 40 | 8×n | `cab_cib_addr[]` |

**Allocation zones:**

| Structure | Size | Layout |
|---|---|---|
| `spaceman_allocation_zone_boundaries_t` | 16 | `saz_zone_start`, `saz_zone_end` (u64 each) |
| `spaceman_allocation_zone_info_phys_t` | 136 | Current boundaries (16), previous boundaries [7] (112), `saz_zone_id` u16, `saz_previous_boundary_index` u16, `saz_reserved` u32 |
| `spaceman_datazone_info_phys_t` | 2176 | `[SD_COUNT=2][SM_DATAZONE_ALLOCZONE_COUNT=8]` |

`SM_ALLOCZONE_INVALID_END_BOUNDARY` = 0.

**Internal-pool constants:**

| Constant | Value |
|---|---|
| `SPACEMAN_IP_BM_TX_MULTIPLIER` | 16 |
| `SPACEMAN_IP_BM_INDEX_INVALID` | 0xffff |
| `SPACEMAN_IP_BM_BLOCK_COUNT_MAX` | 0xfffe |

**SPEC-SILENT, and the largest format gap after encryption.** The AFSR does
not give the meaning of:

- the internal pool: what lives there, and how its bitmap blocks rotate
  across transactions;
- the `ip_bm_*_offset` fields;
- the bitmap bit order (UNVERIFIED-memory: bit *n* is block *n*, with the
  least significant bit first);
- how a bit of 1 versus 0 maps to used versus free;
- the free-queue lifecycle, meaning when entries move from the free queue into
  the bitmap;
- allocation zones.

All of these must be established from images made by macOS and checked with
Apple's `fsck_apfs` (see test-plan.md), never guessed.

---

## 15. Reaper (AFSR p. 164–168)

These are mostly bare declarations.

**`nx_reaper_phys_t`** (ephemeral; 112 bytes, then a state buffer):

| Off | Size | Field | Notes |
|---|---|---|---|
| 0 | 32 | `nr_o` | OBSERVED-26.3: `0x80000011`. |
| 32 | 8 | `nr_next_reap_id` | |
| 40 | 8 | `nr_completed_id` | |
| 48 | 8 | `nr_head` | oid of the first reap list. |
| 56 | 8 | `nr_tail` | oid of the last reap list. |
| 64 | 4 | `nr_flags` | `NR_BHM_FLAG` 0x1 must always be set. `NR_CONTINUE` 0x2 means an object is mid-reap. |
| 68 | 4 | `nr_rlcount` | |
| 72 | 4 | `nr_type` | |
| 76 | 4 | `nr_size` | |
| 80 | 8 | `nr_fs_oid` | |
| 88 | 8 | `nr_oid` | |
| 96 | 8 | `nr_xid` | |
| 104 | 4 | `nr_nrle_flags` | |
| 108 | 4 | `nr_state_buffer_size` | |
| 112 | n | `nr_state_buffer[]` | |

**ERRATUM:** the declaration on p. 164 is typeset out of order. We read it as
`u32 nr_state_buffer_size; u8 nr_state_buffer[]`.

**`nx_reap_list_phys_t`** (64-byte header):

| Off | Size | Field |
|---|---|---|
| 0 | 32 | Header |
| 32 | 8 | `nrl_next` |
| 40 | 4 | `nrl_flags` |
| 44 | 4 | `nrl_max` |
| 48 | 4 | `nrl_count` |
| 52 | 4 | `nrl_first` |
| 56 | 4 | `nrl_last` |
| 60 | 4 | `nrl_free` |
| 64 | 40×n | Entries |

`NRL_INDEX_INVALID` = `0xffffffff`.

**`nx_reap_list_entry_t`** (40 bytes):

| Off | Size | Field |
|---|---|---|
| 0 | 4 | `nrle_next` |
| 4 | 4 | `nrle_flags` |
| 8 | 4 | `nrle_type` |
| 12 | 4 | `nrle_size` |
| 16 | 8 | `nrle_fs_oid` |
| 24 | 8 | `nrle_oid` |
| 32 | 8 | `nrle_xid` |

Entry flags: `VALID` 0x1, `REAP_ID_RECORD` 0x2, `CALL` 0x4, `COMPLETION` 0x8,
`CLEANUP` 0x10.

**Reap state structures:**

`omap_reap_state_t`: `omr_phase` u32, then `omr_ok` (`omap_key_t`).
**SPEC-SILENT:** packing. Natural alignment gives 24 bytes with 4 bytes of
padding after the phase; packed would give 20.

`omap_cleanup_state_t` (56 bytes):

| Off | Size | Field | Meaning |
|---|---|---|---|
| 0 | 4 | `omc_cleaning` | Non-zero means the structure is valid. |
| 4 | 4 | `omc_omsflags` | The snapshot's `oms_flags`. |
| 8 | 8 | `omc_sxidprev` | Snapshot before the ones being deleted. |
| 16 | 8 | `omc_sxidstart` | First snapshot being deleted. |
| 24 | 8 | `omc_sxidend` | Last snapshot being deleted. |
| 32 | 8 | `omc_sxidnext` | Snapshot after the ones being deleted. |
| 40 | 16 | `omc_curkey` | Next omap key to examine. |

`apfs_reap_state_t` (packed, 20 bytes): `last_pbn` u64, `cur_snap_xid` u64,
`phase` u32.

Volume reaper phases: `START` 0, `SNAPSHOTS` 1, `ACTIVE_FS` 2, `DESTROY_OMAP`
3, `DONE` 4.

**SPEC-SILENT:** the whole reaper protocol: which state structure goes in the
buffer for which `nr_type`, how lists are chained, and when entries are
reclaimed.

OBSERVED-26.3: `newfs` creates an idle reaper. Our first milestones can
therefore treat a non-idle reaper as "mount read-only and let macOS finish".

---

## 16. Encryption rolling, Fusion, general bitmaps (AFSR p. 169–173)

All declarations, with no prose.

**`er_state_phys_header_t`** (40 bytes): `obj_phys_t`, then `ersb_magic` u32
(`ER_MAGIC` `'FLAB'`), then `ersb_version` u32 (`ER_VERSION` 1).

**`er_state_phys_t`** (current version; 128 bytes):

| Off | Size | Field |
|---|---|---|
| 0 | 40 | Header |
| 40 | 8 | `ersb_flags` |
| 48 | 8 | `ersb_snap_xid` |
| 56 | 8 | `ersb_current_fext_obj_id` |
| 64 | 8 | `ersb_file_offset` |
| 72 | 8 | `ersb_progress` |
| 80 | 8 | `ersb_total_blk_to_encrypt` |
| 88 | 8 | `ersb_blockmap_oid` |
| 96 | 8 | `ersb_tidemark_obj_id` |
| 104 | 8 | `ersb_recovery_extents_count` |
| 112 | 8 | `ersb_recovery_list_oid` |
| 120 | 8 | `ersb_recovery_length` |

**`er_state_phys_v1_t`** (128 bytes, then the checksum array):

| Off | Size | Field |
|---|---|---|
| 0 | 40 | Header |
| 40 | 8 | `ersb_flags` |
| 48 | 8 | `ersb_snap_xid` |
| 56 | 8 | `ersb_current_fext_obj_id` |
| 64 | 8 | `ersb_file_offset` |
| 72 | 8 | `ersb_fext_pbn` |
| 80 | 8 | `ersb_paddr` |
| 88 | 8 | `ersb_progress` |
| 96 | 8 | `ersb_total_blk_to_encrypt` |
| 104 | 8 | `ersb_blockmap_oid` |
| 112 | 4 | `ersb_checksum_count` |
| 116 | 4 | `ersb_reserved` |
| 120 | 8 | `ersb_fext_cid` |
| 128 | n | `ersb_checksum[]` |

**ERRATUM:** the v1 typedef names the wrong struct.

**AMBIGUOUS:** `ER_VERSION` is 1, yet two layouts exist. Which `ersb_version`
value selects which layout is unclear.

**Encryption-rolling flags:**

| Value | Name |
|---|---|
| 0x1 | `ENCRYPTING` |
| 0x2 | `DECRYPTING` |
| 0x4 | `KEYROLLING` |
| 0x8 | `PAUSED` |
| 0x10 | `FAILED` |
| 0x20 | `CID_IS_TWEAK` |
| 0x40 | `FREE_1` |
| 0x80 | `FREE_2` |
| 0xF00 | Checksum block-size field (shift 8) |
| 0x3000 | Phase field (shift 12) |
| 0x4000 | `FROM_ONEKEY` |

**Phases:** `OMAP_ROLL` 1, `DATA_ROLL` 2, `SNAP_ROLL` 3.

**Checksum block-size codes:** 0 = 512 B, 1 = 2 KiB, 2 = 4 KiB, 3 = 8 KiB,
4 = 16 KiB, 5 = 32 KiB, 6 = 64 KiB. (There is no 1 KiB code, as printed.)

**Other encryption-rolling constants:**

| Constant | Value |
|---|---|
| `ER_CHECKSUM_LENGTH` | 8 |
| `ER_MAX_CHECKSUM_COUNT_SHIFT` | 16 |
| `ER_CUR_CHECKSUM_COUNT_MASK` | `0xffff` |

**Encryption-rolling support objects:**

| Structure | Size | Layout |
|---|---|---|
| `er_recovery_block_phys_t` | 48 + data | Header, `erb_offset` u64, `erb_next_oid`, `erb_data[]` |
| `gbitmap_phys_t` | 56 | Header, `bm_tree_oid`, `bm_bit_count`, `bm_flags` |
| `gbitmap_block_phys_t` | 32 + data | Header, `bmb_field[]` (u64) |

**Fusion structures:**

**`fusion_wbc_phys_t`** (104 bytes):

| Off | Size | Field |
|---|---|---|
| 0 | 32 | `fwp_objHdr` |
| 32 | 8 | `fwp_version` |
| 40 | 8 | `fwp_listHeadOid` |
| 48 | 8 | `fwp_listTailOid` |
| 56 | 8 | `fwp_stableHeadOffset` |
| 64 | 8 | `fwp_stableTailOffset` |
| 72 | 4 | `fwp_listBlocksCount` |
| 76 | 4 | `fwp_reserved` |
| 80 | 8 | `fwp_usedByRC` |
| 88 | 16 | `fwp_rcStash` (`prange_t`) |

**`fusion_wbc_list_entry_t`** (24 bytes): `fwle_wbcLba`, `fwle_targetLba`,
`fwle_length`.

**`fusion_wbc_list_phys_t`** (64-byte header):

| Off | Size | Field |
|---|---|---|
| 0 | 32 | Header |
| 32 | 8 | `fwlp_version` |
| 40 | 8 | `fwlp_tailOffset` |
| 48 | 4 | `fwlp_indexBegin` |
| 52 | 4 | `fwlp_indexEnd` |
| 56 | 4 | `fwlp_indexMax` |
| 60 | 4 | `fwlp_reserved` |
| 64 | … | Entries |

**Fusion middle tree.** The key is a `paddr_t`. The value `fusion_mt_val_t`
(16 bytes) is `fmv_lba` (`paddr_t`), `fmv_length` u32 and `fmv_flags` u32,
with flags `DIRTY` 0x1 and `TENANT` 0x2. The tree tracks which tier-2 (HDD)
blocks are cached on the SSD. For read caching the data is on both devices;
for write caching it is on the SSD only, with space reserved on the HDD.

**Tier-2 addressing.** A tier-2 block address has the bit
`0x4000000000000000 >> log2(block_size)` set, which is bit 50 for 4 KiB
blocks (our arithmetic). The `FUSION_BLKNO()` macro sets that bit.

**SPEC-SILENT:** the semantics of all of the above. Fusion is out of scope
for every planned milestone (roadmap.md); we will parse and refuse it.

---

## 17. Sealed volumes (AFSR p. 150–158)

A sealed volume must meet all of the following:

- role `SYSTEM`;
- `APFS_INCOMPAT_SEALED_VOLUME` set;
- `apfs_integrity_meta_oid` non-zero;
- `apfs_fext_tree_oid` non-zero;
- an FS tree with both `BTREE_HASHED` and `BTREE_NOHEADER` set.

The FS tree then behaves like a Merkle tree that also stores its data.

**`integrity_meta_phys_t`** (packed, 128 bytes):

| Off | Size | Field | Rule |
|---|---|---|---|
| 0 | 32 | `im_o` | |
| 32 | 4 | `im_version` | 1 or 2 (`INVALID` 0, `HIGHEST` = 2). |
| 36 | 4 | `im_flags` | `APFS_SEAL_BROKEN` (bit 0). |
| 40 | 4 | `im_hash_type` | `apfs_hash_type_t` (below). |
| 44 | 4 | `im_root_hash_offset` | Byte offset of the root hash from the start of this object. |
| 48 | 8 | `im_broken_xid` | The xid that broke the seal, else 0. |
| 56 | 72 | `im_reserved[9]` | Present from version 2. |

**Hash types (`apfs_hash_type_t`):**

| Value | Algorithm | Size |
|---|---|---|
| 1 | SHA-256 (the default) | 32 |
| 2 | SHA-512/256 | 32 |
| 3 | SHA-384 | 48 |
| 4 | SHA-512 | 64 |

`APFS_HASH_MAX_SIZE` = 64.

**ERRATUM:** the heading for version 2 is printed as
`INTEGRITY_META_VERSION_1`.

**SPEC-SILENT:** what the root hash covers. Presumably it is the hash of the
FS tree's root node. Also unstated: where it sits relative to
`im_reserved`, and how it relates to the signed `root_hash` that the boot
chain verifies. That relationship belongs in security.md and is tied to
Apple's signing keys.

**File-extent tree for sealed volumes:**

- Key `fext_tree_key_t` (16 bytes): `private_id`, then `logical_addr`. There
  is no `j_key_t` header.
- Value `fext_tree_val_t` (16 bytes): `len_and_flags` (same masks as file
  extents), then `phys_block_num`.

There is no `crypto_id`, so sealed volumes are not per-extent encrypted.

**File-info records** (type 13):

- Key `j_file_info_key_t`: `hdr`, then `info_and_lba`. Bits 0–55 are the LBA
  (a `paddr_t`, mask `0x00ffffffffffffff`); bits 56–63 are the info type
  (shift 56). The only info type is `APFS_FILE_INFO_DATA_HASH` = 1.
- Value: a union containing `j_file_data_hash_val_t`, which holds
  `hashed_len` u16 (in blocks), `hash_size` u8 (must match the hash type), and
  the `hash[]` bytes.

**ERRATUM:** both typedefs (p. 155–156) name the wrong struct.

**AMBIGUOUS:** the value text tells the reader to look up the type in
`j_file_info_val_t`; the type actually lives in the key.

**SPEC-SILENT:**

- whether `info_and_lba` holds a physical LBA or a logical file offset in
  blocks;
- the hash input (raw blocks, or decompressed data?);
- the maximum `hashed_len`;
- how file-info records relate to fext-tree records.

All of these must be established on a macOS system-volume image.

---

## 18. Fletcher-64 checksum

**SPEC-SILENT in the AFSR.** The reference names the checksum "Fletcher 64"
(p. 11, 22) but gives **no algorithm, no modulus, no word size and no
treatment of the checksum field**. The algorithm below was confirmed
empirically. Our own implementation matched `o_cksum` on all 23 headered
objects of the OBSERVED-26.3 image: superblocks, checkpoint maps, the space
manager, the reaper, the omaps, B-tree nodes, CIBs and the volume superblock.
It must be re-confirmed on 64 KiB-block containers.

In prose:

1. Take the object's bytes, the whole block or blocks, **excluding** the first
   8 bytes, which hold `o_cksum` itself.
2. Read those bytes as consecutive little-endian 32-bit words.
3. Keep two running sums, *a* and *b*, both starting at 0. For each word *w*
   in order, set *a* = (*a* + *w*) mod (2³² − 1), then *b* = (*b* + *a*) mod
   (2³² − 1).
4. Compute the first check value:
   *c₁* = (2³² − 1) − ((*a* + *b*) mod (2³² − 1)).
5. Compute the second check value:
   *c₂* = (2³² − 1) − ((*a* + *c₁*) mod (2³² − 1)).
6. The stored checksum is the 64-bit little-endian value (*c₂* << 32) | *c₁*.
   That is, bytes 0–3 of `o_cksum` hold *c₁* and bytes 4–7 hold *c₂*.

**Verifying.** An implementation verifies an object by recomputing the
checksum and comparing it with `o_cksum`. It could also run steps 2–3 over the
whole block, checksum included, and test that both sums come to 0 modulo
2³² − 1. That alternative is UNVERIFIED-memory; the recompute-and-compare
method is what we tested.

**Objects without headers** (`OBJ_NOHEADER`, `BTNODE_NOHEADER`) have no
checksum. OBSERVED-26.3: the four non-zero header-less blocks were the
bitmaps. **SPEC-SILENT:** what guarantees integrity for header-less nodes. On
sealed volumes it is the parent's hash.

**Arithmetic note.** A sum of two values below 2³² − 1 fits in 64 bits, so a
64-bit accumulator with a modulo on every step is exact. An implementation may
defer the modulo for speed, provided it cannot overflow.

---

## 19. Summary of spec gaps that need testing against macOS

These are the gaps that block implementation, in priority order:

1. **Space manager.** Bitmap semantics, the internal pool, the free-queue
   lifecycle and the CIB/CAB scaling rules (§14). This is mandatory for
   read-write, and the AFSR documents only the declarations.
2. **Directory hash details** (§8.3): NUL inclusion, UTF-32 byte order,
   case folding, the Unicode version, which volumes use hashed keys, and the
   mask erratum.
3. **Xfield alignment and accounting** (§9).
4. **Checkpoint layout of multi-block ephemeral objects**, and the sizing
   formula for the checkpoint areas (§3, §4).
5. **Ordering of non-FS trees and of compound FS keys** (§6.1, §8.1).
6. **Sealed volumes:** root-hash coverage and file-info semantics (§17).
7. **Keybag encryption and the KEK/VEK blob formats** (§13.4). The AFSR's
   description cannot be implemented as written.
8. **Reaper and encryption-rolling protocols** (§15, §16): we will refuse to
   write when either is active.
9. **Things the AFSR never mentions:** decmpfs, resource forks, and any
   on-disk change after macOS 11. The AFSR's newest revision predates macOS
   12–26, so newer flags may appear on 26.5 images; our parser must treat
   unknown bits as the AFSR's feature-flag rules say (§3, §7).

## Sources

| Source | Date read | Licence / status | Covers |
|---|---|---|---|
| Apple Inc., *Apple File System Reference*, revision 2020-06-22, 181 pp., <https://developer.apple.com/support/downloads/Apple-File-System-Reference.pdf> (SHA-256 `74c3db584971aea2b11549ca25799ead824e1bd8994e94cd3f8665ce5aea79cc`; server Last-Modified 2026-01-30) | 2026-12-20, read in full | Apple published developer documentation. Field names and constants used for interoperability; prose rewritten in our own words. | Every structure in this file. |
| OBSERVED-26.3: an APFS container made on this machine with `hdiutil create -size 40m -fs APFS -layout NONE` (macOS 26.3 build 25D125; formatter `newfs_apfs (2632.80.1.0.1)`), read raw with our own scripts | 2026-12-20 | Our own observation of Apple's software output, with no disassembly | Fletcher-64 confirmation; storage classes; omap and tree flags; checkpoint ring layout; `nx_ephemeral_info`; `cp_key_os_version_t` encoding; spaceman sizes; the omap-tree, snapshot-meta-tree and `nx_fs_oid` errata |
| GRAPHYX `Docs/design/apfs/test-plan.md`, `security.md`, `behaviour.md`, `roadmap.md`, `architecture.md` (sibling deliverables) | — | BSD-2-Clause | Cross-references only |

No GPL-licensed material was consulted for this file.
