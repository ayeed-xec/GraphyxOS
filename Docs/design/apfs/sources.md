<!-- SPDX-License-Identifier: BSD-2-Clause -->
<!-- Copyright (c) 2026 The GRAPHYX Authors -->

# APFS sources

Every source used by the documents in this folder, with the date it was read,
its licence, and what it covers. Each document also has its own Sources section
with page and line detail. Markers used throughout:

- `UNVERIFIED-memory`: the item is known from prior knowledge and was not
  fetched; it must be read before anything is implemented from it.
- `GPL-observed`: learned only from a GPL, LGPL or AGPL project; it must be
  re-verified against Apple's Reference or a black-box probe.
- `OBSERVED-26.3`: seen on a real Mac (macOS 26.3, build 25D125) by black-box
  probing (probes.md); it must be repeated on macOS 26.5.

## Primary sources, read

| Source | Read | Licence | Covers | Used by |
|---|---|---|---|---|
| Apple File System Reference, rev. 2020-06-22, 181 pp., https://developer.apple.com/support/downloads/Apple-File-System-Reference.pdf (SHA-256 `74c3db58…79cc`) | 2026-12-20, in full | Apple published documentation | the whole on-disk format, mount procedure, encryption, sealed volumes, Fusion | all |
| xnu-12377.121.6 at `Kernel/xnu` (`bsd/sys`, `bsd/vfs`, `bsd/kern`, `iokit/bsddev`, `libsyscall/wrappers`) | 2026-12-20 | APSL-2.0 | VFS, vnops, buffer cache, UBC, mount and root, ioctls, attrlist, decmpfs, snapshots | xnu-integration, behaviour, security |
| apple-oss-distributions/hfs, tag hfs-715.120.4 | 2026-12-20 | APSL-2.0 | worked example of kext + newfs + fsck + util | xnu-integration, architecture |
| apple-oss-distributions/copyfile, tag copyfile-240 | 2026-12-20 | APSL-2.0 | clone, sparse and decmpfs use from userland | xnu-integration |
| `Commands/diskdev_cmds/mount.tproj/mount.c` (local) | 2026-12-20 | APSL-2.0 | APFS boot mount phases, `apfs_boot_util` | xnu-integration |
| Apple Platform Security Guide: "Signed system volume security", "Volume encryption with FileVault in macOS" (support.apple.com/guide/security) | 2026-12-20 | Apple published documentation | SSV, FileVault keys | security |
| github.com/actions/runner-images README | 2026-12-20 | MIT | hosted macOS 26 runner labels | test-plan |
| `Kernel/libcc_kext`, `Kernel/kext.sh`, `Tools/ci/*`, `.github/workflows/*`, `Docs/STATUS.md` | 2026-12-20 | BSD-2-Clause (ours) | crypto primitives, kext build, CI layout | security, architecture, test-plan |
| Black-box probes on this Mac (macOS 26.3, 25D125): images made with `hdiutil`, read with our own scripts; `ioreg`, `/usr/share/firmlinks`, `fsck_apfs -n` | 2026-12-20 | our observation; no disassembly | Fletcher-64, errata, IOKit classes, firmlinks, fsck behaviour | on-disk-format, xnu-integration, probes |

## Design-study only (GPL family)

| Source | Licence | Status |
|---|---|---|
| apfs-fuse | GPL-2.0 | not re-read; the keybag and XTS-tweak notes in security.md are `GPL-observed; UNVERIFIED-memory` |
| Linux APFS driver (linux-apfs-rw) | GPL-2.0 | not consulted |
| libfsapfs (Joachim Metz) | LGPL-3.0-or-later | licence checked only; format notes excluded |

## Not yet read

WWDC 2016 #701, WWDC 2017 #715 and the later sessions, the File System
Programming Guide's APFS sections and FAQ, the support.apple.com APFS
articles, the Platform Security Guide's Data Protection chapters, the `bless`,
`csrutil`, `hdiutil`, `diskutil` and `fsck_apfs` man pages, and the papers
below. Every claim that would rest on them is marked `UNVERIFIED-memory`.

### Apple user documentation, support and WWDC

| Source | Status | Licence | Covers |
|---|---|---|---|
| Apple File System Reference, https://developer.apple.com/support/downloads/Apple-File-System-Reference.pdf | Not fetched by this agent (owned by the format agent) | Apple documentation, read for interoperability | On-disk format |
| File System Programming Guide, "About Apple File System" / APFS FAQ, https://developer.apple.com/library/archive/documentation/FileManagement/Conceptual/APFS_Guide/ | UNVERIFIED-memory, not fetched | Apple documentation | Clones, snapshots, space sharing, normalization FAQ |
| Disk Utility User Guide (support.apple.com/guide/disk-utility), APFS volume and container articles | UNVERIFIED-memory, not fetched | Apple documentation | Case-sensitive APFS, add volume, roles |
| WWDC 2016 session 701 "Introducing Apple File System"; WWDC 2017 session 715 "What's New in Apple File System"; WWDC 2019 "What's New in Apple File Systems" (read-only system volume, volume groups); WWDC 2020 "Explore the new system architecture of Apple silicon Macs" (signed system volume) | UNVERIFIED-memory; session numbers other than 701 and 715 not confirmed | Apple video, no reuse licence | Design intent, crash protection, SSV |

### Forensic and academic papers

| Source | Status | Licence | Covers |
|---|---|---|---|
| K. H. Hansen, F. Toolan, "Decoding the APFS file system", Digital Investigation 22 (2017) | Existence and date (Sept 2017) confirmed via secondary sources from web search; paper itself not read | Elsevier, all rights reserved; facts only | First public reverse analysis; pre-dates Apple's reference, terminology differs |
| J. Plum, A. Dewald, "Forensic APFS File Recovery", ARES 2018 | Confirmed as follow-up using Apple nomenclature (secondary source); not read | ACM/publisher copyright; facts only | Recovery of deleted files from old checkpoints and unused B-tree nodes |
| T. Göbel, H. Baier, APFS data-hiding work (title not confirmed; the URL is the source), https://www.rz.unibw-muenchen.de/digfor/publikationen/pdf/goebel2019apfs.pdf | Found by search; not read | Author copyright | Places data can hide in APFS: useful fsck negative tests |
| OS3 (Univ. of Amsterdam) RP1 reports p08 and p23 (2019-2020), https://www.os3.nl/_media/2019-2020/courses/rp1/p08_report.pdf, .../p23_report.pdf | Found by search; not read | Student reports, author copyright | Built their own macOS-VM image corpora: confirms no shared corpus exists |
| DFRWS 2025, "Data hiding in file systems: current state", https://dfrws.org/wp-content/uploads/2025/10/Data-hiding-in-file-systems-Current-state-_2025_Forensic-Science-Internatio.pdf | Found by search; not read | Elsevier open access (licence not checked) | Survey including APFS |
| J. Levin, APFS notes, https://newosxbook.com/files/apfs.pdf | Found by search; not read | Author copyright | Informal structure notes |
| Sleuth Kit APFS support (BlackBag contribution), webinar https://www.forensicfocus.com/webinars/adding-apfs-support-to-the-sleuthkit-framework/ | Found by search; not watched | Sleuth Kit code is mostly CPL/IBM-PL and Apache-2.0 per file (UNVERIFIED-memory; check `licenses/` in sleuthkit repo before reading any APFS file) | A second independent reader; if the APFS files are Apache/CPL it can be read for design |

### Code projects (design study only)

| Project | Licence | Rule |
|---|---|---|
| libfsapfs, https://github.com/libyal/libfsapfs | LGPL-3.0-or-later (README; COPYING + COPYING.LESSER), read 2026-12-20 | GPL-observed. Do not read its `documentation/` format notes into our docs. Its `synctestdata.sh` fetches test data from elsewhere; the image contents were not inspected. |
| apfs-fuse, linux-apfs | GPL (per task brief) | GPL-observed; not consulted for this file |

### Image corpora

- Digital Corpora (digitalcorpora.org) and NIST CFReDS (cfreds.nist.gov): named as the usual tool-testing sets by a 2024 DFRWS EU preprint (secondary, via search). SPEC-SILENT: no APFS image made by macOS 26.x was found in either; not browsed in full. A NIST paper on the topic exists at https://tsapps.nist.gov/publication/get_pdf.cfm?pub_id=956646 (not read).
- Conclusion: GRAPHYX must build its own corpus on a Mac (see `test-plan.md`). Public images, where licence allows, are a secondary input for robustness only, since they come from older macOS releases.
