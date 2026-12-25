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

Only testing against real macOS can settle these. Each one is listed with the
document where it is tracked.

- A-1 Which IOKit class and property names `diskutil` and DiskArbitration
  require (xnu-integration.md).
- A-2 Checkpoint fallback depth and what happens with a torn checkpoint (behaviour.md, probes.md).
- A-3 Hash: the Unicode version of the case-fold and NFD tables (no NUL and full case folding are OBSERVED-26.3 in probes.md).
- A-4 The inline-xattr limit: 3800 bytes observed against 3804 in the Reference; does it depend on name length (probes.md)?
- A-5 Space-manager bitmap and free-queue lifecycle (on-disk-format.md).
- A-6 Keybag cipher and the password-to-key derivation (security.md).
- A-7 Seal hash coverage (security.md).
- A-8 The decmpfs types 26.5 writes (behaviour.md, probes.md).
- A-9 Flags added after the 2020 Reference.
