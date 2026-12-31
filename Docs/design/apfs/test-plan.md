<!-- SPDX-License-Identifier: BSD-2-Clause -->
<!-- Copyright (c) 2026 The GRAPHYX Authors -->

# APFS parity test plan

Parity means: macOS 26.5 reads, writes and `fsck_apfs`-checks disks GRAPHYX
writes, and GRAPHYX does the same with disks macOS writes. Every test below has
a pass condition a script can check. Facts about CI come from the repo files cited
and from https://github.com/actions/runner-images (read 2026-12-20).

## 0. Where the tests live

The repo already has the pieces to hang this on:

- `Tests/**/test.toml` specs (`name`, `kind`, `run`, `expect`), read by `forge` and by
  the shell reader `Tools/ci/testspec.sh` (header, lines 1-20). Example:
  `Tests/tools/test.toml` runs `bash run.sh` and matches an `expect` count line.
- Host suites under `Tests/host/<name>/run.sh`, run by `Tools/ci/run-host-suites.sh`,
  which glob-matches `Tests/host/libcc_kext*/` only (line ~52) and enforces explicit
  `SKIP:` / `PARTIAL SKIP` markers (lines 8-15). A skip is never a pass.
- `Tests/fixtures/` for checked-in inputs (for example `Tests/fixtures/mig/golden`).
- `.github/workflows/corecrypto.yml` already runs a matrix that includes a hosted
  macOS job (`macos-arm64-clang`, `os: macos-15`, around line 95), so a macOS runner
  is an accepted CI dependency.

Proposed layout (names are proposals for `architecture.md` to confirm):

| Path | Kind | Runs on |
|---|---|---|
| `Tests/host/apfs_core/` | unit tests of the core library (checksum, B-tree, omap, spaceman) | Linux + macOS host matrix |
| `Tests/host/apfs_read/` | read parity against the corpus manifests | Linux + macOS |
| `Tests/host/apfs_crash/` | crash-injection replay | Linux + macOS |
| `Tests/host/apfs_files/` | changing files: a model, power cuts, faults, speed | Linux + macOS |
| `Tests/host/apfs_fuzz/` | libFuzzer targets + seed corpus | Linux clang (nightly long run) |
| `Tests/fixtures/apfs/` | small images (compressed) + `*.manifest.json` | — |
| `Tests/macos/apfs_fsck/` | write parity: macOS checks our images | macOS runner only |

`run-host-suites.sh` needs either its glob widened (`Tests/host/*/run.sh`) or an
`apfs_*` glob added; that is a one-line change to make when the first suite lands.
Each suite prints `<name>: SKIP: <reason>` when, for example, no macOS-made image
is present.

## 1. Read parity: macOS-made images

### Corpus

Made on a Mac (currently macOS 26.3; target 26.5) by an owner-run script,
`Tools/apfs/make-corpus.sh`, using only `hdiutil`, `diskutil`, and standard
commands. Each image is a raw UDIF-free file (`hdiutil create -layout NONE`
then convert to `UDTO`) so our tools read it with no DMG parser. The flags
were checked against `man hdiutil` and `man diskutil` on macOS 26.3; anything
not confirmed there is marked UNVERIFIED in the script. `snapshots` is not made:
no documented tool takes a snapshot of a test volume (`probes.md`, G). The reader
has no keybag path before phase 5, so `apfs_read` checks that it refuses `encrypted`.

| Image | How made | Exercises |
|---|---|---|
| `plain` | `hdiutil create -fs APFS -size 64m` | baseline, small files, dirs |
| `casesens` | `-fs "Case-sensitive APFS"` | name hashing and lookup rules |
| `normalization` | files named in NFC and NFD forms, non-ASCII | normalization-insensitive lookup |
| `encrypted` | `newfs_apfs -E -S` with the test passphrase that the manifest holds | keybags, encrypted tree and data |
| `snapshots` | `tmutil localsnapshot` is root-volume-only; use `fs_snapshot_create` via a tiny APSL-interface C program or `diskutil apfs`/`mount_apfs -s` where available (AMBIGUOUS which works on a disk image: test it) | snapshot B-tree, extent refs |
| `clones` | `cp -c` on large files, then modify one | shared extents, refcount |
| `compressed` | `ditto --hfsCompression`, all sizes (inline xattr, resource fork, each algorithm macOS emits) | decmpfs |
| `xattrs` | `xattr -w`, small and large (stream-backed) values, resource forks | xattr records |
| `hardlinks` | `ln`, links across dirs, unlink the first name | sibling records |
| `sparse` | `mkfile -n`, `dd seek=` holes | sparse extents |
| `roles` | `diskutil apfs addVolume <c> APFS Data -role D` and other roles | volume roles, multi-volume |
| `full` | fill to ENOSPC then delete | spaceman, free queues |
| `aged` | many create/delete cycles, then several unmount/mount | old checkpoints in the ring |

### Expected manifest

After populating, still on the Mac, the script walks the mounted volume
read-only and writes `<image>.manifest.json` next to the image (`<case>.raw`,
with a gzip copy `<case>.raw.gz` and the `fsck_apfs -n` output in
`<case>.fsck.txt`). The manifest is JSON, schema
`apfs-corpus-manifest/1`, written by `Tools/apfs/make-corpus.sh`:

```json
{
  "schema": "apfs-corpus-manifest/1",
  "case": "plain",
  "image": "plain.raw",
  "image_size": 67108864,
  "image_sha256": "<hex of the uncompressed raw image>",
  "volume_index": 0,
  "volume": {"name": "apfs-plain", "case_insensitive": true},
  "made_on": {"product_version": "26.5", "build_version": "...", "arch": "arm64"},
  "entries": [
    {"path": "docs", "type": "dir", "mode": 493, "inode": 1234, "size": 64,
     "uid": 501, "gid": 20, "nlink": 2, "flags": 0,
     "birth_ns": 1700000000.123456789, "mtime_ns": "...", "ctime_ns": "...",
     "xattrs": ["org.graphyx.test.small"]},
    {"path": "docs/f1.txt", "type": "file", "mode": 420, "inode": 1235,
     "size": 8, "uid": 501, "gid": 20, "nlink": 1, "flags": 0,
     "birth_ns": "...", "mtime_ns": "...", "ctime_ns": "...",
     "sha256": "<hex of file contents>"},
    {"path": "link", "type": "symlink", "target": "docs/f1.txt"}
  ]
}
```

- `type` is `file`, `dir` or `symlink`. `path` is relative to the volume
  root, with no leading `/`, parents before children, byte-sorted per
  directory. Names are whatever the volume stores (NFC/NFD as returned).
- `mode` is the permission bits in decimal (`stat -f %Lp`, read as octal);
  `inode` is `st_ino` (the CNID of the directory entry); `size`, `uid`,
  `gid`, `nlink`, `flags`, `birth_ns`, `mtime_ns`, `ctime_ns` are the
  `stat -f` fields; times carry nanoseconds with a decimal point.
- `sha256` is present for every `file` (including empty ones);
  `symlink` entries carry only `target`; `xattrs` lists the attribute names
  (`xattr`), and is absent when there are none.
- `volume_index` selects `nx_fs_oid[volume_index]` for an image with more
  than one volume (`roles`).
- `volume` also has `encrypted` (1) and `passphrase` for an encrypted volume. The
  passphrase is made up for the test.
- `image_sha256` is over the uncompressed raw image, so a truncated or
  corrupt download fails before parsing. The gzip copy is not named in the
  manifest.

Fields the phase 0 reader does not expose yet (`uid`, `gid`, `nlink`,
`flags`, the three times, `xattrs`, `target`) stay in the manifest; the
`apfs_read` suite names them in its summary as not compared and compares the
rest. They become compared fields as each phase adds the API.

The script marks every `hdiutil`/`diskutil` flag it could not confirm from a
manual page as UNVERIFIED in its source, and refuses to overwrite an existing
file.

### Check

Our image reader (the core library through a userland tool, no kernel needed)
produces the same JSON from the image; the test compares field by field. Pass:
zero differences. Allowed differences must be listed by field in the manifest
schema, never silently ignored (for example `atime`, if macOS changed it while
walking: the script mounts read-only, `-readonly`, to avoid that).

Large images do not go in git. Small ones (< 1 MiB compressed) go in
`Tests/fixtures/apfs/`; larger ones are fetched by hash from release assets, and
missing ones produce `SKIP:`.

## 2. Write parity: macOS checks our images

### What runs

Our `newfs_apfs` and image builder write an image, our tools populate it, and the
image plus our own manifest are uploaded as a CI artifact. A macOS job then:

1. `hdiutil attach -nomount -imagekey diskimage-class=CRawDiskImage image.raw`
   (UNVERIFIED-memory flag; check on 26.5).
2. `/sbin/fsck_apfs -n /dev/diskNsM` (plus `-S` per volume if needed). Pass: exit 0
   and no warning lines. Warnings count as failures.
3. `diskutil mount readOnly`, run the manifest walker, compare with our manifest.
4. Mount read-write, run a fixed mutation script (create, rename, clone, delete,
   snapshot), unmount, `fsck_apfs -n` again, and upload the image back so the Linux
   side checks that it can read macOS's changes (round trip).

### Where it runs

- GitHub-hosted: `runner-images` lists `macos-26` (arm64) and `macos-26-intel`
  labels (read 2026-12-20). The repo already uses `macos-15` in
  `.github/workflows/corecrypto.yml`. Which macOS 26 minor the image carries is
  not stated on that page: the job must print `sw_vers` and fail if it is not the
  target (26.5) or record the actual version in the result.
- AMBIGUOUS: whether `hdiutil attach` and `fsck_apfs` work on hosted runners
  (they are VM images; disk-image attach needs root, which hosted runners give via
  passwordless `sudo`, UNVERIFIED-memory). The first step of this plan is a probe
  job that attaches a macOS-made image and runs `fsck_apfs -n`; if it fails, fall
  back to the next option.
- Fallback A: a self-hosted macOS runner owned by the project owner, labelled
  `apfs-parity`, used only for this job (no secrets, artifacts in and out).
- Fallback B: owner-run script `Tools/apfs/check-on-mac.sh -o <new directory> <image>
  [manifest]`. It does steps 1-4 on a copy of the image, without a snapshot, and
  prints one `PASS` or `FAIL` line to paste into the PR. CI marks the job
  `SKIP:` (never pass) until a result for that commit is recorded.

Encrypted images carry only test passphrases generated by the test and stored next
to the fixture; never a real key.

## 3. Crash injection

The core library writes through a block-device interface (see `architecture.md`).
A test device wraps it and logs every write and every flush/barrier in order.

- Run a workload (create, write, clone, snapshot, delete, fill to ENOSPC).
- For each barrier `k`, build the device state "all writes up to barrier `k`, plus
  any subset of the writes between `k` and `k+1`" (all, none, and a seeded random
  sample of subsets; writes inside one barrier interval may reorder).
- Also tear single writes (partial block) to model torn sectors.
- Mount each state with our code: it must pick a valid checkpoint (behaviour.md,
  checkpoint selection), and our `fsck_apfs` must report clean. State after mount
  must equal the state at barrier `k` or `k+1` from the logged workload (no third
  state).
- A sample of cut images (and every one that fails) also goes to the macOS job in
  section 2, since macOS's mount rules are the real reference. SPEC-SILENT: Apple's
  reference does not say what macOS does with a checkpoint whose data is valid but
  whose later one is torn; only this test answers it.

## 4. Format fuzzing

- libFuzzer targets on the core parser, each compiled with ASan + UBSan (and MSan on
  Linux clang): object header + Fletcher-64 check, container superblock,
  checkpoint map, omap B-tree, fs-tree records, xattrs, decmpfs headers, keybag
  parsing.
- A whole-image target: mount a small image from fuzz input, walk it, unmount. Read
  only first; a read-write target (apply mutations, then our fsck) later.
- Structure-aware mutation: a custom mutator that understands object headers and
  B-tree nodes, changes fields (counts, offsets, oids, xids, key lengths), then
  recomputes the Fletcher-64 checksum so mutations pass the first gate and reach
  deeper code. A plain byte mutator runs too, without fixups.
- Seeds: the corpus images from section 1, split per object.
- Pass: no sanitizer report, no hang over a time bound, and every rejected input
  returns an error code (no `panic` in the kext build path). Short runs (minutes) on
  each push; long runs nightly. Crashers become fixtures in `Tests/host/apfs_fuzz/`.
  Wired today: `Tests/host/apfs_core/fuzz.sh` runs 60 s with ASan and UBSan in the
  `linux-x86_64-clang` lane of `.github/workflows/corecrypto.yml` on each push that
  touches APFS paths, and `.github/workflows/apfs.yml` runs eight 3-hour chunks
  nightly (24 runner-hours), keeping `crash-*`, `leak-*` and `timeout-*` files as
  artifacts. Both fail if the libFuzzer runtime is missing instead of counting the
  standalone seed replay as a fuzz run.
- Negative fixtures from published data-hiding research (sources.md:
  Göbel; DFRWS 2025 survey) check that our fsck flags hidden or inconsistent data.

## 5. Differential tests against macOS

Same scripted workload run twice: on macOS 26.5 on a fresh image, and through our
code on a fresh image made by our `newfs_apfs`. Compare the resulting manifests
(names, sizes, modes, flags, xattrs, nlink, data hashes), plus the outputs of
`getattrlist`, `fsctl`, `clonefile`, and `fs_snapshot_*` calls where both sides
expose them. Then cross-check: each side's image goes through the other side's
fsck. Byte-identical images are not a goal: allocation and oid choices differ
legally. SPEC-SILENT items found during differential runs are logged in
`behaviour.md`.

## 6. Order of work

1. Probe job: can a hosted `macos-26` runner attach a raw image and run `fsck_apfs`?
2. `make-corpus.sh` + manifest schema; first small fixtures checked in.
3. `apfs_core` unit tests and fuzz targets as the parser lands (roadmap phase 1).
4. Read parity (phase 1 check). 5. Write parity + crash injection (phase 2).
6. Differential tests for clones/snapshots, compression, encryption (phases 3-5).

## Open questions only a real Mac answers

- Do hosted runners allow `hdiutil attach` and `fsck_apfs` on a raw image?
- Exact `hdiutil`/`diskutil` flags on 26.5 for raw images, roles, and snapshots on
  a non-root volume.
- Which decmpfs algorithms macOS 26.5 actually emits.
- macOS behaviour on torn or partial checkpoints (section 3).

## Sources

- Repo files (read 2026-12-20, BSD-2-Clause): `Tools/ci/run-host-suites.sh`
  lines 1-60; `Tools/ci/testspec.sh` lines 1-40; `Tests/tools/test.toml`;
  `.github/workflows/corecrypto.yml` lines 55-96; `.github/workflows/ci.yml`
  (all jobs `ubuntu-latest`).
- https://github.com/actions/runner-images, README "Available Images" table, read
  2026-12-20 (MIT licence repo): macOS 26 / 15 labels.
- Public research and corpora: see `sources.md`.
- `hdiutil`, `diskutil`, `fsck_apfs`, `tmutil` flag details: UNVERIFIED-memory,
  confirm from the man pages on macOS 26.5.
