<!-- SPDX-License-Identifier: BSD-2-Clause -->
<!-- Copyright (c) 2026 The GRAPHYX Authors -->

# APFS corpus fixtures

Real APFS images made by macOS 26.3 (build 25D125, arm64) on 2026-12-28, one per row of the corpus table in
`Docs/design/apfs/test-plan.md`. Each image is checked in beside its manifest:

```
plain.raw.gz            the raw image, gzip -9 (plain.raw uncompressed)
plain.raw.manifest.json what a reader must find in it (schema apfs-corpus-manifest/1)
plain.fsck.txt          fsck_apfs -n output and exit status from the Mac
```

## How the images are made

Only the owner runs the maker, on a Mac (it needs raw disk
access). It uses `hdiutil` and `diskutil` only and refuses to overwrite any
existing file:

```
Tools/apfs/make-corpus.sh -o .scratch/apfs-corpus/2026-12-28
```

This writes `.raw`, `.raw.gz`, `.raw.manifest.json` and `.fsck.txt` for each
case. Copy the `.raw.gz`, `.raw.manifest.json` and `.fsck.txt` files here and
commit them; do not copy the uncompressed `.raw`, and do not hand-edit a
manifest. Check a case again by naming it:

```
Tools/apfs/make-corpus.sh -o .scratch/apfs-corpus/2026-12-28-xattrs xattrs
```

The script marks `hdiutil`/`diskutil` flags it could not confirm from a manual
page as UNVERIFIED in its comments; confirm those on the target release and
drop the mark once a run succeeds.

## Licence

Every file in this directory is BSD-2-Clause, Copyright (c) 2026 The GRAPHYX
Authors: the `.raw.gz` images, the `.raw.manifest.json` manifests and the
`.fsck.txt` outputs. They are our own test data; `make-corpus.sh` writes the
files inside the images. The images and their companion files cannot carry an
SPDX header, so `Tools/ci/spdx-exempt.txt` names each one (ADR-131).

## This corpus

Made on 2026-12-28 on macOS 26.3 (25D125, arm64) with `Tools/apfs/make-corpus.sh` as of
the commit that added these files, all twelve in one run and none edited by hand. The parity
target is 26.5; remake the corpus on 26.5 when a Mac with that release is available. All
passed `fsck_apfs -n` with exit 0 (see each `.fsck.txt`).

`encrypted` is one volume made by `newfs_apfs -E`. Its passphrase is made up and stands in the
manifest. The volume has to be unlocked before `fsck_apfs`, which exits 66 on a locked one.
`apfs_read` checks that the reader refuses it.

`compressed` holds files `ditto --hfsCompression` stored as LZVN in the
resource fork (decmpfs type 8): one multi-chunk file, one exactly 64 KiB and
one mixing compressible and random chunks. `ditto` left the small files
uncompressed, so inline decmpfs (types 1, 3, 7, 11) and the zlib and LZFSE
resource-fork types (4, 12) have no image here; their decoders are checked
against the system zlib and libcompression by `Tests/host/apfs_codec`.
LZBITMAP (types 13, 14) is not supported by the reader.

`snapshots` is not made: no documented tool takes a snapshot of a test volume
(`Docs/design/apfs/probes.md`, G).
