<!-- SPDX-License-Identifier: BSD-2-Clause -->
<!-- Copyright (c) 2026 The GRAPHYX Authors -->

# Adversarial review of the APFS design documents

Reviewed on 2026-12-20. Files reviewed: on-disk-format.md, behaviour.md,
xnu-integration.md, security.md, test-plan.md and sources.md.

## Method

- **AFSR.** We used the local copy of the Apple File System Reference
  (revision 2020-06-22), converted with pdftotext. Page numbers are physical
  PDF pages, counted by form feeds, which match the citations.
- **Struct layouts.** We pulled every struct declaration out of the AFSR text
  (84 structs) and compiled them with clang. Then we printed `offsetof` and
  `sizeof` for every member. We compared all 381 rows of the form
  "| off | size | `field` |" in on-disk-format.md against that output. 360
  rows matched. 21 rows did not parse: they name key types, or they belong to
  the Fusion structs, which we checked by hand. None was wrong.
- **Constants.** We compared every "NAME = value" pair and every
  "| value | NAME |" pair in the docs with the `#define` and enum values in
  the AFSR. 103 pairs matched. The 4 apparent mismatches were parser false
  positives: an expression, a shared name, and two shift-notation cells.
- **Page citations.** For each line that cites a page and names a
  backticked identifier, we checked that the identifier appears on the cited
  page, or within one page of it. 46 pairs were tested. 4 failed, and all 4
  failures were benign (rows 8–10 below).
- **file:line references.** We resolved all 124 distinct references to the
  local Kernel/xnu (xnu-12377.121.6), Commands/diskdev_cmds and
  Kernel/libcc_kext, and read each one with `sed -n`. Three references point
  to Apple's hfs project. We fetched those files from
  apple-oss-distributions/hfs at tag hfs-715.120.4 with `gh api`.
  Every reference landed on the symbol or statement the doc names.
- **GPL check.** We searched for GPL, LGPL, apfs-fuse, linux-apfs and
  libfsapfs, and checked each hit for its label. We found no struct listings
  or comments copied from GPL projects.

## Findings

| # | File | Location | Claim | Verdict | Evidence | Required correction |
|---|---|---|---|---|---|---|
| 1 | on-disk-format.md | §1–§17 field tables | 360 offsets and sizes, for example `nx_superblock_t` = 1408, `apfs_superblock_t` = 1056, `j_inode_val_t` = 92, `spaceman_phys_t` = 2520, `fusion_wbc_phys_t` = 104 | CONFIRMED | Compiled AFSR declarations; Fusion structs checked against AFSR text lines 10216–10250 | none |
| 2 | on-disk-format.md | constant tables (OID_*, OBJECT_TYPE_*, JOBJ_MAX_*, SPACEMAN_*, ER_*, roles) | values | CONFIRMED | AFSR `#define`/enum values; `BTREE_TOC_ENTRY_MAX_UNUSED` = 2×8 = 16 (p.128) | none |
| 3 | on-disk-format.md | §7.2 role table | roles are `n<<6` from DATA onward; `RESERVED_7` erratum (SIDECAR) | CONFIRMED | AFSR p.66: `APFS_VOL_ROLE_RESERVED_7` in the summary list, but the definition reads `APFS_VOL_ROLE_SIDECAR (7 << APFS_VOLUME_ENUM_SHIFT)` | none |
| 4 | on-disk-format.md | §8.3 l.1069 | ERRATUM: `J_DREC_HASH_MASK` is printed as 0xfffff400, but 0xfffffc00 is meant | CONFIRMED | AFSR p.78–79 prints 0xfffff400. The 22-bit hash and the shift of 10 require 0xfffffc00 | none |
| 5 | on-disk-format.md | §8.3 l.1078 vs l.1089 | l.1078: "the NUL is included per step 1". l.1089: "SPEC-SILENT: whether the NUL terminator itself is hashed" | WRONG (self-contradiction) | AFSR p.79, step 3: "Represent the normalized filename as a null-terminated UTF-32 string", and step 4 hashes "the UTF-32 string". The text says the NUL is present. Whether the CRC covers it is a reading, not silence | Make l.1089 **AMBIGUOUS** instead of SPEC-SILENT. Quote step 3, and keep the test-vector requirement |
| 6 | on-disk-format.md | §3 l.298–301 | AMBIGUOUS: the AFSR says the `nx_fs_oid` objects are BTREE/FSTREE | CONFIRMED | AFSR p.32, text line 1814 says exactly that. The observed type 0x0d is an independent check | none |
| 7 | on-disk-format.md | §3 l.295 | ERRATUM: the text for `nx_incompatible_features` says "read-only feature" | CONFIRMED | AFSR p.29, text line 1612 | none |
| 8 | on-disk-format.md | §7.1 heading l.750 | `apfs_fs_flags` (p.61–63) | CONFIRMED | The flag constants (`APFS_FS_UNENCRYPTED`, …) are on p.61–63. The field itself is on p.52/57 | none |
| 9 | on-disk-format.md | §8.2.1 heading l.964 | `internal_flags` (p.88–94) | CONFIRMED | The `INODE_*` flags are on p.88–94 | none |
| 10 | behaviour.md | l.145 | `omap_snapshot_t`, cited as Ref p.47 | CONFIRMED | Found on p.47. The page checker had matched the p.117–120 range on the same line | none |
| 11 | behaviour.md | l.30–32 | xid is monotonic, never 0 on disk, never reused, and running out is unrecoverable | CONFIRMED | AFSR p.12, text lines 537–547 | none |
| 12 | behaviour.md | l.120–126 | trust `INODE_WAS_EVER_CLONED` only if oid > `apfs_cloneinfo_id_epoch` and `apfs_cloneinfo_xid` == `apfs_modified_by` | CONFIRMED | AFSR p.91, text lines 5490–5494 | none |
| 13 | behaviour.md | l.205 vs l.240 | decmpfs xattr max is 3802; inline xattr limit is 3804 | CONFIRMED, no contradiction | `bsd/sys/decmpfs.h:71` `MAX_DECMPFS_XATTR_SIZE 3802`; AFSR p.95/97 `XATTR_MAX_EMBEDDED_SIZE 3804`. These are two different limits, and both files keep them apart | none |
| 14 | behaviour.md | l.201–242 | all `decmpfs.*`, `stat.h`, `xattr.h` line references | CONFIRMED | `sed -n` at each cited line, for example `stat.h:481` UF_COMPRESSED 0x20 and `decmpfs.c:561` the size check | none |
| 15 | xnu-integration.md | all ~95 file:line references | VFS/vnop/ioctl/root-mount anchors | CONFIRMED | Every line read: `mount.h:569,581,656,793,805-821,875`; `kpi_vfs.c:424,782,963,1031,1070,1190,1763,1778,3567,4110,4212,5599,5922,5961,6067,6110,6374,6423,6505`; `vfs_syscalls.c:176,1182,1680,1683,1686,1717,1755,4786,5855,9309,9399,9445,11620,12352,13578,13701,13760,14464,14940,14999,15039,15099,15137,15244,15331,15422,15441`; `kern_descrip.c:2359,2363,3371,3463,3828,3960,4651,4670,4764`; `fcntl.h:302,305,352,365,371,382,384`; `disk_private.h:89-93,102-103`; `IOKitBSDInit.cpp:211,456,679,878,967`; `bsd_init.c:895,949`; `imageboot.c:296-302,323`; `vfs_subr.c:291,1147,1203,1554,4535,4715-4718`; mount.c `:76,89,168,176,409` | none |
| 16 | xnu-integration.md | l.185–193 | `VFS_*_ROLE` values 1/4/8/16/64 | CONFIRMED, consistent with on-disk-format | `mount.h:810-815`. The values equal AFSR `APFS_VOL_ROLE_SYSTEM` 0x1, RECOVERY 0x4, VM 0x8, PREBOOT 0x10 and DATA 0x40 (p.63–66). The doc's conditional "matches only if on-disk-format.md confirms it" can now be settled: it does | Optional: change the hedge to state the match, citing AFSR p.63–66 |
| 17 | xnu-integration.md | §9, l.386–390, l.100, l.301 | hfs `core/hfs_iokit.cpp:68,75,113`, `hfs_vfsops.c:4552`, `hfs_vnops.c:7357-7416` | CONFIRMED | Fetched at hfs-715.120.4: the metaclass is at 68, `start` at 75, `vfs_fsadd` at 113, the vfsops table at 4552, and the vnop entries at 7357 with the opv_desc at 7416 | Note that these paths are in the apple-oss hfs repo and not in the local tree |
| 18 | security.md | l.363–366 | corecrypto `ccxts.h:41-42`, `ccwrap.h:22,24`, `ccpbkdf2.h:26` | CONFIRMED | `Kernel/libcc_kext/include/corecrypto/…` at those lines | Give the full path (`Kernel/libcc_kext/include/corecrypto/`) |
| 19 | security.md | l.350–354, l.465 | `csr.h:54` `CSR_ALLOW_UNAUTHENTICATED_ROOT`; `snapshot.h:71,85` | CONFIRMED | `sed -n` | none |
| 20 | security.md | l.95–104 | keybag wrapped with the container/volume UUID, RFC 3394, p.136 | CONFIRMED | AFSR p.136–137 | none |
| 21 | security.md | l.105–113, l.177–181 | keybag uses AES-XTS with the UUID as key; DER wrapper; 512-byte tweak units; metadata tweak | LICENCE-compliant (labelled) | Each item is marked "GPL-observed; UNVERIFIED-memory". Nothing is copied from apfs-fuse | Keep the labels. Before implementing, replace each item with a black-box observation from macOS |
| 22 | security.md | l.116–119 | `FEXT_CRYPTO_ID_IS_TWEAK` (p.98), `ERSB_FLAG_CID_IS_TWEAK` (p.171) | CONFIRMED | Found on those pages | none |
| 23 | sources.md | Göbel/Baier row | Title "Anti-forensic capacity and detection rating of hidden data in the ext4 filesystem / APFS data-hiding work", with URL `goebel2019apfs.pdf` | UNSUPPORTED | The title given is the authors' ext4 paper, while the URL names an APFS paper. The row conflates two works, and it is marked "not read" | Fetch the URL and record the real title, or drop the title |
| 24 | sources.md | Apple FSPG, Disk Utility, WWDC rows | coverage notes | UNSUPPORTED (correctly marked UNVERIFIED-memory) | Not fetched | Fetch them before citing in design text |
| 25 | sources.md | libfsapfs row | LGPL-3.0-or-later, GPL-observed | LICENCE-compliant | Labelled. Its format documentation is explicitly excluded | none |
| 26 | test-plan.md | whole file | test procedures, runner-images citation | NOT CHECKED in depth | No file:line or AFSR page claims were found to verify. We did not re-fetch the runner-images README | Re-check the runner-images table when CI is set up |
| 27 | all six files | lines 1–2 | SPDX headers | CONFIRMED | `head -2`: all six have the exact two lines | none |

## Summary count per file

| File | CONFIRMED | WRONG | UNSUPPORTED | LICENCE issue |
|---|---|---|---|---|
| on-disk-format.md | 360 offset rows, about 103 constants and 6 errata/ambiguity notes (rows 1–4, 6–9) | 1 (row 5) | 0 | 0 |
| behaviour.md | 5 rows (10–14), covering all of its file:line references | 0 | 0 | 0 |
| xnu-integration.md | 3 rows (15–17), covering about 95 references, all accurate | 0 | 0 | 0 |
| security.md | 4 rows (18–20, 22) | 0 | 0 | 0 (row 21: GPL facts correctly labelled) |
| test-plan.md | SPDX only | 0 | 0 | 0 (not checked in depth) |
| sources.md | SPDX only | 0 | 2 (rows 23–24) | 0 |

No LICENCE violations were found. No WRONG offsets, sizes, constants or line
numbers were found. The one WRONG finding is the self-contradiction in
on-disk-format.md §8.3.

## Not checked

- Apple Platform Security Guide URLs (security.md l.462–463).
- OBSERVED-26.3 image claims. We have no image to check them against.
- Prose claims in security.md §5 (SSV) beyond the identifier/page check.
