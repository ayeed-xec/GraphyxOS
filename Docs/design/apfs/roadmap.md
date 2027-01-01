<!-- SPDX-License-Identifier: BSD-2-Clause -->
<!-- Copyright (c) 2026 The GRAPHYX Authors -->

# APFS roadmap

Each phase ends with a check that a script can run and that either passes or
fails. Sizes are relative to phase 1 (= 1.0). They are estimates for planning,
not commitments. "Mac oracle" means macOS's own tools run on a Mac against our
images (test-plan.md). Every observation so far comes from macOS 26.3, so each
phase's oracle step must be repeated on 26.5 before the phase is called done.

| # | Phase | Delivers | Measurable check | Size |
|---|---|---|---|---|
| 0 | Core skeleton | `Kernel/libapfs` with obj, nx, omap, btree (read); fuzz harness | Parses every corpus image (test-plan.md); 24 h libFuzzer run with ASan and UBSan and no findings; Fletcher-64 matches every object in the corpus | 0.6 |
| 1 | Read-only mount | fs layer (read), `apfs.kext` read-only, `fsck_apfs -n` (ours), IOKit media | Every corpus image mounts read-only on GRAPHYX; tree walk, `stat`, xattr list and SHA-256 of every file equal the Mac-made manifest; our fsck agrees with Apple's verdict on every corpus image, including the corrupted ones | 1.0 |
| 2 | Read-write with checkpoints | spaceman, txn, write vnops, `newfs_apfs` | Apple's `fsck_apfs -n` reports OK on images we create and modify (Mac oracle); crash injection at every barrier leaves a mountable volume that Apple's fsck accepts; macOS mounts our image and reads back every file | 2.5 |
| 3 | Clones and snapshots | extent refcounts, `clonefile`, `fs_snapshot_*`, snapshot mount | Clone and snapshot workloads give identical manifests on GRAPHYX and macOS; Apple's fsck accepts our clones and snapshots; macOS `diskutil apfs listSnapshots` lists ours | 1.2 |
| 4 | Compression and xattrs | decmpfs read for the types Apple writes, write for at least one type, resource forks, large xattrs | Files compressed by `ditto --hfsCompression` read back byte-identical; ours read back on macOS; Apple's fsck clean | 0.8 |
| 5 | Encryption | software-encrypted volumes (keybags, XTS) with our own and user-supplied keys | Mac-made encrypted image unlocks with its test password and its manifest matches; macOS unlocks a volume we encrypt; Apple's fsck clean | 1.5 |
| 6 | Signed system volume | seal verify (read), our own sealing in `mkapfs` | We verify Mac-made sealed volumes' internal hashes; macOS `fsck_apfs` accepts our sealed volume; tampering with one byte fails our verify | 1.2 |
| 7 | Booting from APFS | loader reader, root mount by UUID, volume group (system and data roles), firmlinks | GRAPHYX boots in the CI VM from an APFS image `mkapfs` built; the boot smoke passes; root is read-only with the data volume read-write | 1.0 |

Total: about 9.8 times phase 1.

## Phase checklist (P0 to P11)

Each item is one or more pull requests on `wp/apfs-<step>` from `main`, and is checked
only when its section 6 checks pass in CI.

- [x] P0 Known faults fixed: name hash is NFD(fold(NFD(name))), a new name is refused
  unless every character is assigned in Unicode 16.0 and the name is at most 255
  UTF-16 units as given, and reading old names is unchanged (`wp/apfs-p0`).
- [x] P1 Write core in `Kernel/libapfs`: B-tree insert, delete, split and merge; object
  map updates; space manager; free queues; transactions and checkpoints.
  - [x] P1a Copy-on-write B-tree write core in `Kernel/libapfs/src/btree.c`: insert,
    delete, split, merge, root collapse, ghosts and rollback, with the host model
    `Tests/host/apfs_core/btree_write.c` (full block accounting at every checkpoint).
    A split moves the fewest trailing records needed when one is not enough; our
    choice where the study only saw equal-sized records (`wp/apfs-p1`).
  - [x] P1b-1 Space manager and free queues in memory (`Kernel/libapfs/src/spaceman.c`):
    geometry per probes.md B.7, chunk bitmaps (LSB first), main free queue released
    by age (T-33) and by amount (over 1/32, down to 1/64), pool queue released
    oldest-first only when needed and never before F+2 (ADR-211), one-block
    queue records stored as ghosts (ADR-213), our own metadata
    reserve, the pool bitmap ring, and the host model
    `Tests/host/apfs_core/spaceman_model.c` (full block accounting after every
    transaction). Not yet serialized to disk (`wp/apfs-p1`).
  - [x] P1b-2 Object map updates, on-disk space manager (spaceman object, CIBs and
    CABs, pool bitmap ring, free-queue B-tree records), transactions and checkpoints
    in `Kernel/libapfs/src/txn.c`, with the host test
    `Tests/host/apfs_core/txn_checkpoint.c` on copies of `plain` and `roles`,
    scanning the pool queue of every checkpoint of every fixture, and cutting a
    commit at every block (`wp/apfs-p1`).
  - [x] P1b-3 Fail-stop writer (ADR-212): barrier errors propagate, any failed
    commit poisons the writer (`apfs_txn_begin` refuses), a host without a
    barrier cannot open for writing; crash cuts that drop and reorder post-barrier
    writes at every barrier of a two-transaction log; failure injection at the
    first write and at each barrier; a full checkpoint commit and reopen on a
    sparse 8 TiB container (65536 chunks, 521 CIBs, 2 CABs) via
    `txn_checkpoint --write`, with `mkapfs` writing CABs and multi-block pool
    bitmaps (ADR-213).
  - [x] P1c Review of the write core (ADR-214): one writer's state is its own, abort takes a
    transaction back, only blocks and object ids of the transaction are accepted, carried
    objects are verified, replaced mappings are removed, allocation by free counts and whole
    words, in-place node updates, and virtual trees through a volume's object map. Tests:
    `txn_writer.c`, `volume_change.c`, `fuzz_patch.c`.
  - [x] P1d Apple's `fsck_apfs -n` accepts really changed images of `plain`, `roles` and the
    8 TiB container on macOS CI.
- [ ] P2 Crash testing with a logging disk at every barrier, replay of any subset and
  torn writes.
  - [x] P2a `Tests/host/apfs_crash` (ADR-215): each write lost, kept and torn, random parts,
    every tear of a superblock, cuts one after the other, a full container, and an inspection
    that accounts for every block without the library's readers. Longer runs every night.
  - [x] P2b Apple's `fsck_apfs -n` and mount accept the sample of cut disks on macOS CI: all 24
    on macOS 15.8.3, the 12 that were written on after the cut among them.
  - [ ] P2c The workload has attributes and container objects, and files, directories, links and
    holes in `apfs_files`. Clones and snapshots join it with P5 and P6.
- [x] P3 `newfs_apfs`, `fsck_apfs -n` with Apple's options, output and exit codes, and
  lost-checkpoint reporting. `Tests/host/apfs_tools` compares both with Apple's on macOS CI; the
  differences are in probes Q.3.
- [x] P4 Read-write mount: files, directories, links, xattrs, sparse files, sync calls,
  unmount and remount. The mount reads every node of the file-system tree first, as macOS does
  (probes D.2, ADR-215).
  - [x] P4a The volume operations in libapfs (ADR-220), with `Tests/host/apfs_files`.
  - [x] P4b The kext (ADR-223), with `Tests/boot/smoke-apfs-write.sh` on both architectures: a
    restart, a power cut, and Apple's tools on what the kernel wrote.
- [ ] P5 Clones and `copyfile`.
- [ ] P6 Snapshots (compatibility marked "Not verified" until macOS accepts ours).
- [ ] P7 Compression read for 3, 4, 7, 8 and LZFSE, write for 7 and 8.
- [ ] P8 Containers: several volumes, roles, volume groups, quotas, reserves, system
  and data volumes, firmlinks.
- [ ] P9 Software encryption with our own corecrypto, proven on the encrypted fixture.
- [ ] P10 Seals: verify and create our own.
- [ ] P11 Tools: `apfs.util`, `mount_apfs` and the `diskutil apfs` verbs.

## Risks

1. **Space-manager semantics are underspecified** (on-disk-format.md §19). The
   Reference declares the structures but not the algorithms. Phase 2 can stall
   here. Mitigation: before writing, record many Mac-written images across
   allocation patterns (probes.md) and keep our allocator as conservative as
   the format allows.
2. **The directory-name hash and Unicode tables** (behaviour.md). A wrong
   case-fold table makes Apple's fsck reject our directories. Mitigation:
   probe the hash on names covering every Unicode block before phase 2.
3. **Seal hash coverage and keybag formats are undocumented** (security.md).
   Phases 5 and 6 may only partly reach parity. We must not guess; they ship
   with the parts that are proven.
4. **No macOS 26.5 in CI** (test-plan.md). Write parity depends on a Mac
   oracle. If hosted `macos-26` runners cannot attach raw images, an
   owner-run script is the fallback, and those checks report SKIP, never PASS.
5. **IOStorageFamily is absent.** Phase 1 needs `IOMedia`, which xnu does not
   contain (xnu-integration.md). It is a prerequisite component of its own.
6. **The Reference is from 2020.** macOS 26.5 may set flags it does not list.
   Mitigation: refuse to mount read-write on any incompatible or
   read-only-compatible bit we do not know.
7. **Kernel link problems** (STATUS.md GAP-15) affect any kext that links
   corecrypto.

## Open questions

Only testing against real macOS can settle these. The answers below are
OBSERVED-26.3 (25D125, arm64); repeat them on 26.5. The letters in brackets are
the sections of probes.md with the evidence.

- **A-1 IOKit class and property names: partly answered** (O). The classes and
  properties that the registry shows for a container and its volumes are recorded.
  Which of them `diskutil` and DiskArbitration *require* is **unknown**.
- **A-2 Checkpoint fallback: answered** (D). Mount uses the newest checkpoint whose
  metadata, every FS-tree node included, is good. One step back was always sound; three
  steps back mounted but lost new writes, because the 9-block pool of B.2 (256 MiB)
  reuses a block after three transactions. `fsck_apfs -n` can exit 0 after a silent
  fallback.
- **A-3 Unicode version: answered** (L). Names are limited to the characters of
  **Unicode 16.0**; others give EILSEQ on create and ENOENT on lookup. The hash is
  NFD(fold(NFD(name))) on case-insensitive volumes. P0 fixes `Kernel/libapfs/src/hash.c`,
  which left out the first NFD, and adds the Unicode 16.0 create check (ADR-210).
- **A-4 Inline attribute limit: answered** (H). It does depend on the name:
  min(3800, 3921 − *n*) bytes for a name of *n* bytes. `com.apple.decmpfs` has a limit of 128.
- **A-5 Space-manager lifecycle: mostly answered** (B). Bitmaps, the pool queue's
  oldest-first release only when blocks are needed and never before F+2 (ADR-211),
  and release of the main queue by age (33 transactions) or by amount (1/32 of the
  container) are recorded. How many blocks a full volume holds back is **unknown**.
  Our writer commits checkpoints with fail-stop barriers (ADR-212): a failed
  barrier or write poisons the writer, and an 8 TiB sparse-container checkpoint
  (2 CABs) commits and reopens.
- **A-6 Keybag cipher and key derivation: unknown** (J). Keybag blocks are encrypted in
  full, header included. No derivation was guessed.
- **A-7 Seal hash coverage: unknown.** No documented tool seals a test volume, and the
  sealed system volume was not touched.
- **A-8 decmpfs types: answered for the documented tools** (I). `ditto` writes 7 and 8
  (LZVN), `tar` 3 and 4 (zlib). No ordinary write was compressed.
- **A-9 Flags after the 2020 Reference: a partial list** (B.2, H, K.4). Seen here and not in
  on-disk-format.md: inode flag 0x8000000 (after `F_ALLOCATEPERSIST`), attribute flag
  0x10, and space-manager fields after the 2020 ones. Flags that no test here
  produced are **unknown**.
