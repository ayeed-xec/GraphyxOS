<!-- SPDX-License-Identifier: BSD-2-Clause -->
<!-- Copyright (c) 2026 The GRAPHYX Authors -->

LANE REPORT: native link toolchain for xnu (W2d). Nothing committed; all changes are in the working tree of the repository root. Full notes, logs, proposed STATUS text and ADR drafts: /home/user/w2d-notes/link-tools.md.

All four items are delivered with tests, but no real xnu link has been run: every tool is proven on small objects with xnu's flag families, not on the kernel. Kernel/make.sh, buildtools and CI are not wired (other lanes' files).

## 1. What exists now

**Item 1: ld64 as a stage-1 cache entry**
- Tools/toolchain/ld64.sh is the driver: `[--verify] [--refetch] [--print-bin] [-j <jobs>]`, keyed cache at `build/toolchain/ld64-<key>/usr/bin/`.
- Tools/toolchain/ld64/{build.sh,key.sh,hash-tools.sh,manifest.toml,_PROVENANCE}: build.sh and key.sh rewritten, hash-tools.sh new.
- Tools/toolchain/libdispatch/{build.sh,manifest.toml}: now also builds libBlocksRuntime; linked statically into ld64.
- Both manifests now say `state = "working"`, `recipe = "Tools/toolchain/ld64.sh"`.
- The entry holds `ld64` (957.1), `cctools-libtool` and `cctools-strip` (cctools 1035.1.102). Current key: 3841dfb6865abb0f878ca9644fdba3defc2216f606d3dbc14478c78b1772cf93.
- Test: Tests/toolchain/ld64-kernel-link/{run.sh,kernel.c,second.c,test.toml}.

**Item 2: host tools**
- Tools/xnu-setup/build.sh (`usage: build.sh <bin-dir>`) and Tools/xnu-setup/src/: setsegname, kextsymboltool, installfile, newvers, plutil (plus macho.h, sha256, plist_*).
- Manifests/xnu-setup/manifest.toml.
- Test: Tests/tools/xnu-setup/{run.sh,test.toml,sha256_test.c,golden/*}.

**Item 3: kernel builtins**
- Tools/toolchain/compiler-rt-kext.sh: `[--verify] [--refetch] [--print-archive] [-j <jobs>]`.
- Tools/toolchain/compiler-rt-kext/{fetch.sh,build.sh,key.sh,manifest.toml,_PROVENANCE}.
- Cache: `build/toolchain/compiler-rt-kext-<key>/lib/darwin/libclang_rt.cc_kext.a`, universal x86_64 + arm64 + arm64e, 123 builtins per slice. Current key: 90e35c039987a49f1ef11055a1e18521b55be28d8e8b8c4b6b358b5712aeb33e.
- No file that feeds the LLVM cache key was changed.
- Test: Tests/toolchain/compiler-rt-kext/{run.sh,kernel.c,test.toml}.

**Item 4: libfirehose_kernel**
- Manifests/libfirehose_kernel/{fetch.sh,build.sh,manifest.toml,PROVENANCE}.
- New VENDORS entry `apple-libdispatch`: apple-oss-distributions/libdispatch, tag libdispatch-1542.100.32, commit 701f4d1a24ae9c6863901bbbb22624b7d1b87321, Apache-2.0, fetched to build/vendor/apple-libdispatch.
- The firehose sources are public. distribution-macOS tag `macos-265` release.json lists libdispatch-1542.100.32 next to xnu-12377.121.6.
- swift-corelibs-libdispatch also has src/firehose, but its four files differ by sha256, so it is not used.
- Apple's target is one source (src/firehose/firehose_buffer.c) and one unifdef'd header (os/firehose_buffer_private.h).
- Test: Tests/toolchain/libfirehose-kernel/{run.sh,consumer.c,kernel_side.c,test.toml}.

**Shared files, additive edits only**
- Tools/ci/layout.txt: +`comp Kernel/libfirehose_kernel`, `comp Tools/xnu-setup`, `tool Tools/toolchain/compiler-rt-kext`.
- Docs/DESIGN.md 3.2: the same three names.
- Tools/ci/gates.sh: shellcheck globs + `Tests/tools/*/*.sh Manifests/libfirehose_kernel/*.sh Tools/xnu-setup/*.sh` on both lines.
- VENDORS: cctools-port commit ef969083ae → 7c795a0577400813459beed403ac1399197cd9a5, plus the apple-libdispatch entry.

## 2. Verification (last runs, 2026-12-17; logs in .scratch/link-tools/final/f1 and f2)

| Command | Exit | Summary line |
|---|---|---|
| `bash Tools/toolchain/ld64.sh -j 2` | 0 | `ld64 OK: 3841dfb6865abb0f…` |
| `bash Tools/toolchain/ld64.sh --verify -j 2` | 0 | `ld64 verify: rebuild matches the recorded hashes` |
| `bash Tools/toolchain/compiler-rt-kext.sh -j 2` | 0 | `compiler-rt-kext: 123 builtins x 3 slices -> …` |
| `bash Tools/toolchain/compiler-rt-kext.sh --verify -j 2` | 0 | `compiler-rt-kext verify: rebuild matches the recorded hash` |
| `bash Tests/toolchain/ld64-kernel-link/run.sh` | 0 | `ld64-kernel-link: 56 checks passed, 0 failed` |
| `bash Tests/toolchain/compiler-rt-kext/run.sh` | 0 | `compiler-rt-kext: 69 checks passed, 0 failed` |
| `bash Tests/tools/xnu-setup/run.sh` | 0 | `xnu-setup: 221 checks passed, 0 failed` |
| `JOBS=2 bash Tests/toolchain/libfirehose-kernel/run.sh` | 0 | `libfirehose-kernel: 54 checks passed, 0 failed` |
| `JOBS=2 forge test ld64-kernel-link compiler-rt-kext xnu-setup libfirehose-kernel` | 0 | `test: 4 passed, 0 failed, 0 skipped` |
| `forge test ld64-kernel-link` (after two checks were added) | 0 | `test: 1 passed, 0 failed, 0 skipped` |
| `bash Tools/xnu-setup/build.sh <new dir>`, twice | 0 | `xnu-setup: 5 programs -> …`; the five sha256 are identical across the two builds |
| `forge vendors check` | 0 | `26 vendored trees match their pins; 34 provenance files match VENDORS` |
| `bash Tools/ci/check-vendored-licenses.sh` (real tree) | 0 | `7 fetched trees scanned whole, none with prohibited licence text` |
| gates.sh:81 shellcheck line with the new globs, plus `bash -n` | 0 | no output |

- **What the ld64 test covers:** MH_EXECUTE, LC_UNIXTHREAD, segment addresses, `-r`, alias and export lists, the archiver, strip, on x86_64 and arm64.
- **Firehose test conditions:** it needs `build/toolchain/buildtools-5343a040…/bin` first on PATH, and it runs `Kernel/make.sh <arch> <dir> exporthdrs` for both architectures.
- **Four-test `forge test` run:** this was the 54-check version of the ld64 test; the single-test re-run covers the 56-check version.
- **Gates on a copy:** the gates read `git ls-files` and I may not touch the index, so they ran on a copy of the tree made into its own git repository (.scratch/link-tools/gates/g3). The copy holds tracked and untracked files but not the contents of Kernel/xnu.
  - `check-host-tools.sh`: exit 0, `host tool gate OK: 338 files scanned`.
  - `check-spdx.sh`: exit 0, `SPDX gate: OK`.
  - `check-layout.sh`: exit 0, `layout gate: OK`.
  - `check-format.sh` (clang-format 18): exit 0, `format gate: OK`.

Manual probes, not part of any test:
- **newvers against perl:** compared with `perl config/newvers.pl` over 34 cases × 2 templates. 66 outputs are byte-identical; 2 differ by design (a MasterVersion variant with no digit is refused).
- **Sanitizers:** ASan/UBSan over 938 runs of the tools on test, malformed and truncated inputs gave 0 findings.
- **dsymutil:** run in the makefile's exact form on small `-g` kernel images linked by ld64. Exit 0 on x86_64 and arm64, and the dSYM UUID equals the image's.

## 3. Kernel/make.sh integration recipe (make.sh not edited)

```sh
bash "$root/Tools/toolchain/ld64.sh" -j "$jobs"
bash "$root/Tools/toolchain/compiler-rt-kext.sh" -j "$jobs"
bash "$root/Manifests/libfirehose_kernel/fetch.sh"
ld64_bin=$(bash "$root/Tools/toolchain/ld64.sh" --print-bin)
cc_kext=$(bash "$root/Tools/toolchain/compiler-rt-kext.sh" --print-archive)
bash "$root/Tools/xnu-setup/build.sh" "$run/$target/xnu-setup/bin"; xs=$run/$target/xnu-setup/bin
for t in kextsymboltool setsegname installfile; do seed "$t" "$xs/$t" "$t.o"; done   # replaces the `false` seeds
ksdk=$run/$target/kernel-sdk                                                        # per-run, not the shared sysroot
bash "$root/Manifests/libfirehose_kernel/build.sh" header "$root/build/vendor/apple-libdispatch" "$ksdk"
extra+=(-I"$ksdk/usr/local/include/kernel")                                         # into CFLAGS_EXTRA
# added to every make call:
#   LD="clang++ --target=$target-macosx -nostdlib --ld-path=$ld64_bin/ld64 -Wl,-Z"
#   LIBTOOL="$ld64_bin/cctools-libtool"  STRIP="$ld64_bin/cctools-strip"
#   NM="$(type -P llvm-nm)"  LIPO="$(type -P llvm-lipo)"
#   DSYMUTIL="$(type -P dsymutil)"   (or BUILD_DSYM=0)
#   BUILD_LTO=0
#   NEWVERS="$xs/newvers"  PLUTIL="$xs/plutil"
#   LD_KERNEL_LIBS="$cc_kext"
#   LDFLAGS_KERNEL_SDK="-L$ksdk/usr/local/lib/kernel"
#   env KERNEL_BUILD_DATE / KERNEL_BUILD_OBJROOT (optional, fixed values for reproducible version strings)
# make ... exporthdrs
bash "$root/Manifests/libfirehose_kernel/build.sh" archive "$arch" "$root/build/vendor/apple-libdispatch" "$src" "$obj" "$ksdk"
# make ... <build goal>
```

- **Never GNU ld:** xnu's `LD = $(KC++) -nostdlib` (MakeInc.def:890) runs the clang++ driver. Without `--ld-path` the driver line on this host prints `"/usr/bin/ld"` (observed with `-###`). With `--ld-path=<abs>/ld64` the linker line starts with that path (test). A `--ld-path` naming no program ends in `clang++: error: invalid linker name in argument` with exit 1 and no output, not a lookup by name (test).
- **`-Wl,-Z`:** stops ld64 searching the host's /usr/lib and /usr/local/lib.
- **`LD_KERNEL_LIBS` by path:** the driver drops `-lcc_kext` silently when `<resource-dir>/lib/darwin/libclang_rt.cc_kext.a` is absent (test). A `-resource-dir` overlay also works (test) but is not recommended.
- **CTF needs no variables:** `forge sdk -find ctfmerge` prints nothing, so MakeInc.cmd:283 sets DO_CTFMERGE := 0.
- **HOST_CC:** it should gain `-fuse-ld=lld`.
- **INSTALL:** the `INSTALL=install` override can stay, or be dropped so xnu's default runs our installfile (`-c -S -m` supported).
- **buildtools (other lane):** call `bash "$ROOT/Tools/xnu-setup/build.sh" "$OUT/bin"` after the other programs. Add `Tools/xnu-setup/build.sh` and `Tools/xnu-setup/src/*` to buildtools/key.sh inputs and the five names to its hash list. `xs` then becomes the buildtools bin directory.

## 4. Decisions taken

1. **cctools-port pin moved one commit.** It is a branch pin and the fetch refuses a stale head. The delta is 15 lines in ld64's relocatable-file parser, active only when `OSXCROSS_GCC_LIBSTDCXX` is set.
2. **BUILD_LTO=0.** The stage-1 LLVM installs no libLTO, and adding it changes the LLVM cache key. ld64 without libLTO does not fail on bitcode: it warns and drops the file, and the test asserts this.
3. **One ld64 entry, cctools tools under a prefix.** The entry carries ld64 plus cctools' archiver and strip, installed as `cctools-libtool` and `cctools-strip`.
   - The bare names are on the host-tool deny list; the prefix passes the gate with no exemption and cannot be found by a PATH lookup.
   - llvm-strip refuses any image with LC_SEGMENT_SPLIT_INFO (asserted in the test); xnu calls the archiver as `-ca -filelist`.
   - llvm-nm (`-gj`), llvm-lipo (`-create`) and dsymutil are used as they are. No cctools nm, lipo or otool, and no separate `cctools` manifest as S02 lists.
   - Tools sit in `usr/bin`, not `bin`, because forge takes the newest `build/toolchain/*/bin` for the build tools.
4. **Deviation from the archived design:** S02 says kextsymboltool, setsegname and installfile "build as host tools from Kernel/xnu/SETUP/"; I reimplemented them.
   - A compat layer for libc.h, mach-o/swap.h, mach-o/arch.h, mach_init, uuid, copyfile and sys/attr.h would be larger than the programs (upstream 276/975/150 lines, ours 241/579/171).
   - Apple's read Mach-O without bounds checks, write a random LC_UUID and use the host page size. Ours derive the UUID from content, use the target page size and write atomically.
   - decomment and replacecontents still build from SETUP.
5. **newvers:** never runs `git describe`, compares roots as paths, refuses a variant with no digit, prefixes messages with `newvers:`.
6. **plutil:** only `-lint`, `-convert xml1|binary1` and `-extract <keypath> raw`. Other formats are refused.
7. **xnu-setup test in its own directory.** It has its own test.toml, picked up by gates.sh through `forge test`. Tests/tools/run.sh and its counted line (241) are untouched; you suggested adding to run.sh, and I avoided that to keep clear of concurrent edits.
8. **compiler-rt-kext:** no second pin (reads the llvm-project pin from VENDORS), narrow sparse fetch, generic C builtins only. arm64e slice because xnu's arm64 kernel objects are arm64e. The only external symbol is `_panic`.
9. **libfirehose_kernel:** compiled as an XNU_KERNEL_PRIVATE unit against xnu's `obj/EXPORT_HDRS`, not an installed Kernel.framework as Apple does; arm64 uses xnu's VMAPPLE board flags. Manifest is `state = "incomplete"`, `sources = []` because forge cannot build it alone.
10. **No CTF:** the design says so, and ctfconvert/ctfmerge are CDDL.

## 5. Not done / Not verified

- Not verified: a real xnu link. No Kernel/make.sh run past `exporthdrs` used these settings.
- Not verified: dsymutil, cctools-strip and llvm-nm on the real kernel image.
- Not verified: the bare `lipo -detailed_info` call in config/Makefile:163 and MakeInc.san:64 (KASAN / multi-arch install only).
- Not verified: that CFLAGS_EXTRA reaches the C++ units that include the firehose header (OSKext.cpp).
- Not verified: the four tests inside the CI gate image. They fetch from github.com and need the stage-1 LLVM and build tools on PATH.
- Not verified: Tests/tools/run.sh and Tests/gates/planted.sh after the layout and gates.sh edits (not re-run).
- Not verified: any boot of anything linked here.
- Not done: Kernel/make.sh, buildtools and CI workflow wiring, including CI cache steps for the two new entries.
- Not done: ld64 with libLTO; arm64 SPTM/TXM link libraries (`-lsptm_xnu`, `-lTrustedExecutionMonitor_Kernel`).
- Leftover: Tools/toolchain/libdispatch/key.sh is now unused (ld64/key.sh keys the library); its manifest says so.
- STATUS.md (about line 1921) still names the old cctools-port commit ef969083ae. Proposed STATUS entries and five unnumbered ADR drafts are in the notes file.
- llvm-lipo 21.1.6 crashes on `-archs`/`-info` of a thin archive (it casts the archive to a bitcode file). `-create` and fat archives work, which is all the builds use; tests read a thin archive's architecture with llvm-objdump.

Memory: nothing from user memory was used.