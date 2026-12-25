<!-- SPDX-License-Identifier: BSD-2-Clause -->
<!-- Copyright (c) 2026 The GRAPHYX Authors -->

# Restructure inventory

The state of the tree at `996ec58d06`, before the move ADR-71 records, and where each part
went. "Identical" compares the git tree id in this repository with the tree id of the tag in
the upstream repository, read from the GitHub API on 2026-12-16. Where they differ, the two
file lists (path, blob id and mode) were compared.

## Vendored components

| was | is | upstream | tag | files | identical to the tag |
|---|---|---|---|---|---|
| `Kernel/xnu` | `Kernel/xnu` | apple-oss-distributions/xnu | xnu-12377.121.6 | 6023 | no: lacks exactly the 90 `prune` paths |
| `Tools/mig/upstream` | `Tools/mig` | apple-oss-distributions/bootstrap_cmds | bootstrap_cmds-138 | 30 | yes, for `migcom.tproj` |
| `Frameworks/CoreFoundation/upstream` | `Frameworks/CoreFoundation` | apple-oss-distributions/CF | none | 173 | no upstream tag; pinned by tree id (ADR-51) |
| `Frameworks/Foundation/upstream` | `Frameworks/Foundation` | cjwl/cocotron | none | 764 | no upstream tag; pinned by tree id (ADR-51) |
| `Libraries/objc4/upstream` | `Libraries/objc4` | apple-oss-distributions/objc4 | objc4-951.7 | 410 | yes |
| `Libraries/libclosure/upstream` | `Libraries/libclosure` | apple-oss-distributions/libclosure | libclosure-96 | 137 | yes |
| `Libraries/dyld/upstream` | `Libraries/dyld` | apple-oss-distributions/dyld | dyld-1378 | 482 | yes |
| `Libraries/libSystem/upstream` | `Libraries/libSystem` | apple-oss-distributions/Libsystem | Libsystem-1356 | 20 | yes |
| `Libraries/libplatform/upstream` | `Libraries/libplatform` | apple-oss-distributions/libplatform | libplatform-375.120.2 | 134 | yes |
| `Libraries/libpthread/upstream` | `Libraries/libpthread` | apple-oss-distributions/libpthread | libpthread-539.100.4 | 206 | yes |
| `Libraries/libmalloc/upstream` | `Libraries/libmalloc` | apple-oss-distributions/libmalloc | libmalloc-812.100.31 | 218 | yes |
| `Libraries/Libc/upstream` | `Libraries/Libc` | apple-oss-distributions/Libc | Libc-1752.120.2 | 1497 | yes |
| `Kernel/IOKitUser/upstream` | `Frameworks/IOKitUser` | apple-oss-distributions/IOKitUser | IOKitUser-100231.120.3 | 333 | no: lacks exactly the 1 `prune` path |
| `Kernel/kext_tools/upstream` | `Commands/kext_tools` | apple-oss-distributions/kext_tools | kext_tools-779 | 144 | yes |
| `Frameworks/Security/upstream` | `Frameworks/Security` | apple-oss-distributions/Security | Security-61901.120.67 | 15433 | no: lacks exactly the 274 `prune` paths |
| `Services/configd/upstream` | `Services/configd` | apple-oss-distributions/configd | configd-1405.120.5 | 409 | yes |
| `Services/Libnotify/upstream` | `Services/Libnotify` | apple-oss-distributions/Libnotify | Libnotify-348.120.4 | 99 | yes |
| `Services/mDNSResponder/upstream` | `Services/mDNSResponder` | apple-oss-distributions/mDNSResponder | mDNSResponder-2881.120.11 | 547 | yes |
| `Applications/shell_cmds/upstream` | `Commands/shell_cmds` | apple-oss-distributions/shell_cmds | shell_cmds-329 | 975 | yes |
| `Applications/file_cmds/upstream` | `Commands/file_cmds` | apple-oss-distributions/file_cmds | file_cmds-479 | 232 | yes |
| `Applications/text_cmds/upstream` | `Commands/text_cmds` | apple-oss-distributions/text_cmds | text_cmds-199 | 1148 | no: lacks exactly the 9 `prune` paths |
| `Applications/system_cmds/upstream` | `Commands/system_cmds` | apple-oss-distributions/system_cmds | system_cmds-1042.120.1 | 277 | yes |
| `Applications/network_cmds/upstream` | `Commands/network_cmds` | apple-oss-distributions/network_cmds | network_cmds-741.100.2 | 99 | yes |
| `Applications/adv_cmds/upstream` | `Commands/adv_cmds` | apple-oss-distributions/adv_cmds | adv_cmds-237 | 158 | yes |
| `Applications/misc_cmds/upstream` | `Commands/misc_cmds` | apple-oss-distributions/misc_cmds | misc_cmds-45 | 87 | yes |
| `Applications/diskdev_cmds/upstream` | `Commands/diskdev_cmds` | apple-oss-distributions/diskdev_cmds | diskdev_cmds-757 | 123 | yes |

`Frameworks/Foundation` is Cocotron's Foundation as adopted from the `darwin` branch. It has
no edits of ours and no upstream tag, so it is pinned like a vendored tree until Wave 5
replaces it.

## Our components

| source | manifest was | manifest is |
|---|---|---|
| `Frameworks/AppKit` (README only) | `Frameworks/AppKit/` | `Manifests/AppKit/` |
| `Frameworks/CoreGraphics` | `Frameworks/CoreGraphics/` | `Manifests/CoreGraphics/` |
| `Frameworks/CoreText` | `Frameworks/CoreText/` | `Manifests/CoreText/` |
| `Libraries/libhello` | `Libraries/libhello/` | `Manifests/libhello/` |
| `Kernel/libcc_kext` | `Kernel/libcc_kext/` | `Manifests/libcc_kext/` |
| none: builds `Kernel/libcc_kext` | `Libraries/libcorecrypto/` | `Manifests/libcorecrypto/` |
| `Tools/iig` | `Tools/iig/` | `Manifests/iig/` |

## Our files that sat beside a vendored tree

| was | is |
|---|---|
| `<component>/manifest.toml`, `<component>/_PROVENANCE` | `Manifests/<component>/manifest.toml`, `PROVENANCE` |
| `Kernel/manifest.toml`, `Kernel/_PROVENANCE`, `Kernel/patches/` | `Manifests/xnu/manifest.toml`, `PROVENANCE`, `patches/` |
| `Frameworks/CoreFoundation/{src,include}` | `Manifests/CoreFoundation/{src,include}` |
| `Libraries/libSystem/include` | `Manifests/libSystem/include` |
| `Libraries/objc4/{asm,include}` | `Manifests/objc4/{asm,include}` |
| `Tools/mig/{build.sh,include,patches,patchseries.c,scanner,tests}` | `Manifests/mig/` |
| `README.md` of Foundation, IOKitUser and kext_tools | `Manifests/<component>/README.md` |
| `Libraries/libplatform/APPLE_LICENSE` (the tag ships none) | `Manifests/libplatform/APPLE_LICENSE` |
| 14 licence files identical to the vendored copy | removed |

## Not moved

| path | why |
|---|---|
| `Tools/toolchain/{bmake,byacc,chimerautils,config,ld64,libdispatch,llvm,unifdef}` | not in the agreed moves; recipes, not project roots, and the LLVM cache key hashes `llvm/_PROVENANCE` (ADR-71) |
| `Tests/apps/*`, `Tests/host/host-build`, `Tests/forge/*`, `Tests/fixtures/*` | test inputs, not components |
| `Docs/design/archive/` | history |

`Boot`, `PrivateFrameworks`, `SDK` and `Toolchain` hold no manifest and no vendored tree.
`.mlai/` holds one file, `CONVENTIONS.md`; it belongs in `Docs/`, and moving it is proposed,
not done.

## Files that named a moved path

Lines per file that matched a component path, a manifest or a provenance file before the
move, without the `VENDORS` entries. Not every match needed a change.

| file | lines |
|---|---|
| `.github/workflows/corecrypto.yml` | 3 |
| `.github/workflows/stage1-buildtools.yml` | 1 |
| `.github/workflows/stage1-llvm.yml` | 2 |
| `.gitignore` | 3 |
| `Applications/README.md` | 1 |
| `Applications/adv_cmds/_PROVENANCE` | 1 |
| `Applications/diskdev_cmds/_PROVENANCE` | 1 |
| `Applications/file_cmds/_PROVENANCE` | 1 |
| `Applications/misc_cmds/_PROVENANCE` | 1 |
| `Applications/network_cmds/_PROVENANCE` | 1 |
| `Applications/shell_cmds/_PROVENANCE` | 1 |
| `Applications/system_cmds/_PROVENANCE` | 1 |
| `Applications/text_cmds/_PROVENANCE` | 1 |
| `Frameworks/AppKit/README.md` | 3 |
| `Frameworks/CoreFoundation/_PROVENANCE` | 3 |
| `Frameworks/CoreFoundation/include/CoreFoundation/CFBase.h` | 1 |
| `Frameworks/CoreFoundation/include/CoreFoundation/CFString.h` | 1 |
| `Frameworks/CoreFoundation/manifest.toml` | 1 |
| `Frameworks/CoreFoundation/src/CFString.c` | 1 |
| `Frameworks/Foundation/README.md` | 4 |
| `Frameworks/Foundation/_PROVENANCE` | 3 |
| `Frameworks/Foundation/manifest.toml` | 2 |
| `Frameworks/Security/_PROVENANCE` | 1 |
| `Kernel/IOKitUser/README.md` | 1 |
| `Kernel/IOKitUser/_PROVENANCE` | 1 |
| `Kernel/README.md` | 3 |
| `Kernel/_PROVENANCE` | 1 |
| `Kernel/kext_tools/README.md` | 1 |
| `Kernel/kext_tools/_PROVENANCE` | 1 |
| `Kernel/libcc_kext/src/glue/mem_primitives.c` | 1 |
| `Kernel/manifest.toml` | 1 |
| `Libraries/Libc/_PROVENANCE` | 1 |
| `Libraries/dyld/_PROVENANCE` | 1 |
| `Libraries/libSystem/_PROVENANCE` | 1 |
| `Libraries/libclosure/_PROVENANCE` | 1 |
| `Libraries/libmalloc/_PROVENANCE` | 1 |
| `Libraries/libplatform/_PROVENANCE` | 1 |
| `Libraries/libpthread/_PROVENANCE` | 1 |
| `Libraries/objc4/_PROVENANCE` | 3 |
| `Libraries/objc4/include/objc/isa.h` | 1 |
| `Libraries/objc4/manifest.toml` | 1 |
| `Services/Libnotify/_PROVENANCE` | 1 |
| `Services/README.md` | 1 |
| `Services/configd/_PROVENANCE` | 1 |
| `Services/mDNSResponder/_PROVENANCE` | 1 |
| `Tests/apps/cf-string/run-host.sh` | 9 |
| `Tests/fixtures/mig/README.md` | 2 |
| `Tests/fixtures/mig/keywords.defs` | 1 |
| `Tests/fixtures/mig/test.toml` | 1 |
| `Tests/fixtures/vendors-pin.toml` | 2 |
| `Tests/gates/host-tool-plants.txt` | 1 |
| `Tests/gates/planted.sh` | 19 |
| `Tests/host/trustcache-api/run.sh` | 4 |
| `Tests/toolchain/byacc-realloc/run.sh` | 1 |
| `Tests/tools/run.sh` | 18 |
| `Tools/ci/check-arch.sh` | 9 |
| `Tools/ci/check-crate-licenses.sh` | 1 |
| `Tools/ci/check-format.sh` | 1 |
| `Tools/ci/check-host-tools.sh` | 5 |
| `Tools/ci/check-layout.sh` | 8 |
| `Tools/ci/check-libcorecrypto-link.sh` | 1 |
| `Tools/ci/check-quality.sh` | 4 |
| `Tools/ci/check-vendored-licenses.sh` | 1 |
| `Tools/ci/check-xnu-pristine.sh` | 8 |
| `Tools/ci/gates.sh` | 2 |
| `Tools/ci/layout.txt` | 36 |
| `Tools/ci/spdx-exempt.txt` | 18 |
| `Tools/ci/vendored-licenses.txt` | 417 |
| `Tools/fetch/foundation-adopt.sh` | 1 |
| `Tools/iig/build.sh` | 1 |
| `Tools/mig/_PROVENANCE` | 8 |
| `Tools/mig/build.sh` | 3 |
| `Tools/mig/patches/03-mig-sh-linux-port.patch` | 1 |
| `Tools/mig/patches/series` | 2 |
| `Tools/mig/scanner/lexxer.c` | 1 |
| `Tools/mig/tests/arch.sh` | 1 |
| `Tools/mig/tests/depfile.sh` | 1 |
| `Tools/mig/tests/golden.sh` | 1 |
| `Tools/mig/tests/run.sh` | 1 |
| `Tools/forge/src/audit.rs` | 5 |
| `Tools/forge/src/bootstrap.rs` | 1 |
| `Tools/forge/src/hostinfo.rs` | 1 |
| `Tools/forge/src/main.rs` | 10 |
| `Tools/forge/src/manifest.rs` | 1 |
| `Tools/forge/src/ninja.rs` | 5 |
| `Tools/forge/src/parity.rs` | 3 |
| `Tools/forge/src/scan.rs` | 3 |
| `Tools/forge/src/sdkfw.rs` | 2 |
| `Tools/forge/src/vendors.rs` | 22 |
| `Tools/forge/src/xcrun.rs` | 1 |
| `Tools/toolchain/buildtools/bmake/build.sh` | 1 |
| `Tools/toolchain/buildtools/bmake/config.h` | 1 |
| `Tools/toolchain/buildtools/build.sh` | 3 |
| `Tools/toolchain/buildtools/config/lexer.c` | 1 |
| `Tools/toolchain/buildtools/key.sh` | 2 |
| `Tools/toolchain/buildtools/vendor-pin.sh` | 1 |
| `Tools/toolchain/config/_PROVENANCE` | 2 |
| `Tools/toolchain/ld64/fetch.sh` | 4 |
| `Tools/toolchain/ld64/key.sh` | 1 |
| `Tools/toolchain/libdispatch/fetch.sh` | 4 |
| `Tools/toolchain/libdispatch/key.sh` | 1 |
| `Tools/toolchain/llvm/fetch.sh` | 4 |
| `Tools/toolchain/llvm/hash-tools.sh` | 2 |
| `Tools/toolchain/llvm/key.sh` | 1 |
| `Tools/toolchain/stage1.sh` | 1 |
