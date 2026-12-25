<!-- SPDX-License-Identifier: BSD-2-Clause -->
<!-- Copyright (c) 2026 The GRAPHYX Authors -->

# APFS security: encryption, FileVault and the signed system volume

Status: research. All sources read 2026-12-20 unless marked otherwise.
Short names used below:

- **REF**: Apple File System Reference, edition dated 2020-06-22 (the edition
  served at developer.apple.com on 2026-12-20). Page numbers are the PDF's
  printed page numbers.
- **PSG**: the Apple Platform Security Guide (support.apple.com/guide/security).
- Markers: `SPEC-SILENT:` means no allowed source answers the question.
  `AMBIGUOUS:` means a source can be read two ways. `UNVERIFIED-memory` means
  the statement comes from prior knowledge and was not re-read this session.
  `GPL-observed` means the fact was seen only in a GPL project.

REF dates from 2020, while the parity target is macOS 26.5. Anything Apple has
added since 2020 is undocumented in REF. Treat every claim here as "true as of
REF 2020" until an image made by macOS 26.5 confirms it.

## 1. The scope REF gives itself

REF documents **software encryption only**. It says, in its own words:
hardware encryption is used for internal storage on devices that support it,
including macOS with a T2 chip and iOS devices; software encryption is used for
external storage and for internal storage on devices without hardware
encryption; and "This document describes only software encryption" (REF
p.135, "Encryption"). Volumes with per-file keys require hardware encryption,
so REF's unlock steps cover only `APFS_FS_ONEKEY` volumes (REF p.136,
"Accessing Encrypted Objects").

That scope already sets the parity boundary. See section 7.

## 2. The key hierarchy

- **VEK** (volume encryption key): the default key for encrypted content on a
  volume. It encrypts both the file-system tree and the file data (REF p.135).
- **KEK** (key encryption key): unwraps the VEK. The KEK itself is unwrapped by
  one of: a user password, the personal recovery key, the institutional
  recovery key (which lets a corporate master key unwrap the KEK), or the
  iCloud recovery key. REF does not describe the iCloud recovery key (REF
  p.135).
- The unlock chain is password → KEK → VEK → the B-tree and the file data
  (REF p.135).

On Apple silicon and T2 Macs, PSG ("Volume encryption with FileVault in
macOS") adds the following:
- every APFS volume has a VEK, wrapped by a KEK;
- with FileVault on, the KEK is protected by the user's password combined with
  the hardware UID;
- with FileVault off, the VEK is protected only by the hardware UID inside the
  Secure Enclave;
- all VEKs are also wrapped by a media key that the Secure Enclave can erase.

## 3. Keybags (on-disk)

### 3.1 Structures (REF pp.144–149)

- `media_keybag_t` = `obj_phys_t mk_obj` + `kb_locker_t mk_locker`. This is a
  container-layer object.
- `kb_locker_t`:
  - `kl_version` u16, which must be `APFS_KEYBAG_VERSION` = 2. Version 1 was a
    prototype layout and counts as a bug if found.
  - `kl_nkeys` u16.
  - `kl_nbytes` u32: the size of the entries.
  - `padding[8]`: zero on create, preserved on modify.
  - the `kl_entries[]` array.
- `keybag_entry_t`:
  - `ke_uuid` (16 bytes): a volume UUID in the container keybag, a user UUID
    in a volume keybag.
  - `ke_tag` u16.
  - `ke_keylen` u16, which must be less than
    `APFS_VOL_KEYBAG_ENTRY_MAX_SIZE` (512).
  - `padding[4]`.
  - the `ke_keydata[]` bytes.
  - SPEC-SILENT: whether entries are aligned or padded between each other
    inside `kl_entries`. REF gives no stride rule. Confirm it on macOS images.
- `APFS_FV_PERSONAL_RECOVERY_KEY_UUID` = `EBC6C064-0000-11AA-AA11-00306543ECAC`.

### 3.2 Tags (REF pp.147–149)

| Tag | Value | Meaning |
|-----|-------|---------|
| `KB_TAG_UNKNOWN` | 0 | Never on disk. Free for use in memory as a wildcard. |
| `KB_TAG_RESERVED_1` | 1 | Do not create. Preserve if found. |
| `KB_TAG_VOLUME_KEY` | 2 | Container keybag only: a wrapped VEK. |
| `KB_TAG_VOLUME_UNLOCK_RECORDS` | 3 | In the container keybag, a `prange_t` that locates the volume keybag. In a volume keybag, a wrapped KEK. macOS only. |
| `KB_TAG_VOLUME_PASSPHRASE_HINT` | 4 | Volume keybag only: the password hint in plain text. macOS only. |
| `KB_TAG_WRAPPING_M_KEY` | 5 | iOS only: a key that wraps a media key. |
| `KB_TAG_VOLUME_M_KEY` | 6 | iOS only. |
| `KB_TAG_RESERVED_F8` | 0xF8 | Do not create. Preserve if found. |

### 3.3 Where keybags live and how they are protected

- The container keybag is at `nx_keylocker` (a `prange_t`) in
  `nx_superblock_t` (REF "nx_keylocker"; p.135).
- REF says keybags are "encrypted using the UUID of the container or volume"
  (REF p.136). Erasing the UUID therefore destroys access. For a container,
  this means every checkpoint copy of the superblock plus the copy at block 0.
- REF's unlock steps say to unwrap the keybag with the UUID "according to the
  algorithm described in RFC 3394" (REF p.136, steps 2 and 5).
  - AMBIGUOUS: a 16-byte UUID used as the key to encrypt a whole block-sized
    keybag does not match how RFC 3394 key wrap is normally used.
  - Third-party implementations treat the keybag block as AES-XTS-encrypted,
    with the UUID used as both XTS key halves and the block's address as the
    tweak (GPL-observed, apfs-fuse; UNVERIFIED-memory).
  - We must settle this against a real encrypted external disk before writing
    code. REF's wording alone is not enough to build it.
- The keydata of a wrapped VEK or KEK is not a bare RFC 3394 blob. Third-party
  readers parse a DER-encoded wrapper that holds the wrapped key and, for a
  KEK, PBKDF2 parameters such as salt and iteration count (GPL-observed;
  UNVERIFIED-memory).
  - SPEC-SILENT: REF documents neither the wrapper encoding nor the
    password-to-key derivation.
  - SPEC-SILENT: REF does not state the KDF, salt, iteration count or the
    wrapping key size. "Password → KEK via PBKDF2" is not in REF or in PSG's
    FileVault page.

### 3.4 Unlock procedure (REF p.136, own words)

1. Read the container keybag at `nx_keylocker` and decrypt it with the
   container UUID.
2. Find the entry with the volume's UUID and `KB_TAG_VOLUME_KEY`. It holds the
   wrapped VEK.
3. Find the entry with the volume's UUID and `KB_TAG_VOLUME_UNLOCK_RECORDS`.
   It holds a `prange_t` that locates the volume keybag.
4. Decrypt the volume keybag with the volume UUID.
5. Find the entry with the user's Open Directory UUID and
   `KB_TAG_VOLUME_UNLOCK_RECORDS`. It holds the wrapped KEK.
   - For the personal recovery key, look up
     `APFS_FV_PERSONAL_RECOVERY_KEY_UUID` instead (REF p.137).
6. Unwrap the KEK with the password, then unwrap the VEK with the KEK. Both
   use RFC 3394 (REF p.136).

SPEC-SILENT: REF does not say how the institutional recovery key entry is
identified, for example by which UUID.

## 4. Encrypting metadata and file data

### 4.1 Volume flags and the metadata key

- `APFS_FS_UNENCRYPTED` (0x1): the volume is not encrypted.
- `APFS_FS_ONEKEY` (0x8): every file is encrypted with the VEK. This flag is
  macOS only; iOS always uses per-file keys (REF "Volume Flags").
- `apfs_meta_crypto` (`wrapped_meta_crypto_state_t`) in `apfs_superblock_t`
  describes the metadata key. On macOS that key is the VEK (REF
  "apfs_meta_crypto").
- `NX_CRYPTO_SW` (0x4) in the container flags: every
  `j_file_extent_val_t.crypto_id` is `CRYPTO_SW_ID`.
  - A container with no volumes never has this flag set.
  - When creating a volume in an empty container, decide between hardware and
    software encryption from the I/O Registry (REF "Container Flags").
  - SPEC-SILENT: which I/O Registry property to consult.

### 4.2 Object map flags

- `OMAP_VAL_ENCRYPTED` (0x4) on an omap value marks that object as encrypted.
- `OMAP_ENCRYPTING` (0x2) and `OMAP_DECRYPTING` are map-level flags for a
  transition in progress (REF "Object Map Value Flags", "Object Map Flags").

### 4.3 AES-XTS and the tweak

- The metadata (file-system tree) blocks are decrypted with the VEK as an
  AES-XTS key (REF p.137, step 1).
- File data is decrypted with the VEK as the AES-XTS key and `crypto_id` as
  the tweak (REF p.137, step 4). On ONEKEY volumes, `crypto_id` "contains the
  AES-XTS tweak value". On other volumes, it is the id of a
  `j_crypto_key_t` record (REF "j_file_extent_val_t", p.~105).
- The default `crypto_id` comes from `j_dstream_t.default_crypto_id`.
- `FEXT_CRYPTO_ID_IS_TWEAK` (0x01) exists as a constant (REF p.98, "File
  Extent Constants") with no prose.
- `ERSB_FLAG_CID_IS_TWEAK` exists in encryption rolling (REF p.171).

Gaps in REF:
- SPEC-SILENT: the XTS data-unit size, that is, whether the tweak advances per
  512-byte sector or per file-system block, and how it increments across an
  extent. Third-party readers use 512-byte units, with tweak = `crypto_id` +
  the 512-byte index within the extent (GPL-observed; UNVERIFIED-memory).
- SPEC-SILENT: the tweak used for metadata blocks. Likely the physical block
  address in 512-byte units (GPL-observed; UNVERIFIED-memory).
- SPEC-SILENT: the VEK length. AES-XTS-128 needs 32 bytes, split as two
  AES-128 keys. Confirm on real images.

### 4.4 Crypto state records (REF pp.137–143)

- `j_crypto_key_t` is just a `j_key_t` of type `APFS_TYPE_CRYPTO_STATE`.
- `j_crypto_val_t` = `refcnt` (u32) + `wrapped_crypto_state_t`. The record can
  be deleted when `refcnt` reaches 0.
  - AMBIGUOUS: REF declares `refcnt` as `uint32_t` in the struct but as
    `int32_t` in the field description.
- `wrapped_crypto_state_t` holds:
  - `major_version`: currently 5. Versions 4 and earlier belonged to the HFS+
    iOS layout.
  - `minor_version`: 0.
  - `cpflags`: no flags defined.
  - `persistent_class`.
  - `key_os_version`.
  - `key_revision`: 1 when created, +1 on each roll.
  - `key_len`: at most `CP_MAX_WRAPPEDKEYSIZE` = 128.
  - `persistent_key[]`.
- `wrapped_meta_crypto_state_t` has the same fields without the key, and a
  `unused` u16 in its place.
  - AMBIGUOUS: REF calls `minor_version` "The major version" in both structs,
    which reads like a typo.
- `cp_key_os_version_t` packing, using REF's own example: 18A391 is
  0x12410187. That is major version 18, letter 'A' and build 391, packed
  big-endian in a u32.
  - AMBIGUOUS: the prose says "two bytes … two bytes … four bytes", which adds
    up to 8 bytes in a 4-byte field. The worked example uses one byte, one
    byte and two bytes. Follow the example and confirm it on real images.
- Fixed ids (REF p.144):
  - `CRYPTO_SW_ID` = 4: a placeholder with all-zero fields, used under
    software encryption.
  - `CRYPTO_RESERVED_5` = 5: never create one.
  - `APFS_UNASSIGNED_CRYPTO_ID` = ~0: a clone keeps sharing the original's
    state until it is first modified, at which point it gets a new state
    record (REF p.144).

### 4.5 Data Protection classes (REF pp.142–143)

| Class | Value | Meaning |
|-------|-------|---------|
| `DIR_NONE` | 0 | iOS only: use the directory's default class. |
| `A` | 1 | complete |
| `B` | 2 | completeUnlessOpen |
| `C` | 3 | completeUntilFirstUserAuthentication |
| `D` | 4 | none |
| `F` | 6 | like D, but the key is never persisted |
| `M` | 14 | REF says "No overview available" |

- `CP_EFFECTIVE_CLASSMASK` = 0x1f. Other bits are reserved: write zero,
  preserve existing values.
- `j_inode_val_t.default_protection_class` is the per-directory default.
- PSG states that FileVault on Apple silicon and T2 Macs is "implemented with
  Data Protection Class C" (PSG, FileVault page).
- These classes only have meaning with per-file keys wrapped by Secure
  Enclave class keys. Software ONEKEY volumes record the class but get no
  per-class protection from it. SPEC-SILENT: what macOS writes in
  `persistent_class` on a software-encrypted external volume. Read it from a
  real image.

### 4.6 Per-file keys versus per-extent keys

- **Per-volume (ONEKEY)**: one VEK; `crypto_id` acts as the tweak. This is
  macOS software encryption and the only mode REF fully describes.
- **Per-file**: `crypto_id` names a `j_crypto_val_t` that holds a wrapped
  per-file key. These keys are wrapped by class keys held in the Secure
  Enclave (PSG, Data Protection chapter; UNVERIFIED-memory for the wording).
  REF says this mode requires hardware encryption.
- **Per-extent**: PSG describes per-extent keys on APFS for Data Protection
  (UNVERIFIED-memory; not re-read this session). REF has no per-extent
  structure beyond `crypto_id` on each extent.
  - SPEC-SILENT: how per-extent keys are stored.

## 5. Encryption rolling (REF pp.169–171)

REF lists the following with "No overview available" for each:
- `er_state_phys_t` and its v1 variant, which share the header `ersb_magic` =
  'FLAB' and `ersb_version` = 1;
- the phases `OMAP_ROLL` = 1, `DATA_ROLL` = 2 and `SNAP_ROLL` = 3;
- `er_recovery_block_phys_t`, `gbitmap_phys_t` and `gbitmap_block_phys_t`;
- block-size codes from 512 B to 64 KiB;
- the flags ENCRYPTING, DECRYPTING, KEYROLLING, PAUSED, FAILED, CID_IS_TWEAK,
  the CM block-size mask at bits 8–11, the phase mask at bits 12–13, and
  FROM_ONEKEY;
- `ER_CHECKSUM_LENGTH` = 8.

The volume superblock points to the rolling state through `apfs_er_state_oid`.

- SPEC-SILENT: the whole algorithm. That covers phase order, the checksum
  algorithm, the recovery-list semantics, how the tidemark is used, and resume
  after a crash.
- Decision: our implementation refuses to mount read-write any volume with
  `apfs_er_state_oid != 0`. It may mount read-only only after we have checked,
  on real images, that the mixed state can be read safely. We do not write
  rolling state at all: our tools encrypt a volume at creation, never in
  place.

## 6. Signed system volume (SSV) and sealing

### 6.1 Format (REF pp.150–158)

A sealed volume must meet all of these conditions:
- role `APFS_VOL_ROLE_SYSTEM`;
- `APFS_INCOMPAT_SEALED_VOLUME` set;
- `apfs_integrity_meta_oid` ≠ 0;
- `apfs_fext_tree_oid` ≠ 0;
- the fs-tree has `BTREE_HASHED` and `BTREE_NOHEADER` set.

The hashed B-tree:
- The root node has `BTREE_HASHED`; non-root nodes have `BTNODE_HASHED`.
- Non-leaf values are `btn_index_node_val_t` = child oid + a
  `binv_child_hash[64]`. A hash shorter than 64 bytes is followed by unused
  bytes (REF p.127).
- REF calls it Merkle-like, except that the nodes also hold data.
- SPEC-SILENT: the exact byte range that is hashed for a node (whole block?
  including or excluding the `obj_phys_t` checksum, given NOHEADER?). This is
  the single biggest blocker for writing our own seals that macOS accepts.

`integrity_meta_phys_t`:
- `im_version` (1 or 2);
- `im_flags`, where `APFS_SEAL_BROKEN` = 1<<0;
- `im_hash_type`;
- `im_root_hash_offset`: a byte offset of the root hash within this object;
- `im_broken_xid`: the transaction that broke the seal;
- `im_reserved[9]`, present in v2.
- AMBIGUOUS: REF labels the v2 constant `INTEGRITY_META_VERSION_1` in its
  heading (a doc typo).

Hash types:
- SHA-256 = 1 (the default), SHA-512/256 = 2, SHA-384 = 3, SHA-512 = 4.
- Sizes are 32, 32, 48 and 64 bytes.

The file extent (fext) tree:
- key `fext_tree_key_t` = private_id + logical_addr;
- value `fext_tree_val_t` = len_and_flags + phys_block_num;
- no flags are defined.
- SPEC-SILENT: why sealed volumes keep extents in a separate tree, presumably
  so that the hashed fs-tree is independent of physical placement, and whether
  the fs-tree still holds `APFS_TYPE_FILE_EXTENT` records.

File-info records:
- `j_file_info_key_t` = hdr + `info_and_lba`. The low 56 bits hold an LBA and
  the top 8 bits hold the type.
- `APFS_FILE_INFO_DATA_HASH` = 1, with value `j_file_data_hash_val_t` =
  `hashed_len` (in blocks, u16) + `hash_size` + `hash[]`.
- SPEC-SILENT: how file-data hashes are combined into the leaf record that the
  tree hash covers, and the segment size macOS uses.

### 6.2 Behaviour (PSG, "Signed system volume security")

- macOS 11 or later hashes data with SHA-256 on the read path, including
  metadata, and withholds data whose hash does not match.
- The root hash is "the seal", and Apple's signature covers it.
- Where the seal is verified:
  - on Apple silicon, the bootloader verifies the seal before the kernel
    starts;
  - on Intel Macs with T2, the bootloader passes the measurement and signature
    on, and the kernel verifies them before mounting root.
- If verification fails, startup halts.
- SSV boots from an APFS snapshot. Updates recompute the seal on the device
  and compare it with Apple's signed measurement.
- The system volume need not be encrypted. SSV cannot be disabled while
  FileVault is on.
- PSG says nothing about `csrutil authenticated-root`, `bless` or `kmutil`.

Repo evidence:
- `CSR_ALLOW_UNAUTHENTICATED_ROOT` (1<<11) exists at
  `Kernel/xnu/bsd/sys/csr.h:54`. This is the SIP bit that
  `csrutil authenticated-root disable` maps to (the mapping is
  UNVERIFIED-memory).
- `fs_snapshot_root()` / `SNAPSHOT_OP_ROOT` are at
  `Kernel/xnu/bsd/sys/snapshot.h:71,85`. This is the userland hook for
  "boot from this snapshot", which `bless --create-snapshot` relies on
  (UNVERIFIED-memory; Apple's `bless` man page was not fetched this session).

## 7. What GRAPHYX can and cannot do

### A. Reachable with our own code, our keys and corecrypto

The primitives exist in-tree, BSD-2-Clause (`Kernel/libcc_kext/LICENSE`):
- AES-XTS: `include/corecrypto/ccxts.h:41-42`, `src/modes/xts.c`;
- RFC 3394 key wrap: `include/corecrypto/ccwrap.h:22,24` (`cckw_wrap` / `cckw_unwrap`), plus the
  RFC 5649 padded variants `cckwp_*`, in `src/modes/kw.c`;
- PBKDF2: `include/corecrypto/ccpbkdf2.h:26`, `src/kdf/pbkdf2.c`;
- SHA-2: `include/corecrypto/ccsha2.h`. Which variants are present (SHA-512/256, SHA-384) was not
  checked; verify before relying on them.
- STATUS.md (GAP-15, lines ~982–987) records an open duplicate-symbol link
  problem between xnu and libcc_kext. The kext's crypto linkage depends on
  resolving it.

What this enables:
1. **Software-encrypted volumes (ONEKEY) on any disk**: create, read and
   write, with password, personal recovery key and hint entries. These are the
   volumes macOS makes on external drives ("Encrypt" in Disk Utility) and on
   Intel Macs without T2. Parity is achievable in both directions **once the
   SPEC-SILENT items in 3.3 and 4.3 are confirmed on real images** (keybag
   cipher, the DER wrapper, the KDF parameters, the XTS unit and the tweak).
2. **Reading user-password FileVault volumes on Intel Macs without T2**. These
   are software-encrypted, so the steps in 3.4 apply. Same caveats.
3. **Our own sealed volumes**: compute the hashed fs-tree, the fext tree and
   the integrity metadata with our own tools, and verify the seal in our own
   kext or booter against a root hash signed with **our** key. Whether macOS
   `fsck_apfs` accepts our seal is testable, but depends on the hash-coverage
   gap in 6.1.
4. **Reading Apple-sealed volumes as data**: no key is needed, because SSV is
   integrity, not confidentiality. We can verify the internal hash
   consistency, but not Apple's signature over the root hash. See B.
5. Recording the Data Protection class fields and preserving unknown
   tags and fields (REF's "preserve" rules).

### B. Tied to Apple hardware or Apple's signing keys (not achievable)

1. **Volumes on T2 and Apple silicon internal storage**: the KEK is bound to
   the Secure Enclave hardware UID, and the VEK is also wrapped by an
   SEP-held media key (PSG FileVault page). Keys "never directly exposed to
   the CPU". Without that hardware and the SEP firmware there is no route to
   the keys. We cannot decrypt these volumes when the disk is moved, or read
   them off another machine. On the original Mac, only macOS's SEP-mediated
   stack can unlock them.
2. **Per-file and per-extent keys and Data Protection classes A, B, C and F**
   as Apple implements them. These depend on class keys in the Secure Enclave.
   Out of scope, beyond preserving the records unchanged.
3. **iCloud recovery key**: REF does not document it. **Institutional
   recovery key**: the on-disk entry is not documented (SPEC-SILENT), and its
   use needs the organisation's private key. Reading such a volume with an
   institution's key is possible in principle, but the format is
   undocumented.
4. **Apple's SSV chain of trust**: iBoot's verification of the seal against
   Apple's signature, LocalPolicy and boot policy, personalization (APTicket,
   IMG4), and the Apple-signed measurement checked at update time. We cannot
   produce Apple-signed seals. So:
   - a GRAPHYX-written system volume can never pass Apple's secure boot as an
     Apple-sealed volume;
   - we cannot "re-seal" a modified macOS system volume;
   - booting macOS from a volume we modified needs the user to lower security
     (Reduced Security plus `csrutil authenticated-root disable`). That is a
     macOS-side user choice, not something we can do.
5. **Hardware AES engine paths**, where only the kernel touches internal
   storage (REF p.135). We use software XTS only.

### What parity means here

- Achievable:
  - byte-compatible software-encrypted APFS in both directions;
  - read access to Apple-sealed volumes and their hashes;
  - our own sealing scheme in the same on-disk format.
- Possibly achievable, depending on tests:
  - macOS `fsck_apfs` accepting our sealed volumes;
  - macOS reading our encrypted volumes, which depends on matching the
    keybag and wrapper details.
- Not achievable:
  - hardware-bound volumes;
  - Apple-signed seals and boot policy;
  - per-file Data Protection semantics.

## 8. Open questions for testing against real macOS

All of these need test images created on macOS 26.5. External-disk images
cover the software encryption cases.

1. Keybag block cipher: is it RFC 3394, as REF's wording says, or AES-XTS with
   the UUID as key? What tweak or IV does it use?
2. The encoding of `ke_keydata` for VEK and KEK entries: the DER layout, KDF,
   salt, iteration count and key lengths.
3. The XTS data-unit size, and the tweak for metadata and for data extents.
4. The keybag entry stride and alignment.
5. The institutional recovery key entry.
6. The byte range hashed for each sealed-tree node, the leaf file-hash segment
   size, and the role of the fext tree.
7. What changed in these structures between REF 2020 and macOS 26.5: new
   tags, a v3 integrity meta, new hash types.
8. Encryption rolling, the full algorithm. Decide whether it is ever needed;
   current plan: refuse to mount read-write.

## Sources

| Source | Date read | Licence / status | Coverage |
|--------|-----------|------------------|----------|
| Apple File System Reference, ed. 2020-06-22, https://developer.apple.com/support/downloads/Apple-File-System-Reference.pdf (pp.98, 105, 127, 135–158, 169–171, superblock and omap sections) | 2026-12-20 | Apple published documentation | keybags, crypto state, flags, sealed volumes, rolling |
| Apple Platform Security Guide, "Signed system volume security", https://support.apple.com/guide/security/signed-system-volume-security-secd698747c9/web | 2026-12-20 | Apple published documentation | SSV behaviour, seal verification |
| Apple Platform Security Guide, "Volume encryption with FileVault in macOS", https://support.apple.com/guide/security/volume-encryption-with-filevault-sec4c6dc1b6e/web | 2026-12-20 | Apple published documentation | VEK/KEK, hardware UID, media key, recovery key |
| `Kernel/libcc_kext` (ccxts.h, ccwrap.h, ccpbkdf2.h, ccsha2.h, LICENSE) | 2026-12-20 | BSD-2-Clause, GRAPHYX | available crypto primitives |
| `Kernel/xnu/bsd/sys/csr.h:54`, `Kernel/xnu/bsd/sys/snapshot.h:71,85` (xnu-12377.121.6) | 2026-12-20 | APSL-2.0 | the SIP authenticated-root bit, snapshot root |
| `Docs/STATUS.md` GAP-15 | 2026-12-20 | GRAPHYX | libcc_kext link issue |
| apfs-fuse (design study only) | not re-read; UNVERIFIED-memory | GPL-2.0 | the GPL-observed notes in 3.3 and 4.3 only |

Not fetched this session:
- the PSG Data Protection chapters;
- the WWDC 2020 session "What's new in macOS security";
- Apple's `bless` and `csrutil` man pages;
- forensic papers on FileVault decryption.

Claims that would come from these are marked UNVERIFIED-memory and must be
checked before implementation.
