<!-- SPDX-License-Identifier: BSD-2-Clause -->
<!-- Copyright (c) 2026 The GRAPHYX Authors -->

# W2d link tools lane: working notes

Lane: native link toolchain for xnu (ld64 cache entry, Tools/xnu-setup host tools,
libclang_rt.cc_kext.a, libfirehose_kernel). Notes are appended as work proceeds; the
final section "Result" is the summary of record.

## Log

- 2026-12-17 18:12 UTC `bash Tools/toolchain/ld64/fetch.sh` exit 1:
  `error: cctools-port ref 1035.1.102-ld64-957.1 is 7c795a0577400813459beed403ac1399197cd9a5 upstream, the pin is ef969083aecf77dee1814d6961a06b88af23edef`.
  The pin names a branch (the fork cuts no tag for this version pair) and the branch
  moved by exactly one commit on 2026-12-10: `7c795a0 ld64: Skip compact unwind warnings
  for GCC's runtime in OSXCross`, +15 lines in
  `cctools/ld64/src/ld/parsers/macho_relocatable_file.cpp`, active only when the
  environment variable `OSXCROSS_GCC_LIBSTDCXX` is set (diff read in
  `.scratch/link-tools/cctools-delta/repo`; `git merge-base --is-ancestor ef969083 7c795a05` exit 0).
  Decision: re-pin to `7c795a0577400813459beed403ac1399197cd9a5` (VENDORS line 82 and
  `Tools/toolchain/ld64/_PROVENANCE`), because the repo's fetch refuses a branch pin that
  is not the branch tip, by design (see the bmake comment in VENDORS). Then
  `bash Tools/toolchain/ld64/fetch.sh` exit 0: `fetch cctools-port: 1035.1.102-ld64-957.1
  at 7c795a057740, 6 pruned paths never downloaded`.
- 18:14-18:30 UTC ld64 entry. Facts established by running things:
  - `Tools/toolchain/libdispatch/build.sh` now also builds the tree's own
    `src/BlocksRuntime` (`lib/libBlocksRuntime.a`, `include/Block.h`): the CI image has no
    libblocksruntime package (`Tools/ci/Containerfile` lists none), the local host does.
  - The old `ld64/build.sh` linked with `clang++ -o` and no `-fuse-ld=lld`, i.e. through
    GNU `/usr/bin/ld` on this host and through nothing in the CI image. Fixed (`-fuse-ld=lld`).
  - It reported `PROJECT:ld64-LD64_VERSION_NUM`; now `-DLD64_VERSION_NUM=957.1` (read from
    the tree's configure.ac) and the build stops if `ld64 -v` does not name it.
  - Reproducible: `-ffile-prefix-map`, `-g0`, `SOURCE_DATE_EPOCH` = pinned commit date
    (Options.cpp prints `__DATE__`/`__TIME__`), `llvm-ar rcsD`, `--build-id=none`.
    `bash Tools/toolchain/ld64.sh --verify -j 2` exit 0: `ld64 verify: rebuild matches the
    recorded hashes` (first entry, key dfb2a388...; log `.scratch/link-tools/logs/ld64-verify-1.log`).
  - cctools `libtool` builds from `misc/libtool.c` + the `libmacho`/`libstuff` lists of the
    tree's own Makefile.am; `libtool -ca -filelist` works (test).
  - **llvm-strip 21.1.6 cannot strip a kernel image**: every form (`-S`, `-x`, `-S -x`)
    exits 1 with `error: shared library is not yet supported` on any image with
    `LC_SEGMENT_SPLIT_INFO`, which `-Wl,-add_split_seg_info` (always passed for the kernel)
    creates; without that load command the same strip exits 0. So the entry also builds
    cctools `strip` (`misc/strip.c`); `strip -S -x in -o out` exit 0 on x86_64 and arm64 images.
  - **ld64 without LTO_SUPPORT does not error on bitcode**: it prints
    `ld: warning: ignoring file X, building for macOS-x86_64 but attempting to link with file
    built for unknown-unsupported file format ( 0xDE 0xC0 0x17 0x0B ...` and goes on; a link
    that needs a symbol from it then fails `Undefined symbols`. Hence BUILD_LTO=0 is mandatory.
  - ld64's default search path makes it print `ld: warning: directory not found for option
    '-F/System/Library/Frameworks/'` and, worse, search the build host's /usr/lib and
    /usr/local/lib for `-l` libraries. `-Wl,-Z` on the driver line removes both.
  - forge's `buildtools_bin()` (Tools/forge/src/bootstrap.rs) returns the newest
    `build/toolchain/*/bin`; the ld64 entry therefore keeps its tools in `usr/bin`, not `bin`.
- Later the same day, ld64 entry finished:
  - The two cctools programs are installed as `usr/bin/cctools-libtool` and
    `usr/bin/cctools-strip`, not under their bare names. Reason: the bare names are on the
    host-tool deny list (`Tools/ci/check-host-tools.sh`, legacy and strict lists) because
    they are also GNU programs; a prefixed name passes the gate with no exemption and can
    never be found by a PATH lookup for the bare one. xnu takes both as paths (LIBTOOL,
    STRIP). cctools' archiver looks at argv[0] only for "ranlib".
  - `Tools/toolchain/ld64/_PROVENANCE`, `ld64/manifest.toml`, `libdispatch/manifest.toml`
    now state the true condition (`state = "working"`, `recipe = "Tools/toolchain/ld64.sh"`).
    `libdispatch/key.sh` is no longer used by anything (ld64/key.sh keys the library with
    the linker); it is left in place and its manifest says so.
  - llvm-lipo 21.1.6 crashes on `-archs`/`-info` of a THIN archive (it casts the archive
    to a bitcode file: `printBinaryArchs` in llvm-lipo.cpp, read at the pinned tag). On fat
    archives and on `-create` it works, which is all the builds here use. Tests read a thin
    archive's architecture with `llvm-objdump --macho --private-header`.
  - dsymutil probe (manual, `.scratch/link-tools/dsym/d2`): kernel.c/second.c compiled `-g`,
    linked `-static -kernel -add_split_seg_info` by ld64, then the makefile's exact form
    `bash -c "dsymutil --arch=<a> <image> -o <image>.dSYM 2> >(grep -v ...)"`: exit 0 for
    x86_64 and arm64, 7 DW_TAG_subprogram each, dSYM LC_UUID equal to the image's.
- Item 2, `Tools/xnu-setup` (five programs, C11, no dependencies beyond libc/libm):
  - Design: SYSTEM-DESIGN.md S02 (lines 892-893, 952) names `Tools/xnu-setup/` and says the
    tools "build as host tools from Kernel/xnu/SETUP/". Deviation taken, deliberately, for
    three of them (setsegname, kextsymboltool, installfile): Apple's sources include
    `<libc.h>`, `<mach-o/swap.h>`, `<mach-o/arch.h>` (NXGetArchInfoFromName),
    `<mach/mach_init.h>`/`vm_page_size`, `<uuid/uuid.h>`, `<copyfile.h>`/`fcopyfile`,
    `<sys/attr.h>`; a compat layer that supplies those is larger than the three programs
    (upstream: setsegname.c 276 lines, kextsymboltool.c 975, installfile.c 150; ours: 241,
    579 and 171, plus a 97-line SHA-256), and the
    upstream programs read Mach-O without bounds checks, write a random LC_UUID
    (uuid_generate, so two builds of a kernel differ) and take the HOST page size. Ours:
    every offset checked, LC_UUID derived from the content (SHA-256, RFC 9562 version 8),
    target page size, atomic output. decomment and replacecontents still build from SETUP
    through xnu's own makefile with HOST_CC (Kernel/make.sh already does that).
  - newvers replaces config/newvers.pl (perl is denied). Differential run against the perl
    script on a host that has perl (`.scratch/link-tools/xnu-setup/c4/diff2`, manual, not
    part of the test since perl may not be run by the build): 34 cases x 2 templates, 66
    outputs byte-identical, 2 differ by design (a `config/MasterVersion` with no digit in
    the variant field is refused instead of producing an empty revision). Other deliberate
    differences: never runs `git describe` (RC_ProjectNameAndSourceVersion or the plain
    version is used), roots compared as paths not as regular expressions, messages
    prefixed `newvers:`, output replaced atomically.
  - plutil: `-lint [-s]`, `-convert xml1|binary1 [-s] [-o out]`, `-extract <keypath> raw
    [-n] [-o out]` (MakeInc.kernel:295 uses -extract when RC_DARWIN_KERNEL_VERSION is
    unset). Other formats are refused by name. Goldens are annotated hex written from the
    bplist00 layout (CFBinaryPList.c's published description) and XML written by hand.
  - Tests live in `Tests/tools/xnu-setup/` with their own test.toml, not inside
    `Tests/tools/run.sh`: gates.sh runs every non-qemu test.toml through `forge test`
    (gates.sh:152-173), so the test is picked up with no change to run.sh, whose counted
    line (241) therefore stays as it is. gates.sh's shellcheck globs gained
    `Tests/tools/*/*.sh`.
  - ASan/UBSan (manual, `.scratch/link-tools/xnu-setup/asan1/r2`): 938 runs over the test
    inputs, malformed plists and truncated Mach-O/bplist/XML prefixes, 0 findings.
- Item 3, `Tools/toolchain/compiler-rt-kext`:
  - No second pin: fetch.sh reads the llvm-project tag and commit from VENDORS and fetches
    only `compiler-rt/lib/builtins` and the licence (sparse, blobless) into
    `build/vendor/compiler-rt-builtins`. It reads none of the files that feed the LLVM key
    except the shared helpers fetch-pruned.sh/host-tool.sh, which it sources unmodified.
  - 123 generic C builtins x 3 slices (x86_64, arm64, arm64e: xnu's arm64 kernel objects
    are arm64e), `-mkernel`, universal archive via `llvm-lipo -create`. Only undefined
    symbol outside the archive: `_panic` (compilerrt_abort in KERNEL_USE mode).
  - clang drops `-lcc_kext` silently when `<resource-dir>/lib/darwin/libclang_rt.cc_kext.a`
    is absent (test asserts this), so the kernel link must name the archive by path.
- Item 4, `libfirehose_kernel`:
  - Source: apple-oss-distributions/libdispatch, tag `libdispatch-1542.100.32`, commit
    `701f4d1a24ae9c6863901bbbb22624b7d1b87321` (tag object 864af865...). Evidence that
    this is the macOS 26.5 version: apple-oss-distributions/distribution-macOS tag
    `macos-265`, release.json lists libdispatch-1542.100.32 and xnu-12377.121.6.
    The firehose sources ARE public there: `src/firehose/firehose_buffer.c`,
    `firehose_buffer_internal.h`, `firehose_inline_internal.h`, `os/firehose_buffer_private.h`,
    `xcodeconfig/libfirehose_kernel.xcconfig`. swift-corelibs-libdispatch also carries
    src/firehose but its four files differ (sha256) from the Apple tag, so it is not used.
  - Apple's target (pbxproj `libfirehose_kernel` + xcconfig): one source,
    `firehose_buffer.c`; one private header, `os/firehose_buffer_private.h`, run through
    unifdef `-DKERNEL=1 -DOS_FIREHOSE_SPI=1 -DOS_VOUCHER_ACTIVITY_SPI_TYPES=1
    -UOS_VOUCHER_ACTIVITY_SPI`; defines `KERNEL=1 DISPATCH_USE_DTRACE=0
    OS_ATOMIC_CONFIG_MEMORY_ORDER_DEPENDENCY=1 OS_ATOMIC_CONFIG_STARVATION_FREE_ONLY=0`;
    `-mkernel -nostdinc -Wno-packed`; installed to `/usr/local/lib/kernel/` and
    `/usr/local/include/kernel/os`.
  - Deviation from Apple's recipe: Apple compiles against an installed Kernel.framework
    (PrivateHeaders). We have none at that point, so the unit is compiled against the
    headers xnu's own `exporthdrs` pass writes to `obj/EXPORT_HDRS`, as an
    XNU_KERNEL_PRIVATE unit (without it `<TargetConditionals.h>` is wanted, which the
    kernel-private view replaces), and for arm64 with xnu's VMAPPLE board flags (arm64e).
  - The library defines `__firehose_buffer_create`, `__firehose_buffer_tracepoint_reserve`,
    `__firehose_buffer_tracepoint_flush`, `__firehose_merge_updates`,
    `__firehose_kernel_configuration_valid` (+3 internal globals) and takes from the kernel
    exactly: `__firehose_allocate`, `__firehose_buffer_kernel_chunk_count`,
    `__firehose_buffer_push_to_logd`, `__firehose_critical_region_enter/leave`,
    `__firehose_num_kernel_io_pages`, `current_thread`, `mach_continuous_time`, `panic`,
    `thread_tid`, and bzero (`___bzero` on x86_64, `_bzero` on arm64). xnu defines the
    firehose hooks in libkern/os/log.c and bsd/kern/subr_log.c.
- Gates, run on a copy of the tree (tracked + untracked files, without the contents of
  Kernel/xnu) made into its own git repository at `.scratch/link-tools/gates/g2` and, after the last edits, `g3`, because
  the gates read `git ls-files` and the lane may not touch the real index:
  `bash Tools/ci/check-host-tools.sh` exit 0 `host tool gate OK: 338 files scanned`;
  `bash Tools/ci/check-spdx.sh` exit 0 `SPDX gate: OK`; `bash Tools/ci/check-layout.sh`
  exit 0 `layout gate: OK`; `bash Tools/ci/check-format.sh` exit 0 `format gate: OK`.
  In the real tree: `bash Tools/ci/check-vendored-licenses.sh` exit 0 (`7 fetched trees
  scanned whole, none with prohibited licence text`); `forge vendors check` exit 0 (`26
  vendored trees match their pins; 34 provenance files match VENDORS`); the shellcheck
  line of gates.sh:81 with its new globs: no output, exit 0.

## Result

### What exists (all in the working tree, nothing committed)

| Item | Paths |
|---|---|
| ld64 entry | `Tools/toolchain/ld64.sh` (driver), `Tools/toolchain/ld64/{build.sh,key.sh,hash-tools.sh,fetch.sh,manifest.toml,_PROVENANCE}`, `Tools/toolchain/libdispatch/{build.sh,manifest.toml}`; VENDORS cctools-port pin moved to 7c795a05; cache `build/toolchain/ld64-<key>/usr/bin/{ld64,cctools-libtool,cctools-strip}` |
| ld64 test | `Tests/toolchain/ld64-kernel-link/{run.sh,kernel.c,second.c,test.toml}` |
| host tools | `Tools/xnu-setup/{build.sh,src/*.c,src/*.h}`, `Manifests/xnu-setup/manifest.toml`, `Tests/tools/xnu-setup/{run.sh,test.toml,sha256_test.c,golden/*}` |
| kernel builtins | `Tools/toolchain/compiler-rt-kext.sh`, `Tools/toolchain/compiler-rt-kext/{fetch.sh,build.sh,key.sh,manifest.toml,_PROVENANCE}`, `Tests/toolchain/compiler-rt-kext/{run.sh,kernel.c,test.toml}`; cache `build/toolchain/compiler-rt-kext-<key>/lib/darwin/libclang_rt.cc_kext.a` |
| firehose | `Manifests/libfirehose_kernel/{fetch.sh,build.sh,manifest.toml,PROVENANCE}`, VENDORS entry `apple-libdispatch`, `Tests/toolchain/libfirehose-kernel/{run.sh,consumer.c,kernel_side.c,test.toml}` |
| shared files | `Tools/ci/layout.txt` (+3 lines), `Docs/DESIGN.md` 3.2 (+3 names), `Tools/ci/gates.sh` (shellcheck globs: `Tests/tools/*/*.sh Manifests/libfirehose_kernel/*.sh Tools/xnu-setup/*.sh`) |

### Verification, as run last (2026-12-17, logs in `.scratch/link-tools/final/f1`, `f2`)

- `bash Tools/toolchain/ld64.sh -j 2` exit 0, `ld64 OK: 3841dfb6865abb0f...`.
- `bash Tools/toolchain/ld64.sh --verify -j 2` exit 0, `ld64 verify: rebuild matches the recorded hashes`.
- `bash Tools/toolchain/compiler-rt-kext.sh -j 2` exit 0 (key 90e35c039987...);
  `bash Tools/toolchain/compiler-rt-kext.sh --verify -j 2` exit 0, `compiler-rt-kext verify: rebuild matches the recorded hash`.
- `bash Tests/toolchain/ld64-kernel-link/run.sh` exit 0, `ld64-kernel-link: 56 checks passed, 0 failed` (re-run after two checks were added; the four-test `forge test` run below was the 54-check version; `forge test ld64-kernel-link` alone was re-run afterwards: exit 0, `test: 1 passed, 0 failed, 0 skipped`).
- `bash Tests/toolchain/compiler-rt-kext/run.sh` exit 0, `compiler-rt-kext: 69 checks passed, 0 failed`.
- `bash Tests/tools/xnu-setup/run.sh` exit 0, `xnu-setup: 221 checks passed, 0 failed`.
- `JOBS=2 bash Tests/toolchain/libfirehose-kernel/run.sh` exit 0, `libfirehose-kernel: 54 checks passed, 0 failed`
  (with `build/toolchain/buildtools-5343a040.../bin` first on PATH; it runs `Kernel/make.sh <arch> <dir> exporthdrs` for both architectures).
- `JOBS=2 forge test ld64-kernel-link compiler-rt-kext xnu-setup libfirehose-kernel` exit 0, `test: 4 passed, 0 failed, 0 skipped`.
- `bash Tools/xnu-setup/build.sh <new dir>` exit 0 twice into different directories: the five binaries have identical sha256.
- Gates: see the last Log entry.

### Kernel/make.sh integration recipe (make.sh is not edited by this lane)

```sh
# 1. The entries (each is a no-op when its cache entry exists).
bash "$root/Tools/toolchain/ld64.sh" -j "$jobs"
bash "$root/Tools/toolchain/compiler-rt-kext.sh" -j "$jobs"
bash "$root/Manifests/libfirehose_kernel/fetch.sh"
ld64_bin=$(bash "$root/Tools/toolchain/ld64.sh" --print-bin)
cc_kext=$(bash "$root/Tools/toolchain/compiler-rt-kext.sh" --print-archive)
# 2. The host tools. Until buildtools carries them (see below), a per-run build:
bash "$root/Tools/xnu-setup/build.sh" "$run/$target/xnu-setup/bin"
xs=$run/$target/xnu-setup/bin
# 3. Seed the real programs where make.sh seeds `false` today:
for t in kextsymboltool setsegname installfile; do
    seed "$t" "$xs/$t" "$t.o"
done
# 4. The firehose header, before any unit compiles, into a per-run SDK root
#    (not the shared build/<target>/sysroot, so a run stays non-destructive):
ksdk=$run/$target/kernel-sdk
bash "$root/Manifests/libfirehose_kernel/build.sh" header "$root/build/vendor/apple-libdispatch" "$ksdk"
extra+=(-I"$ksdk/usr/local/include/kernel")          # goes into CFLAGS_EXTRA
# 5. make, with these added to the variable list of every make call:
#      LD="clang++ --target=$target-macosx -nostdlib --ld-path=$ld64_bin/ld64 -Wl,-Z"
#      LIBTOOL="$ld64_bin/cctools-libtool"  STRIP="$ld64_bin/cctools-strip"
#      NM="$(type -P llvm-nm)"  LIPO="$(type -P llvm-lipo)"
#      DSYMUTIL="$(type -P dsymutil)"        (or BUILD_DSYM=0 to skip the dSYM)
#      BUILD_LTO=0
#      NEWVERS="$xs/newvers"  PLUTIL="$xs/plutil"
#      LD_KERNEL_LIBS="$cc_kext"
#      LDFLAGS_KERNEL_SDK="-L$ksdk/usr/local/lib/kernel"
#      KERNEL_BUILD_DATE=<fixed>  KERNEL_BUILD_OBJROOT=<fixed>   (environment, read by newvers; optional, for reproducible version strings)
#    HOST_CC should gain -fuse-ld=lld (the SETUP programs it links would otherwise go through the host's default linker).
#    Nothing is set for CTF: `forge sdk -find ctfmerge` prints nothing, so MakeInc.cmd:283 sets DO_CTFMERGE := 0.
#    INSTALL=install and the *_INSTALL_FLAGS overrides can stay, or be dropped so xnu's default
#    ($(OBJROOT)/SETUP/installfile/installfile -c -S -m ...) runs our installfile.
# 6. Two passes, because the archive needs xnu's exported headers:
#      make ... exporthdrs
bash "$root/Manifests/libfirehose_kernel/build.sh" archive "$arch" "$root/build/vendor/apple-libdispatch" "$src" "$obj" "$ksdk"
#      make ... <the build goal>
```

Why each linker setting:
- `LD=... --ld-path=<abs>/ld64`: xnu's `LD = $(KC++) -nostdlib` (MakeInc.def:890) runs the
  clang++ driver, which for a Darwin target looks up a program named by the denied bare
  linker name on PATH; `--ld-path` makes it exec exactly the given file and nothing else
  (the test checks with `-###` that the linker line starts with that path, and that a
  `--ld-path` naming no program ends in `clang++: error: invalid linker name in argument`
  with exit 1 and no output, instead of a lookup by name). Without `--ld-path` the same
  driver line on this host prints `"/usr/bin/ld"`, the GNU linker (observed with `-###`).
  `-fuse-ld=` is not used: its absolute-path form is deprecated in favour of `--ld-path`.
- `-Wl,-Z`: ld64 otherwise searches the build host's /usr/lib and /usr/local/lib.
- `BUILD_LTO=0`: see the ADR draft below.
- `LD_KERNEL_LIBS=<archive path>`: `-lcc_kext` is dropped silently by the driver when the
  resource directory has no `lib/darwin/libclang_rt.cc_kext.a`; an explicit path cannot be
  dropped. (Alternative, not recommended: `-resource-dir <overlay>` on the link line; it
  would have to mirror the whole resource directory.) corecrypto's kernel archive is a
  separate input (other lane) and goes into LD_KERNEL_ARCHIVES by path.
- `LDFLAGS_KERNEL_SDK`: LD_KERNEL_ARCHIVES is `$(LDFLAGS_KERNEL_SDK) -lfirehose_kernel`.

How buildtools should carry the host tools (Tools/toolchain/buildtools/ is another lane's):
in `Tools/toolchain/buildtools/build.sh`, after the other programs are in `$OUT/bin`,
`bash "$ROOT/Tools/xnu-setup/build.sh" "$OUT/bin"` (needs clang and ld.lld on PATH; it
refuses a directory that already holds one of the five names); add
`Tools/xnu-setup/build.sh` and `Tools/xnu-setup/src/*` to the inputs of buildtools/key.sh
and `setsegname kextsymboltool installfile newvers plutil` to its hash list. Then `xs` in
the recipe is the buildtools bin directory.

### Decisions taken

1. cctools-port pin moved one commit (branch pin; the fetch refuses a stale branch head).
2. BUILD_LTO=0 (ADR draft below).
3. The ld64 entry carries ld64 plus cctools' archiver and strip (as cctools-libtool,
   cctools-strip); llvm-nm and llvm-lipo are used as they are (`-gj`, `-create`); no
   cctools nm/lipo/otool. One entry, not the separate `cctools` manifest S02 lists: the
   two come from one pinned tree and one build.
4. setsegname, kextsymboltool, installfile reimplemented rather than built from SETUP
   (deviation from S02's wording; reasons in the Log).
5. newvers and plutil: the documented differences from the perl script / Apple's plutil.
6. xnu-setup's test in its own directory; Tests/tools/run.sh untouched.
7. compiler-rt-kext: no second pin, narrow fetch, three slices, linked by explicit path.
8. libfirehose_kernel from Apple's libdispatch at the release tag, built inside the
   kernel build against EXPORT_HDRS; manifest `state = "incomplete"`, `sources = []`
   because forge cannot build it by itself.
9. No CTF: the design says so (S02: "the build sets no CTF variables"); ctfconvert/ctfmerge
   are CDDL, which is not an accepted licence.

### Not done / Not verified

- Not verified: a real xnu link. No run of Kernel/make.sh past `exporthdrs` was made with
  these settings (make.sh belongs to another lane and units still fail to compile there);
  every tool is proven on small objects with xnu's flags, not on the kernel.
- Not verified: dsymutil on the real kernel image (only the small-image probe above);
  cctools-strip and llvm-nm on the real image; the `lipo -detailed_info` call in
  config/Makefile:163 and MakeInc.san:64, which runs a bare `lipo` from PATH (KASAN /
  multi-arch install only; not part of an x86_64 RELEASE build).
- Not verified: that CFLAGS_EXTRA reaches C++ units (OSKext.cpp includes the firehose header).
- Not verified: the four tests inside the CI gate image (they fetch from github.com and
  need the stage-1 LLVM and build tools on PATH); Tests/tools/run.sh and
  Tests/gates/planted.sh were not re-run after the layout/gates.sh edits.
- Not verified: an arm64 or x86_64 boot of anything linked here.
- Not done: Kernel/make.sh, buildtools and CI workflow wiring (other lanes' files); CI
  cache steps for `build/toolchain/ld64-<key>` and `compiler-rt-kext-<key>` in
  `.github/workflows` (not touched).
- Not done: ld64 with libLTO; cctools lipo/nm/otool; arm64 SPTM/TXM libraries
  (`-lsptm_xnu`, `-lTrustedExecutionMonitor_Kernel`, MakeInc.def:1183) are outside this lane.
- Leftover: `Tools/toolchain/libdispatch/key.sh` is unused.
- STATUS.md line ~1921 still names the old cctools-port commit ef969083ae.

### Proposed STATUS.md text (not applied; STATUS.md is another lane's file)

- WP1.4a: "ld64 is a stage-1 cache entry: `Tools/toolchain/ld64.sh` fetches cctools-port
  (branch 1035.1.102-ld64-957.1 at 7c795a0577) and swift-corelibs-libdispatch, builds
  libdispatch and libBlocksRuntime statically into ld64 957.1, and installs
  `build/toolchain/ld64-<key>/usr/bin/{ld64,cctools-libtool,cctools-strip}`; `--verify`
  rebuilds to identical hashes. Built without libLTO. Test: Tests/toolchain/ld64-kernel-link
  (56 checks: MH_EXECUTE, LC_UNIXTHREAD, segment addresses, -r, alias and export lists,
  archiver, strip, on x86_64 and arm64). Not yet called by Kernel/make.sh or CI."
- New: "Tools/xnu-setup: setsegname, kextsymboltool, installfile, newvers (replaces
  config/newvers.pl), plutil (-lint, -convert xml1|binary1, -extract raw). Built by
  Tools/xnu-setup/build.sh; Tests/tools/xnu-setup (221 checks). Not yet in the build-tools
  entry; Kernel/make.sh still seeds `false` for the first three."
- New: "compiler-rt-kext: libclang_rt.cc_kext.a (x86_64, arm64, arm64e) from the pinned
  llvm-project's compiler-rt/lib/builtins, cache entry `compiler-rt-kext-<key>`,
  reproducible; Tests/toolchain/compiler-rt-kext (69 checks)."
- New: "libfirehose_kernel: Apple libdispatch-1542.100.32 (VENDORS `apple-libdispatch`),
  header and archive built by Manifests/libfirehose_kernel/build.sh against xnu's exported
  headers; Tests/toolchain/libfirehose-kernel (54 checks, both architectures). Not yet
  called by Kernel/make.sh."

### ADR drafts (unnumbered; DECISIONS.md is another lane's file)

**The kernel is linked without LTO until ld64 carries libLTO.**
xnu compiles its units `-flto=full` unless BUILD_LTO=0. Linking bitcode needs ld64 built
with LTO_SUPPORT against a `libLTO.so` of the same LLVM that compiled the units. The
stage-1 LLVM does not install libLTO (its distribution components are fixed in
Tools/toolchain/llvm/build.sh, which feeds the LLVM cache key), so adding it means a new
LLVM key and a multi-hour rebuild of the cache, and ld64 would then load a shared library
from another cache entry at run time. An ld64 without it does not fail on bitcode: it
warns and leaves the file out. Decision: the kernel build passes BUILD_LTO=0; the ld64
test asserts the warning so the day the linker reads bitcode is noticed. Consequence: no
cross-unit inlining in the kernel; revisit when the LLVM entry is next rebuilt for another
reason, by adding LTO to its components and LTO_SUPPORT to ld64/build.sh.

**Apple-format tools that share a name with a GNU program are installed under a prefix
and passed by path.**
ld64 is installed as `ld64`, cctools' archiver and strip as `cctools-libtool` and
`cctools-strip`, in `build/toolchain/ld64-<key>/usr/bin`, which is never on PATH. The
clang driver gets the linker as `--ld-path=<absolute>`, xnu's makefiles get LIBTOOL and
STRIP as paths. Rationale: ADR-17 forbids the GNU programs; with bare names a missing
entry silently falls through to the host's, and the host-tool gate cannot tell the two
apart. LLVM's tools are used wherever they take the flags xnu passes (llvm-nm, llvm-lipo,
dsymutil); cctools' strip is needed because llvm-strip refuses any image with
LC_SEGMENT_SPLIT_INFO, and cctools' archiver because xnu calls it as `-ca -filelist`.

**xnu's Mach-O setup tools are ours (Tools/xnu-setup), not builds of Kernel/xnu/SETUP.**
Supersedes the sentence of S02 that builds kextsymboltool, setsegname and installfile from
SETUP. Rationale and scope as in the Log (item 2). newvers replaces config/newvers.pl
because perl is a denied host tool; plutil is the subset the kernel build runs.

**The kernel's compiler builtins are a separate cache entry, linked by path.**
libclang_rt.cc_kext.a is built from the pinned llvm-project's compiler-rt/lib/builtins by
Tools/toolchain/compiler-rt-kext.sh, keyed apart from the LLVM entry, and the kernel link
names the archive file instead of `-lcc_kext`. Rationale: putting it into the LLVM
resource directory would change the LLVM entry (key and hashes); the driver drops
`-lcc_kext` without a word when the file is missing, so a path is the only form that
fails loudly.

**libfirehose_kernel is Apple's, from the libdispatch tag of the kernel's release, built
inside the kernel build.**
Source apple-oss-distributions/libdispatch at the tag distribution-macOS names for the
release (26.5: libdispatch-1542.100.32), fetched, never committed. It is compiled between
xnu's exporthdrs pass and the link, against obj/EXPORT_HDRS, because we have no installed
Kernel.framework; its header is installed first, since xnu's units include it.

## Corrections (after the independent review, 2026-12-17)

All runs below used `source /home/user/toolchains/env.sh`; outputs in new directories
`.scratch/link-tools/corr-*`. Nothing was committed, stashed or reset.

1. **setsegname check that could not fail (medium).** `Tests/tools/xnu-setup/run.sh` has a
   new `has_line <name> <file> <line>` (whole line, leading/trailing blanks aside, bash
   `read`, no grep). Every segment check (`__text __KLD` and the rest), the wildcard line of
   kextsymboltool, the three llvm-nm lines (`U _a` would also have matched `U _ab`) and the
   newvers `###KERNEL_VERSION_LONG###` line now use it; `13 replacements` became
   `... 13 replacements`. New check: `-i __KLD` leaves `__const __KLD` too. `has` (substring)
   stays only where the text is part of a longer line (KEXTBUNDLE, version.c, plutil XML).
   Mutants (`.scratch/link-tools/corr-mut-1`): m0 unchanged 230/230 exit 0; m8 (`-i`
   ignored, the review's mutant) exit 1, `228 checks passed, 2 failed` (both -i checks).
2. **ld64 test linked arm64, xnu links arm64e (medium).** `Tests/toolchain/ld64-kernel-link`
   now compiles (`--target=arm64e-graphyx-macosx`), links and `-r`-links arm64e exactly as
   MakeInc.def does (`-arch arm64e`). kernel.c gained a code pointer in constant data
   (`signed_function_pointer = target_function`). New checks (56 -> 65): object is
   `ARM64 E PAC00 OBJECT`; it carries an ARM64_RELOC_AUTHENTICATED_POINTER (type 11) to
   `_target_function`; image is `ARM64 E PAC00 EXECUTE`; LC_SEGMENT_SPLIT_INFO present; link
   log empty; LC_DYLD_CHAINED_FIXUPS present; `pointer_format = 7
   (DYLD_CHAINED_PTR_ARM64E_KERNEL)`; `imports_count = 0`; the word at `_data_const` decodes
   as a plain rebase (auth 0, bind 0, 43-bit target = `_hib_data` - __TEXT vmaddr) and the
   word at `_signed_function_pointer` as an authenticated rebase (auth 1, bind 0, key IA,
   no address diversity, 32-bit target = `_target_function` - __TEXT vmaddr). Observed
   words: `001000000001c000` (target 0x1c000, next 2 strides) and `8000000000008000`.
   test.toml description updated. Mutants (`.scratch/link-tools/corr-mut-2`): back to
   `-arch arm64` exit 1, `56 checks passed, 9 failed`; kernel.c without the signed pointer
   exit 1, `63 checks passed, 2 failed`.
   Consequence for the boot lane: the arm64 kernel handed to Boot/loader has kernel-format
   chained fixups (format 7, targets as offsets from the Mach header, auth rebases signed
   with key IA / diversity 0 for C function pointers); the loader (or the kernel's own
   early rebase) must apply them, including signing auth rebases when PAC is on.
3. **"atomic output" overstated (low).** Fixed in the code rather than the text: new
   `Tools/xnu-setup/src/output.h` (`write_output`): a regular file or a new name is written
   to `<path>.XXXXXX` beside it (mkstemp), chmod 0755 less the umask (what the old
   `open(..., 0755)` gave), renamed over the name; a non-regular existing name (/dev/null,
   a pipe) is written in place so the device node is not replaced. setsegname and
   kextsymboltool use it (setsegname.c 231 lines, kextsymboltool.c 569, output.h 89), so the
   Log item 2 sentence "atomic output" is now true. kextsymboltool still removes its output
   on an error (`fail()`), as before. New checks: second name (hard link) of the old output
   keeps the old bytes after a rerun (setsegname, kextsymboltool), no `<name>.XXXXXX` left,
   setsegname output mode = 0755 & ~umask. Mutants writing in place
   (`corr-mut-1/m10-inplace-seg`, `m11-inplace-kext`): exit 1, `229 checks passed, 1 failed`
   each (the rename check). The existing `/dev/null` check still passes.
4. **Header step left a directory in /tmp per call (low).** `Manifests/libfirehose_kernel/
   build.sh header` no longer creates any scratch file: unifdef writes to stdout, held in
   the shell (a trailing `x<status>` keeps trailing newlines and carries unifdef's exit
   status), compared with the installed header by `cmp -`, and only when different written
   to `<dest>.new.$$` and renamed over it (`install_text`). The archive step had the same
   growth inside `<obj>/libfirehose_kernel` (a `mktemp` file plus `.a` per call); it now
   rebuilds one `libfirehose_kernel.a` there (`llvm-ar rcsD` replaces the one member).
   Outputs unchanged: header sha256 14be8d31d6688289... as in the review run; archives
   x86_64 1fc780a7a5bea671..., arm64 72f92f4802409d9d... (the review's hashes). New checks
   (54 -> 60): TMPDIR set to an empty run directory stays empty; the header directory holds
   only the header; the object directory lists the same three files after the second build.
   The 20 `/tmp/libfirehose-header.*` directories made by earlier runs are still there (not
   deleted by me); one-time cleanup for the user: `rm -r /tmp/libfirehose-header.*`.
5. **STATUS pin line (low).** See the replacement text below.

Not changed (review observation): `compat_corecrypto.h` provenance. It is worth a paragraph
in `Tools/toolchain/ld64/_PROVENANCE`, but that file is an input of the ld64 cache key
(`ld64/key.sh` line 23), so a comment there forces a full ld64 rebuild and voids the
verified entry 3841dfb6...; I added it, saw that, and took it out again (key confirmed
unchanged: `ld64.sh --print-bin` -> `ld64-3841dfb6...`). Text to add at the next key
change: "cctools/ld64/src/3rd/compat_corecrypto.h (included by ld/OutputFile.cpp and
ld/libcodedirectory.c) carries no licence text; its first lines say it was
machine-generated. It maps the corecrypto digest names ld64 uses (ccsha1_di, ccsha256_di,
ccdigest_init/update/final) onto the bundled public-domain sha1.c and sha256.c, contains no
corecrypto code, is not PureDarwin's MPL corecrypto, and is covered by the tree's APSL-2.0
pin."

### Verification after the corrections

| Command | Exit | Summary line |
|---|---|---|
| `BUILD_DIR=.scratch/link-tools/corr-1/xs-tests bash Tests/tools/xnu-setup/run.sh` | 0 | `xnu-setup: 230 checks passed, 0 failed` |
| `BUILD_DIR=.scratch/link-tools/corr-1/ld64-tests bash Tests/toolchain/ld64-kernel-link/run.sh` | 0 | `ld64-kernel-link: 65 checks passed, 0 failed` |
| `JOBS=2 BUILD_DIR=.scratch/link-tools/corr-2/fh-tests bash Tests/toolchain/libfirehose-kernel/run.sh` (buildtools-5343a040.../bin first on PATH) | 0 | `libfirehose-kernel: 60 checks passed, 0 failed` |
| `bash Tools/xnu-setup/build.sh .scratch/link-tools/corr-1/xs-det/bin1` and `bin2` | 0, 0 | five sha256 identical across both (setsegname 2f1252ec..., kextsymboltool 45b64b51..., installfile fe8a621f..., newvers 6f398d31..., plutil d065b9f5...) |
| gates on a git copy, `.scratch/link-tools/corr-gates-2/tree` (25270 files, Kernel/xnu excluded, env.sh not sourced): `check-host-tools.sh` | 0 | `host tool gate OK: 338 files scanned, no GPL program is invoked by the build` |
| `check-spdx.sh` | 0 | `SPDX gate: OK` |
| `check-layout.sh` | 0 | `layout gate: OK` |
| `check-format.sh` (clang-format 18.1.3) | 0 | `format gate: OK` |
| the `bash -n` loop and the shellcheck line of gates.sh, as written, in the same copy | 0 | no output |

compiler-rt-kext and the ld64 entry were not touched, so their earlier `--verify` runs
stand; not re-run.

### Proposed STATUS.md text (supersedes the block above)

- Replace STATUS.md lines 1920-1921 ("- WP1.4a, partial ... at `ef969083ae`, because") with:
  "- WP1.4a, partial (lane A, `wp/ld64-stage1`): Apple `ld64`/cctools are pinned to the
  `tpoechtrager/cctools-port` branch `1035.1.102-ld64-957.1` at
  `7c795a0577400813459beed403ac1399197cd9a5` (re-pinned from `ef969083ae` when the branch
  moved one commit: 15 lines in ld64's relocatable-file parser that act only under
  `OSXCROSS_GCC_LIBSTDCXX`), because"
- WP1.4a: "ld64 is a stage-1 cache entry: `Tools/toolchain/ld64.sh` fetches cctools-port
  (branch 1035.1.102-ld64-957.1 at 7c795a0577400813459beed403ac1399197cd9a5) and
  swift-corelibs-libdispatch, builds libdispatch and libBlocksRuntime statically into
  ld64 957.1, and installs `build/toolchain/ld64-<key>/usr/bin/{ld64,cctools-libtool,
  cctools-strip}`; `--verify` rebuilds to identical hashes. Built without libLTO. Test:
  Tests/toolchain/ld64-kernel-link (65 checks: MH_EXECUTE, LC_UNIXTHREAD, segment
  addresses, -r, alias and export lists, archiver, strip, on x86_64 and arm64e; for arm64e
  the PAC subtype and DYLD_CHAINED_PTR_ARM64E_KERNEL fixups, rebase and authenticated
  rebase decoded). Not yet called by Kernel/make.sh or CI."
- New: "Tools/xnu-setup: setsegname, kextsymboltool, installfile, newvers (replaces
  config/newvers.pl), plutil (-lint, -convert xml1|binary1, -extract raw); every output
  replaced by rename. Built by Tools/xnu-setup/build.sh; Tests/tools/xnu-setup (230
  checks). Not yet in the build-tools entry; Kernel/make.sh still seeds `false` for the
  first three."
- New: "compiler-rt-kext: libclang_rt.cc_kext.a (x86_64, arm64, arm64e) from the pinned
  llvm-project's compiler-rt/lib/builtins, cache entry `compiler-rt-kext-<key>`,
  reproducible; Tests/toolchain/compiler-rt-kext (69 checks)."
- New: "libfirehose_kernel: Apple libdispatch-1542.100.32 (VENDORS `apple-libdispatch`),
  header and archive built by Manifests/libfirehose_kernel/build.sh against xnu's exported
  headers, leaving no scratch files; Tests/toolchain/libfirehose-kernel (60 checks, both
  architectures). Not yet called by Kernel/make.sh."

ADR draft change: the xnu-setup ADR's "atomic output" now holds for all five tools.

### Integration recipe changes

The recipe above stands, with: the firehose `header` step needs no TMPDIR and leaves
nothing outside `<sdkroot>`; the `archive` step keeps exactly `firehose_buffer.o`,
`defined.txt` and `libfirehose_kernel.a` in `<obj>/libfirehose_kernel`. For arm64 the
kernel is arm64e: xnu's ARCH_FLAGS_ARM64 (`-arch arm64e`) overrides the `--target=arm64-...`
of the LD line (proven by the review's variant and by this test's `-r` and link through the
same driver), and the cc_kext archive must have its arm64e slice (it has).

### Still open

- The arm64 (VMAPPLE) link also force-loads the KDK's closed
  `KernelSupport/lib$(CURRENT_MACHINE_CONFIG).os.$(CONFIG).a` (MakeInc.def:1154-1156) and
  the SPTM/TXM libraries (MakeInc.def:1183): arm64 link lane.
- Boot/loader (or early kernel) must apply DYLD_CHAINED_PTR_ARM64E_KERNEL fixups for arm64e.
- Not verified: a real xnu link or boot; the tests inside the CI image; Tests/tools/run.sh
  and Tests/gates/planted.sh; builtin arithmetic; dsymutil on a real kernel.
