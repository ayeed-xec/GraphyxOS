<!-- SPDX-License-Identifier: BSD-2-Clause -->
<!-- Copyright (c) 2026 The GRAPHYX Authors -->

# W2d first link of xnu: working notes

Lane: first link (Kernel/make.sh, Manifests/xnu/patches/, Kernel/libcc_kext/include/,
Kernel/README.md, Tools/ci/xnu-compile-floor.txt). Every build went into a new
`.scratch/xnu-make/fl-*` directory, `source /home/user/toolchains/env.sh` first (it now
puts buildtools-5343a040... on PATH), JOBS=4 (no other lane was building; the loader
lane ran QEMU only). Nothing was committed, stashed or reset; the git index of the
repo was not touched (gates ran in a git copy, `.scratch/xnu-make/fl-gates-1/tree`).

Cost: a PostToolUse hook in this session repeatedly reported "COST CRITICAL: Session
cost is $67.63" (later $68.85) and asked that the user be told; I cannot tell the user
directly, so it is passed on here. I kept runs to what the steps needed.

## Runs (all `Kernel/make.sh <arch> .scratch/xnu-make/<run>`)

| run | arch | last line | what changed |
|---|---|---|---|
| fl-x86-01 | x86_64 | (script exit 1 before make: linker guard read a leading blank) | first wiring |
| fl-x86-02 | x86_64 | (script exit 1: guard matched "compatible with GNU nm" in llvm-nm --version) | guard fix |
| fl-x86-03 | x86_64 | `1062 units compiled, 0 failed, make exit 2` | first link: 187 undefined |
| fl-x86-04 | x86_64 | `1058 units compiled, 0 failed, make exit 2` (bootstrap.cpo failed; the old anchored count missed it in garbled output) | registration patch v1 (prng/random.h cannot be C++) |
| fl-x86-05 | x86_64 | (script exit 1 after make: grep -o under pipefail) | count fixes |
| fl-x86-06 | x86_64 | `xnu make x86_64: 1062 units compiled, 0 failed, make exit 2, log .../fl-x86-06/x86_64-graphyx/make.log` | 185 undefined |
| fl-arm64-01 | arm64 | `xnu make arm64: 1023 units compiled, 0 failed, make exit 2, log .../fl-arm64-01/arm64-graphyx/make.log` | first arm64 link attempt |
| fl-arm64-probe-01 | arm64 | probe link without the KDK archive, exit 1 | undefined census |
| fl-x86-07 | x86_64 | `xnu make x86_64: 1062 units compiled, 0 failed, make exit 2, log .scratch/xnu-make/fl-x86-07/x86_64-graphyx/make.log` (script exit 0) | final: --output-sync=target |
| fl-arm64-02 | arm64 | `xnu make arm64: 1023 units compiled, 0 failed, make exit 2, log .scratch/xnu-make/fl-arm64-02/arm64-graphyx/make.log` (script exit 0) | final |

(1062 x86_64 units = the 1057 of the compile lane + the four link-time units
lastkerneldataconst.o, lastkernelconstructor.o, nonlto.o, version.o + the new
bsd/kern/trustcache_runtime.o. The count excludes libfirehose_kernel's object.)

## Step 1a: -Wvla in our corecrypto declaration macros

- Change: `Kernel/libcc_kext/include/corecrypto/cc.h`: `cc_ctx_decl_vla` is now
  `_Pragma("clang diagnostic push") _Pragma("clang diagnostic ignored \"-Wvla\"")
  cc_ctx_decl(...) _Pragma("clang diagnostic pop")`. `ccmode.h`: the five
  runtime-sized declarations (`ccecb_ctx_decl`, `cccbc_ctx_decl`, `ccctr_ctx_decl`,
  `cccbc_iv_decl`, `ccctr_iv_decl`) use it; constant-size ones keep `cc_ctx_decl`.
  The demotion of `vla` in make.sh stays, for the pristine const-bound sites.
- Evidence: a probe unit (scratchpad `vla/t.c`) with `-Wvla -Werror`: the macros at
  block scope with runtime sizes and inside a struct compile; a plain VLA on the next
  line still errors (`exit 1`, `variable length array used [-Werror,-Wvla]`), so the
  scope closes.
- Numbers: with `--output-sync=target` (fl-x86-07) make.sh prints `demoted -Wvla
  raised 13 times`; the 13 sites are all pristine const-bound ones (kern_sig.c:2014,
  in_arp.c:1654/1792/2067, cuckoo_hashtable.c:197, mach_kernelrpc.c:282, btlog.c:1754,
  smr.c:2934, trap_telemetry.c:628/1151, vm_compressor_algorithms.c:49/54,
  vm_entry_lock.c:125); corecrypto_aes.c and gss_krb5_mech.c have 0. The expected
  "21 -> 14" came from counts over interleaved -j logs (the old w2d-ca-07-x86 log names
  alloc_util.h and _structs.h, i.e. garbled lines); the exact figure is 13. Not
  verified: a 21 measured under output sync before the change.

## Step 1b: firehose header from the pinned apple-libdispatch

- Removed `Manifests/xnu/patches/firehose-buffer-header/` and its series line (a copy
  is in the session scratchpad `removed/`). make.sh runs
  `Manifests/libfirehose_kernel/build.sh header build/vendor/apple-libdispatch
  <run>/<target>/kernel-sdk` before make and puts `-I<kernel-sdk>/usr/local/include/kernel`
  into CFLAGS_EXTRA. Evidence: fl-x86-07 and fl-arm64-02 compile every unit,
  OSKext.cpp (C++), os/log.c and subr_log.c included, so CFLAGS_EXTRA reaches C++ units.

## Step 2: Kernel/make.sh wiring

What it now does (Kernel/README.md says the same):
1. `Tools/toolchain/ld64.sh -j`, `compiler-rt-kext.sh -j` (cache hits: ld64-3841dfb6...,
   compiler-rt-kext-90e35c03...), `Manifests/libfirehose_kernel/fetch.sh`,
   `Tools/xnu-setup/build.sh <run>/<target>/xnu-setup/bin`; the three SETUP seeds are
   now setsegname, kextsymboltool, installfile from there (no `false`).
2. `BUILD_DIR=<run> forge build -t <target> libcc_kext` (log `<run>/libcc_kext.log`).
3. Guard (fails the script): every link input (ld64, cctools-libtool, cctools-strip,
   llvm-nm, llvm-lipo, dsymutil, both archives, the five setup programs) must resolve
   under the stage-1 LLVM, `build/toolchain/` or the run; ld64 must say `PROJECT:ld64-`;
   no tool may print `GNU Binutils` for `--version`; and `clang++ --target=<t>-macosx
   -nostdlib --ld-path=<ld64> -Wl,-Z -###` must name that ld64 as the linker. Seen
   working: fl-x86-01 stopped on it (my own whitespace bug), fl-x86-02 stopped on it
   (llvm-nm says "compatible with GNU nm"; the check now matches "GNU Binutils", which
   /usr/bin/nm prints and llvm-nm does not, both checked).
4. make variables added: `BUILD_LTO=0`, `OTHER_CXXFLAGS="-mllvm
   -disable-atexit-based-global-dtor-lowering"`, `LD="clang++ --target=<t>-macosx
   -nostdlib --ld-path=<ld64> -Wl,-Z"`, `LIBTOOL=<cctools-libtool>`,
   `STRIP=<cctools-strip>`, `NM/LIPO/DSYMUTIL=<stage-1 llvm-nm/llvm-lipo/dsymutil>`,
   `NEWVERS/PLUTIL=<xnu-setup>`, `LD_KERNEL_LIBS="<libcc_kext.a> <libclang_rt.cc_kext.a>"`,
   `LDFLAGS_KERNEL_SDK=-L<kernel-sdk>/usr/local/lib/kernel`; `HOST_CC` gains
   `-fuse-ld=lld`. CTF: nothing (DO_CTFMERGE is 0 because `forge sdk -find ctfmerge` is empty).
5. Two make passes (`exporthdrs`, then `build.sh archive`, then the goal), one log,
   `--output-sync=target` on both.
6. Counting: units exclude `obj/libfirehose_kernel`; failures are counted wherever
   make's `*** [...o|cpo] Error` lands on a line (fl-x86-04 showed the anchored count
   reporting `0 failed` while bootstrap.cpo had failed).
7. New outputs: `<run>/<target>/link-facts.txt` (arch, headers-pass, kernel path or
   `kernel none`, and when linked: size, filetype, unixthread, uuid, `segment <name>
   <vmaddr>` lines, undefined count) and `undefined.txt`; make.sh prints `link facts:
   <path>` before the unchanged last line, so gates.sh's `read -r _ _ _ units` still works.

The `__cxa_atexit` fix: fl-x86-03 had `___cxa_atexit` undefined from
`l_register_call_dtors in bootstrap.cpo` (`LIBKERN_ALWAYS_DESTROY static KLDBootstrap`).
clang's driver gives a kext/kernel link `-mllvm -disable-atexit-based-global-dtor-lowering`
(seen with -###), which only matters under LTO; without LTO the backend runs at compile
time. A probe (`struct A{~A();}; A a;`, `-fapple-kext -mkernel`): without the flag
`___cxa_atexit ___dso_handle` undefined; with `-fno-register-global-dtors-with-atexit`
the same; with the -mllvm flag only the destructor, and a `__mod_term_func` section.
fl-x86-06 and later: no `___cxa_atexit`.

## Step 3: x86_64 link

The link runs under Apple ld64 (the make.log shows `LD kernel.unstripped.noctf` and
ld64's `Undefined symbols for architecture x86_64`). No kernel Mach-O exists:
`link-facts.txt` says `kernel none`. Remaining undefined after fl-x86-07: 185.

| group | count | owner / fix |
|---|---|---|
| DriverKit (iig) methods | 182 | Tools/iig (ADR-61), see below |
| `___llvm_profile_get_size_for_buffer_internal`, `___llvm_profile_write_buffer_internal` | 2 | referenced by OSKext.cpp's OSKextGrabPgoDataLocked; Apple's cc_kext carries compiler-rt profile sources beside the builtins (link-path.md 4.2 cites CompilerRTDarwinUtils.cmake:470-503; not re-read by me); our compiler-rt-kext entry fetches lib/builtins only. Fix belongs to Tools/toolchain/compiler-rt-kext. |
| `_cckeckext_kprng_funcs` | 1 | libcc_kext: the kernel PRNG provider (contract below) |

Gone since fl-x86-03: `_TCTypeConfig`, `_trustCacheInitializeRuntime` (trust cache
runtime), `___cxa_atexit` (dtor lowering). No corecrypto symbol is undefined on
x86_64 except the new PRNG contract: libcc_kext.a (x86_64) supplies every symbol the
pruned osfmk/corecrypto units used to, and ld64 reported no duplicate symbol (so the
feared collision with bsd/nfs/gss/ccrypto.c did not happen). ld64 warns 34 times
`object file (...libcc_kext.a(...)) was built for newer macOS version (27.2) than being
linked (26.0)`: forge compiles libcc_kext for `x86_64-graphyx-macosx27.2`; harmless for the
link, a target-version mismatch for the forge/libcc_kext owner.

The iig group (182, by class: IOService 44, IODispatchQueue 16, IOUserClient 13,
IOEventLink 13, IOExtensiblePaniclog 11, IODataQueueDispatchSource 9, IOWorkGroup 7,
IOUserServer 7, IOServiceNotificationDispatchSource 7, IOMemoryMap 7,
IOInterruptDispatchSource 7, IODispatchSource 7, IODMACommand 7,
IOServiceStateNotificationDispatchSource 6, IOMemoryDescriptor 6, OSObject 5, OSAction 5,
IOBufferMemoryDescriptor 5), by cause:
- 33 `C::init_Impl()` / `C::free_Impl()`: the .iig overrides of OSObject's LOCALONLY
  `init()`/`free()` do not repeat the annotation, so Tools/iig treats them as messages
  and emits `init_Invoke` calling `init_Impl`; the kernel defines `C::init()`/`C::free()`
  under their own names (e.g. IOUserServer.cpp:8022/8033 IOEventLink::init/free).
  Fix: an override inherits LOCALONLY/LOCAL/INVOKEREPLY from the method it overrides
  (libclang's overridden cursors, which parse.cc already reads for `override=`).
- 11 other `_Impl` the generated `_Invoke` bodies call but the kernel never defines
  (IODispatchSource::Cancel_Impl, CheckForWork_Impl(IORPC,bool),
  SetEnableWithCompletion_Impl; IODataQueueDispatchSource::DataAvailable_Impl,
  DataServiced_Impl; IOServiceNotificationDispatchSource::ServiceNotificationReady_Impl;
  IOServiceStateNotificationDispatchSource::StateNotificationReady_Impl;
  IOUserClient::AsyncCompletion_Impl, CopyClientMemoryForType_Impl;
  OSObject::SetDispatchQueue_Impl, CopyDispatchQueue_Impl): methods implemented in the
  dext (or by the kernel under another signature).
- 9 `C::MetaClass::Dispatch(IORPC)`.
- 129 public methods: emitImpl() skips every class the kernel owns ("the kernel's own
  .cpp defines a public method of a class it owns"), which is not so: e.g.
  IOService::AdjustBusy(int), RegisterService(), SetProperties(...) are declared virtual
  in the class body and defined nowhere, so the vtables reference them. 79 of them have a
  kernel `_Impl`; 50 have none (dext-side LOCALONLY methods such as
  IOEventLink::Signal/Wait, IOMemoryMap::GetAddress, IOWorkGroup::Join,
  IODispatchQueue::DispatchAsync, OSAction::Wait).
- Design question for the iig owner (not decided here): the kernel-side public method is
  in Apple's design the RPC client that marshals the message and calls
  `OSMetaClassBase::Invoke` (IOUserServer.cpp:2437), which dispatches locally for a
  kernel object and sends to the dext for a user-backed one; Docs/spec/iig.md item 15
  instead forwards to `_Impl` ("kernel-to-dext marshalling is a later stage"). And what
  the kernel half declares for dext-only LOCALONLY virtuals.
- Not changed by this lane: Tools/iig is not in its ownership list; the full demangled
  list is in the appendix.

Not verified (no kernel image): MH_EXECUTE, LC_UNIXTHREAD, __HIB at 0xffffff8000100000,
__TEXT at 0xffffff8000200000, `llvm-nm -u` empty, size, UUID; goal `all` past the link
(symbol sets, System.kext, strip, dSYM). make -k did build `symbolsets.plist`,
`all-kpi.exp`, `all-alias.exp`, `version.o` and the filelists through our setup
programs (the link line consumed them), but `config_all` was not reached.

## corecrypto registration (link-path.md item 8)

- Site: `Manifests/xnu/patches/corecrypto-linked-registration`, in
  `KLDBootstrap::loadKernelExternalComponents()` (libsa/bootstrap.cpp), first thing after
  its log line: `register_crypto_functions(cckeckext_crypto_functions())` (panic if it
  returns non-zero, i.e. already registered), then
  `register_and_init_prng(ctx, cckeckext_kprng_funcs(&ctx))`. That function is where
  Apple's corecrypto kext (com.apple.kec.corecrypto, a kernel external component) is
  started, during IOKit bootstrap (InitIOKit -> record_startup_extensions_function ->
  readStartupExtensions), on the boot CPU, before personalities reach the IOCatalogue
  and before CPU drivers register application processors (random_cpu_init panics if the
  PRNG is not installed). prng/random.h is not includable from C++ (it includes
  kern/simple_lock.h inside its __BEGIN_DECLS: fl-x86-04, `templates must have C++
  linkage`), so the patch repeats the one prototype.
- Contract added to `Kernel/libcc_kext/include/corecrypto/cckext.h`:
  `const struct cckprng_funcs *cckeckext_kprng_funcs(struct cckprng_ctx **ctx);` The
  library provides no kernel PRNG today (no cckprng implementation under src/; grep of
  `cckprng` finds only the header), so the link reports it undefined. I did not write
  crypto. Precisely missing from libcc_kext for the kernel: `_cckeckext_kprng_funcs`
  (x86_64); on arm64 the whole archive is ignored (see step 4).
- Verified: the patched bootstrap.cpp compiles with its compile_commands entry plus the
  dtor flag (exit 0) and references `_register_crypto_functions`,
  `_cckeckext_crypto_functions`, `_cckeckext_kprng_funcs`, `_register_and_init_prng`;
  fl-x86-07 compiles it. Not verified: run time (no image).

## TrustCache runtime

- `Manifests/xnu/patches/trustcache-runtime`: adds `bsd/kern/trustcache_runtime.c`
  (ours, BSD-2-Clause) and its `bsd/conf/files` line. `trustCacheInitializeRuntime()`
  starts both runtime halves empty and records allowSecondStaticTC/allowEngineeringTC
  (what load_static_trust_cache reads back); `TCTypeConfig[]` requires a distinct
  entitlement value for each type user space may load (LTRS "ltrs", DTRS "dtrs",
  Cryptex1BootOS "cryptex1.boot.os", Cryptex1BootApp "cryptex1.boot.app"; GRAPHYX's
  names, not Apple's) and NULL for Invalid/Static/Engineering/Legacy, which the kernel
  refuses before reading the table.
- Why minimal: on a kernel without a code signing monitor (x86_64) loading and querying
  go through `amfi->TrustCache.load/query/checkRuntimeForUUID`, not this library; the
  link needs only the two names. Placed as an xnu patch (Manifests/<component> holds our
  source beside an upstream component, DESIGN 3.2) rather than a new Kernel/TrustCache
  component, because the header already lives in the trustcache-api patch.
- Test: `Tests/host/trustcache-api` now applies both patches (copying
  Kernel/xnu/bsd/conf/files into its scratch tree), checks the files line, compiles
  check.c with the real runtime (its fake provider removed, -Wmissing-prototypes added),
  7 new/changed checks: `BUILD_DIR=.scratch/xnu-make/fl-tc-2 bash
  Tests/host/trustcache-api/run.sh` exit 0, `trustcache api: 25 passed, 0 failed`
  (test.toml expect updated from 18 to 25; the committed file said 18 though the
  working tree's check.c already had 22 checks).
- GAP (new): trust caches can be neither loaded nor queried: no AMFI provider. Worse
  for boot: `trust_cache_runtime_init()` (osfmk/kern/startup.c:867, after PE_init_iokit)
  panics "image4 interface not available"/"amfi interface not available" unless an
  Image4 and an AMFI interface have registered (`img4if`, `amfi`).

## Step 4: arm64

- fl-arm64-02 (final): `xnu make arm64: 1023 units compiled, 0 failed, make exit 2, log .scratch/xnu-make/fl-arm64-02/arm64-graphyx/make.log` (script exit 0). First blocker, exactly:
  `ld: file not found: /System/Library/KernelSupport/libVMAPPLE.os.RELEASE.a`
  (MakeInc.def:1155 `-Wl,-force_load,$(KDKROOT)/System/Library/KernelSupport/lib$(CURRENT_MACHINE_CONFIG).os.$(CURRENT_KERNEL_CONFIG).a`).
  With BUILD_LTO=0 there is no LTO pre-link; the first link is the kernel link.
- Probe (no archive faked): the recorded `.LDFLAGS` of fl-arm64-01 without that one
  `-force_load`, the same inputs and libraries, output in
  `.scratch/xnu-make/fl-arm64-probe-01`: exit 1, 644 undefined symbols; 185 are the
  x86_64 names (the same mangled names), 459 are arm64-only:
  - 291 the board library must supply (list in the appendix): 137 `pmap_*` (the PPL pmap,
    osfmk/arm/pmap, `nos_arm_pmap`), 29 DART/UAT/SART descriptors
    (`t8020dart_get_desc`, `t8110dart_*`, `sptm_gen3dart_*`, `uat_get_desc`,
    `sart_get_desc`, ...), 6 `rorgn_*`, and the `nos_arm_asm` set: `_start`,
    `start_cpu`, `LowResetVectorBase`, `ResetHandlerData`, `machine_*` context switch,
    `Switch_context`, cache maintenance (`CleanPoC_Dcache`, `InvalidatePoU_Icache`, ...),
    copyio (`_bcopyin`, `_copyin_atomic32`, ...), `arm_debug_set*`, `ml_*` PAC helpers.
  - 19 `IOUnifiedAddressTranslator` (gMetaClass, superClass, vtable, 16 methods) and 3
    `OSAction_IOUserClient_KernelCompletion`: classes from closed code.
  - 133 iig methods with arm64's signatures (`..., OSDispatchMethod supermethod`).
  - 13 corecrypto (`cc_clear cc_cmp_safe ccdrbg_factory_nisthmac ccdrbg_generate
    ccdrbg_init cchmac cchmac_final cchmac_init cchmac_update cckeckext_crypto_functions
    ccsha256_di ccsha256_ltc_di ccsha512_ltc_di`): ld64 says `ignoring file
    .../libcc_kext.a, building for macOS-arm64e but attempting to link with file built
    for macOS-arm64`. forge builds libcc_kext for arm64; the kernel is arm64e. Contract for
    the owner / forge: an arm64e slice (and `cckeckext_kprng_funcs`).
- Not done: the VIRTBOARD board (ADR-11), a patchseries for the -force_load, arm64 (non-e).

## Step 5: floor and README

- `Tools/ci/xnu-compile-floor.txt`: x86_64 900 -> 1062, arm64 55 -> 1023
  (fl-x86-07, fl-arm64-02).
- Kernel/README.md: the runner's steps and the state rewritten (the `false` seeds
  sentence was no longer true).

## Step 6: gates and tests

Gates ran in a git copy of the working tree, `.scratch/xnu-make/fl-gates-1/tree`
(31294 files, Kernel/xnu included, env.sh not sourced for the format gate). Since that
copy only `Tools/ci/xnu-compile-floor.txt` changed (two numbers; its SPDX header is
unchanged); every other file of this lane is byte-identical to the copy (checked with cmp).

| gate | exit | summary |
|---|---|---|
| check-host-tools.sh (after rewording a message in trustcache-api/run.sh that used a denied word) | 0 | `host tool gate OK: 338 files scanned, no GPL program is invoked by the build` |
| check-spdx.sh | 0 | OK |
| check-layout.sh | 0 | OK |
| check-xnu-pristine.sh | 0 | clean, matches the VENDORS tree d789f639... |
| check-corecrypto-contract.sh | 0 | `0 of 99 units diverge` |
| check-vendored-licenses.sh | 0 | OK |
| check-format.sh (/usr/bin/clang-format 18.1.3) | 0 | `format gate: OK` |
| shellcheck Kernel/make.sh Tests/host/trustcache-api/run.sh | 0 | no output |

Tests (`source /home/user/toolchains/env.sh`; each `BUILD_DIR` a new directory):

| test | BUILD_DIR | exit | summary |
|---|---|---|---|
| Tests/host/trustcache-api | .scratch/xnu-make/fl-tc-2 | 0 | `trustcache api: 25 passed, 0 failed` |
| Tests/toolchain/byacc-grammars | .scratch/xnu-make/fl-tests-1/byacc-grammars | 0 | `byacc-grammars: 2 parsers regenerated` |
| Tests/toolchain/byacc-realloc | .../fl-tests-1/byacc-realloc | 0 | `byacc-realloc: patched parser builds and runs, unpatched refused` |
| Tests/toolchain/compiler-rt-kext | .../fl-tests-1/compiler-rt-kext | 0 | `compiler-rt-kext: 69 checks passed, 0 failed` |
| Tests/toolchain/ld64-kernel-link | .../fl-tests-1/ld64-kernel-link | 0 | `ld64-kernel-link: 65 checks passed, 0 failed` |
| Tests/toolchain/stage1-entry | .../fl-tests-1/stage1-entry | 0 | `stage1-entry: 5 cases refused or accepted as specified` |
| Tests/toolchain/libfirehose-kernel (JOBS=4, runs make.sh's exporthdrs path) | .../fl-tests-1/libfirehose-kernel | 0 | `libfirehose-kernel: 60 checks passed, 0 failed` |
| Tests/tools/xnu-setup | .../fl-tests-1/xnu-setup | 0 | `xnu-setup: 230 checks passed, 0 failed` |

Not run: Tests/toolchain/config and xcrun (not touched by this lane), Tests/iig golden
(iig output unchanged: Tools/iig not edited), the full `Tools/ci/gates.sh` (its xnu step
would run make.sh for both arches again; its parse of the last line was checked by reading:
`read -r _ _ _ units _` on the unchanged line format).

## Proposed Docs/STATUS.md text (not applied)

GAP-15 (replace its state paragraph):
"GAP-15, xnu links: partial. Kernel/make.sh drives xnu's own Makefiles to the kernel
link with Apple ld64 957.1 (`--ld-path`, never the host linker; a guard refuses any link
tool outside the toolchain caches or from GNU binutils), our setup programs
(Tools/xnu-setup), compiler-rt kext builtins, libfirehose_kernel from
apple-libdispatch-1542.100.32 and libcc_kext, BUILD_LTO=0. Every unit compiles (x86_64
1062, arm64 1023). x86_64: the link runs and fails on 185 undefined symbols: 182
kernel-side DriverKit methods Tools/iig does not generate, 2 compiler-rt profile
functions (`__llvm_profile_get_size_for_buffer_internal`,
`__llvm_profile_write_buffer_internal`) missing from libclang_rt.cc_kext.a, and the
kernel PRNG `cckeckext_kprng_funcs` libcc_kext does not provide yet. arm64: the link
stops on Apple's closed board archive `libVMAPPLE.os.RELEASE.a` (never used); without it
291 board symbols, 22 symbols of closed IOKit classes, 133 iig methods and 13 corecrypto
symbols (libcc_kext built arm64, kernel arm64e) are undefined. No kernel image yet."

New GAPs:
- "GAP-iig-kernel: Tools/iig does not generate the kernel half DriverKit classes need
  to link: init/free overrides treated as messages (33 `_Impl`), public methods of
  kernel-owned classes not defined (129), dext-side `_Impl` called from generated
  `_Invoke` (11), `MetaClass::Dispatch` (9)."
- "GAP-kprng: libcc_kext provides no kernel PRNG (`cckeckext_kprng_funcs`, the
  `struct cckprng_funcs` of <corecrypto/cckprng.h>); xnu registers it from
  KLDBootstrap::loadKernelExternalComponents (patch corecrypto-linked-registration)."
- "GAP-cc-kext-profile: libclang_rt.cc_kext.a lacks the compiler-rt profile sources
  OSKext.cpp's PGO path calls."
- "GAP-libcc-arm64e: forge builds libcc_kext for arm64; the arm64 kernel is arm64e and ld64
  ignores the archive."
- "GAP-trustcache: no trust cache load/query provider (AMFI interface); xnu's
  trust_cache_runtime_init() panics at boot without Image4 and AMFI interfaces. The
  runtime setup and the per-type load policy are ours (patch trustcache-runtime)."

## ADR drafts (unnumbered, not applied)

**The kernel is compiled and linked without LTO, and C++ static destructors are lowered
without atexit at compile time.**
Decision: Kernel/make.sh passes BUILD_LTO=0 and OTHER_CXXFLAGS=-mllvm
-disable-atexit-based-global-dtor-lowering. Alternatives rejected: LTO with libLTO
(needs a new LLVM cache key and ld64 LTO_SUPPORT; see the link-tools ADR draft);
-fno-register-global-dtors-with-atexit (does not stop the lowering; probed); providing
__cxa_atexit in the kernel (the kernel has no exit and Apple's link never needs it).
Reason: ld64 without libLTO drops bitcode; without LTO the backend runs per unit, so the
flag clang's driver gives the kext link has to be given to the compile instead.

**The kernel linker is selected by absolute path and guarded.**
Decision: LD is `clang++ --target=<t>-macosx -nostdlib --ld-path=<ld64 cache>/ld64
-Wl,-Z`; make.sh refuses to run when a link tool resolves outside the stage-1 LLVM,
build/toolchain or the run, when any prints "GNU Binutils", or when clang++ -### would
exec another linker. Alternatives rejected: ld64 on PATH under the denied name (falls
through to /usr/bin/ld when missing); -fuse-ld=<path> (deprecated form); ld64.lld
(cannot do -kernel). Reason: ADR-17; the failure has to be loud and before make.

**Linked-in corecrypto registers where its kext would have started.**
Decision: an xnu patch calls register_crypto_functions() and register_and_init_prng() at
the top of KLDBootstrap::loadKernelExternalComponents(), with the table and PRNG
libcc_kext exports through <corecrypto/cckext.h>. Alternatives rejected: a constructor
in libcc_kext (runs before kalloc/locks are guaranteed, and would make the library call
xnu functions); a STARTUP() hook (a new ordering Apple's kernel never had); loading
libcc_kext as a kext (no kext loader path at first boot). Reason: the same point in boot
as Apple's com.apple.kec.corecrypto, on the boot CPU, before CPU drivers and
personalities; the library stays free of xnu symbols.

**The trust cache runtime setup and load policy are ours; loading waits for AMFI.**
Decision: patch trustcache-runtime defines trustCacheInitializeRuntime() and
TCTypeConfig[] (a distinct entitlement value per user-loadable type, NULL for the rest).
Alternatives rejected: a full TrustCache library now (the kernel calls load/query
through AMFI on x86_64, so it would have no caller); NULL entitlement values (would let
any process ask to load); a stub returning success. Reason: the link needs the two names
and nothing else; the policy is the part with security meaning.

**Pointer authentication of null values is dropped under the stage-1 clang** (from
compile-arm64.md fix 2; text restated, decision already applied by the compile lane).
Decision: libkern/os/base.h passes "authenticates-null-values" only to Apple's clang
(patch ptrauth-qualifier-without-options). Alternatives rejected: a clang patch in the
stage-1 toolchain (new LLVM key, carried forever); moving the LLVM pin (no published
clang parses it). Reason: seven fields lose the "zeroed memory is not a valid null"
hardening; behaviour is otherwise unchanged.

## Appendix A: x86_64 undefined symbols (fl-x86-07, demangled, 185)

```
IOBufferMemoryDescriptor::GetAddressRange(IOAddressSegment*)
IOBufferMemoryDescriptor::MetaClass::Dispatch(IORPC)
IOBufferMemoryDescriptor::SetLength(unsigned long long)
IOBufferMemoryDescriptor::free_Impl()
IOBufferMemoryDescriptor::init_Impl()
IODMACommand::CompleteDMA(unsigned long long)
IODMACommand::GetPreparation(unsigned long long*, unsigned long long*, IOMemoryDescriptor**)
IODMACommand::MetaClass::Dispatch(IORPC)
IODMACommand::PerformOperation(unsigned long long, unsigned long long, unsigned long long, unsigned long long, IOMemoryDescriptor*)
IODMACommand::PrepareForDMA(unsigned long long, IOMemoryDescriptor*, unsigned long long, unsigned long long, unsigned long long*, unsigned int*, IOAddressSegment*)
IODMACommand::free_Impl()
IODMACommand::init_Impl()
IODataQueueDispatchSource::Cancel(void () block_pointer)
IODataQueueDispatchSource::CheckForWork(IORPC, bool)
IODataQueueDispatchSource::DataAvailable(OSAction*)
IODataQueueDispatchSource::DataAvailable_Impl(OSAction*)
IODataQueueDispatchSource::DataServiced(OSAction*)
IODataQueueDispatchSource::DataServiced_Impl(OSAction*)
IODataQueueDispatchSource::SetEnableWithCompletion(bool, void () block_pointer)
IODataQueueDispatchSource::free_Impl()
IODataQueueDispatchSource::init_Impl()
IODispatchQueue::Cancel(void () block_pointer)
IODispatchQueue::DispatchAsync(void () block_pointer)
IODispatchQueue::DispatchAsync_f(void*, void (*)(void*))
IODispatchQueue::DispatchConcurrent(void () block_pointer)
IODispatchQueue::DispatchConcurrent_f(void*, void (*)(void*))
IODispatchQueue::DispatchSync(void () block_pointer)
IODispatchQueue::DispatchSync_f(void*, void (*)(void*))
IODispatchQueue::GetName()
IODispatchQueue::RunAction(int () block_pointer)
IODispatchQueue::Sleep(void*, unsigned long long)
IODispatchQueue::SleepWithDeadline(void*, unsigned long long, unsigned long long)
IODispatchQueue::SleepWithTimeout(void*, unsigned long long)
IODispatchQueue::Wakeup(void*)
IODispatchQueue::WakeupWithOptions(void*, unsigned long long)
IODispatchQueue::free_Impl()
IODispatchQueue::init_Impl()
IODispatchSource::Cancel_Impl(void () block_pointer)
IODispatchSource::CheckForWork(IORPC, bool)
IODispatchSource::CheckForWork_Impl(IORPC, bool)
IODispatchSource::SetEnable(bool)
IODispatchSource::SetEnableWithCompletion_Impl(bool, void () block_pointer)
IODispatchSource::free_Impl()
IODispatchSource::init_Impl()
IOEventLink::Activate()
IOEventLink::Associate(unsigned long long)
IOEventLink::Cancel()
IOEventLink::Disassociate()
IOEventLink::Invalidate()
IOEventLink::SetEventlinkPort(ipc_port*)
IOEventLink::Signal()
IOEventLink::SignalAndWait(unsigned long long*)
IOEventLink::SignalAndWaitUntil(unsigned long long, unsigned long long, unsigned long long*)
IOEventLink::Wait(unsigned long long*)
IOEventLink::WaitUntil(unsigned long long, unsigned long long, unsigned long long*)
IOEventLink::free_Impl()
IOEventLink::init_Impl()
IOExtensiblePaniclog::AppendData(OSData*)
IOExtensiblePaniclog::ClaimBuffer(unsigned long long*, unsigned long long*)
IOExtensiblePaniclog::CopyMemoryDescriptor(IOBufferMemoryDescriptor**)
IOExtensiblePaniclog::InsertData(OSData*)
IOExtensiblePaniclog::MetaClass::Dispatch(IORPC)
IOExtensiblePaniclog::SetActive()
IOExtensiblePaniclog::SetInactive()
IOExtensiblePaniclog::SetUsedLen(unsigned int)
IOExtensiblePaniclog::YieldBuffer(unsigned int)
IOExtensiblePaniclog::free_Impl()
IOExtensiblePaniclog::init_Impl()
IOInterruptDispatchSource::Cancel(void () block_pointer)
IOInterruptDispatchSource::CheckForWork(IORPC, bool)
IOInterruptDispatchSource::InterruptOccurred(IORPC, OSAction*, unsigned long long, unsigned long long)
IOInterruptDispatchSource::SetEnableWithCompletion(bool, void () block_pointer)
IOInterruptDispatchSource::SetHandler(OSAction*)
IOInterruptDispatchSource::free_Impl()
IOInterruptDispatchSource::init_Impl()
IOMemoryDescriptor::CreateMapping(unsigned long long, unsigned long long, unsigned long long, unsigned long long, unsigned long long, IOMemoryMap**)
IOMemoryDescriptor::Map(unsigned long long, unsigned long long, unsigned long long, unsigned long long, unsigned long long*, unsigned long long*)
IOMemoryDescriptor::MetaClass::Dispatch(IORPC)
IOMemoryDescriptor::_CopyState(_IOMDPrivateState*)
IOMemoryDescriptor::free_Impl()
IOMemoryDescriptor::init_Impl()
IOMemoryMap::GetAddress()
IOMemoryMap::GetLength()
IOMemoryMap::GetOffset()
IOMemoryMap::MetaClass::Dispatch(IORPC)
IOMemoryMap::_CopyState(_IOMemoryMapPrivateState*)
IOMemoryMap::free_Impl()
IOMemoryMap::init_Impl()
IOService::AdjustBusy(int)
IOService::ChangePowerState(unsigned int)
IOService::ClientCrashed(IOService*, unsigned long long)
IOService::ConfigureReport(OSData*, unsigned int, unsigned int*)
IOService::CopyDispatchQueue(char const*, IODispatchQueue**)
IOService::CopyName(OSString**)
IOService::CopyProperties(OSDictionary**)
IOService::CopyProviderProperties(OSArray*, OSArray**)
IOService::CopySystemStateNotificationService(IOService**)
IOService::CoreAnalyticsSendEvent(unsigned long long, OSString*, OSDictionary*)
IOService::Create(IOService*, char const*, IOService**)
IOService::CreateDefaultDispatchQueue(IODispatchQueue**)
IOService::CreatePMAssertion(unsigned int, unsigned long long*, bool)
IOService::GetBusyState(unsigned int*)
IOService::GetRegistryEntryID(unsigned long long*)
IOService::JoinPMTree()
IOService::MetaClass::Dispatch(IORPC)
IOService::NewUserClient(unsigned int, IOUserClient**)
IOService::RegisterService()
IOService::ReleasePMAssertion(unsigned long long)
IOService::RemoveProperty(OSString*)
IOService::RequireMaxBusStall(unsigned long long)
IOService::SearchProperty(char const*, char const*, unsigned long long, OSObject**)
IOService::SendIOMessageServicePropertyChange()
IOService::SetDispatchQueue(char const*, IODispatchQueue*)
IOService::SetLegend(OSArray*, bool)
IOService::SetName(char const*)
IOService::SetPowerOverride(bool)
IOService::SetPowerState(unsigned int)
IOService::SetProperties(OSDictionary*)
IOService::Start(IOService*)
IOService::StateNotificationItemCopy(OSString*, OSDictionary**)
IOService::StateNotificationItemCreate(OSString*, OSDictionary*)
IOService::StateNotificationItemSet(OSString*, OSDictionary*)
IOService::Stop(IOService*)
IOService::Stop_async(IOService*)
IOService::StringFromReturn(int, OSString**)
IOService::Terminate(unsigned long long)
IOService::UpdateReport(OSData*, unsigned int, unsigned int*, unsigned long long, unsigned long long, IOMemoryDescriptor*)
IOService::UserSetProperties(OSObject*)
IOService::_ClaimSystemWakeEvent(IOService*, unsigned long long, char const*, OSObject*)
IOService::_NewUserClient(unsigned int, OSDictionary*, IOUserClient**)
IOService::free_Impl()
IOService::init_Impl()
IOServiceNotificationDispatchSource::Cancel(void () block_pointer)
IOServiceNotificationDispatchSource::CheckForWork(IORPC, bool)
IOServiceNotificationDispatchSource::ServiceNotificationReady(OSAction*)
IOServiceNotificationDispatchSource::ServiceNotificationReady_Impl(OSAction*)
IOServiceNotificationDispatchSource::SetEnableWithCompletion(bool, void () block_pointer)
IOServiceNotificationDispatchSource::free_Impl()
IOServiceNotificationDispatchSource::init_Impl()
IOServiceStateNotificationDispatchSource::Cancel(void () block_pointer)
IOServiceStateNotificationDispatchSource::SetEnableWithCompletion(bool, void () block_pointer)
IOServiceStateNotificationDispatchSource::StateNotificationReady(OSAction*)
IOServiceStateNotificationDispatchSource::StateNotificationReady_Impl(OSAction*)
IOServiceStateNotificationDispatchSource::free_Impl()
IOServiceStateNotificationDispatchSource::init_Impl()
IOUserClient::AsyncCompletion(OSAction*, int, unsigned long long const*, unsigned int)
IOUserClient::AsyncCompletion_Impl(OSAction*, int, unsigned long long const*, unsigned int)
IOUserClient::CopyClientEntitlements(OSDictionary**)
IOUserClient::CopyClientMemoryForType(unsigned long long, unsigned long long*, IOMemoryDescriptor**)
IOUserClient::CopyClientMemoryForType_Impl(unsigned long long, unsigned long long*, IOMemoryDescriptor**)
IOUserClient::CreateActionKernelCompletion(unsigned long, OSAction**)
IOUserClient::CreateMemoryDescriptorFromClient(unsigned long long, unsigned int, IOAddressSegment const*, IOMemoryDescriptor**)
IOUserClient::ExternalMethod(unsigned long long, IOUserClientMethodArguments*, IOUserClientMethodDispatch const*, OSObject*, void*)
IOUserClient::KernelCompletion(OSAction*, int, unsigned long long const*, unsigned int)
IOUserClient::MetaClass::Dispatch(IORPC)
IOUserClient::_ExternalMethod(unsigned long long, unsigned long long const*, unsigned int, OSData*, IOMemoryDescriptor*, unsigned long long*, unsigned int*, unsigned long long, OSData**, IOMemoryDescriptor*, OSAction*)
IOUserClient::free_Impl()
IOUserClient::init_Impl()
IOUserServer::Exit(char const*)
IOUserServer::LoadModule(char const*)
IOUserServer::MetaClass::Dispatch(IORPC)
IOUserServer::Panic(char const*)
IOUserServer::RegisterService()
IOUserServer::free_Impl()
IOUserServer::init_Impl()
IOWorkGroup::GetTokenSize()
IOWorkGroup::Invalidate()
IOWorkGroup::Join(void*)
IOWorkGroup::Leave(void*)
IOWorkGroup::SetWorkGroupPort(ipc_port*)
IOWorkGroup::free_Impl()
IOWorkGroup::init_Impl()
OSAction::Cancel(void () block_pointer)
OSAction::EndWait(OSActionWaitToken*)
OSAction::Wait(OSActionWaitToken*, unsigned long long, unsigned long long)
OSAction::WillWait(OSActionWaitToken**)
OSAction::free_Impl()
OSObject::CopyDispatchQueue(char const*, IODispatchQueue**)
OSObject::CopyDispatchQueue_Impl(char const*, IODispatchQueue**)
OSObject::MetaClass::Dispatch(IORPC)
OSObject::SetDispatchQueue(char const*, IODispatchQueue*)
OSObject::SetDispatchQueue_Impl(char const*, IODispatchQueue*)
__llvm_profile_get_size_for_buffer_internal
__llvm_profile_write_buffer_internal
cckeckext_kprng_funcs
```

## Appendix B: arm64 symbols a board library must supply (probe, 291)

```
CleanPoC_Dcache CleanPoC_DcacheRegion_Force CleanPoU_Dcache CleanPoU_DcacheRegion 
FlushPoC_DcacheRegion FlushPoU_Dcache Idle_context Idle_load_context InvalidatePoU_Icache 
InvalidatePoU_IcacheRegion LowResetVectorBase ResetHandlerData Shutdown_context Switch_context 
_bcopyin _bcopyinstr _bcopyout _copyin_atomic32 _copyin_atomic32_wait_if_equals _copyin_atomic64 
_copyout_atomic32 _copyout_atomic64 _start ads_zone allow_data_exec allow_stack_exec 
arm64_prepare_for_sleep arm64_replace_bootstack arm64_thread_exception_return 
arm_context_switch_requires_sync arm_debug_set arm_debug_set32 arm_debug_set64 arm_fast_fault 
arm_user_jop_disabled bootstrap_instructions call_continuation compute_pmap_gc_throttle 
configure_late_apple_regs configure_misc_apple_boot_args configure_misc_apple_regs 
configure_timer_apple_regs consider_machine_adjust consider_machine_collect copy_debug_state32 
copy_debug_state64 copy_legacy_debug_state copyinframe copyio_recover_table 
copyio_recover_table_end coredumpok cpu_tte cpu_ttep debug_legacy_state_is_valid 
debug_state_is_valid32 debug_state_is_valid64 dtrace_copyio_postflight dtrace_copyio_preflight 
dtrace_nofault_copy16 dtrace_nofault_copy32 dtrace_nofault_copy64 dtrace_nofault_copy8 fill32_dczva 
fill32_nt fillPage flush_dcache64 flush_mmu_tlb_region hw_lck_ticket_reserve_orig_allow_invalid 
invalid_tte invalid_ttep invalidate_icache invalidate_icache64 io_attr_table kernel_pmap kvtophys 
machine_csv machine_load_context machine_set_current_thread machine_stack_attach 
machine_stack_detach machine_stack_handoff machine_switch_context machine_tecs 
machine_thread_create machine_thread_destroy machine_thread_get_sme_state machine_thread_init 
machine_thread_matrix_state_dup machine_thread_on_core machine_thread_on_core_allow_invalid 
machine_thread_process_signature machine_thread_set_tsd_base machine_thread_sme_state_alloc 
machine_thread_template_init mapping_adjust mapping_free_prime mapping_set_mod ml_addrperm_pacga 
ml_check_signed_state ml_default_jop_pid ml_default_rop_pid ml_device_is_prod_fused 
ml_enable_monitor ml_non_arm64e_user_jop_pid ml_pac_safe_interrupts_disable 
ml_pac_safe_interrupts_restore ml_panic_trap_to_debugger ml_sign_thread_state mmu_kvtop_wpreflight 
num_io_rgns nvme_ppl_get_desc pmap_acquire_iommu_scratch_area pmap_adjust_unnest_parameters 
pmap_advise_pagezero_range pmap_alloc_iommu_page pmap_attribute_cache_sync pmap_auth_user_ptr 
pmap_batch_set_cache_attributes pmap_bootloader_page pmap_bootstrap pmap_cache_attributes 
pmap_ce_allocate_acceleration_buffer pmap_ce_free_acceleration_buffer pmap_change_wiring 
pmap_claim_reserved_ppl_page pmap_clear_modify pmap_clear_noencrypt pmap_clear_reference 
pmap_clear_refmod pmap_clear_refmod_options pmap_clear_refmod_range_options pmap_clear_user_ttb 
pmap_copy_page pmap_copy_part_page pmap_cpu_data_init pmap_cpu_windows_copy_addr 
pmap_create_aligned_buffer pmap_create_commpages pmap_create_options pmap_cs_configuration 
pmap_destroy pmap_destroy_aligned_buffer pmap_disable_NX pmap_disable_user_jop pmap_disconnect 
pmap_disconnect_options pmap_dump_page_tables pmap_enforces_execute_only pmap_enter 
pmap_enter_options pmap_enter_options_addr pmap_find_io_attr pmap_find_pa pmap_find_phys 
pmap_find_phys_nofault pmap_flush pmap_flush_context_init pmap_fork_nest pmap_free_iommu_page 
pmap_free_pages pmap_free_pages_span pmap_free_reserved_ppl_page pmap_get_jit_entitled 
pmap_get_refmod pmap_get_tpro pmap_get_vm_map_cs_enforced pmap_has_iofilter_protected_write 
pmap_has_prot_policy pmap_in_ppl pmap_init pmap_init_pte_page pmap_insert_commpage 
pmap_iofilter_protected_write pmap_iommu_alloc_contiguous_pages pmap_iommu_init pmap_iommu_ioctl 
pmap_iommu_iovmalloc pmap_iommu_iovmfree pmap_iommu_map pmap_iommu_unmap pmap_is_exotic 
pmap_is_modified pmap_is_page_restricted pmap_is_referenced pmap_kernel_va_bits pmap_lock_phys_page 
pmap_lookup_in_loaded_trust_caches pmap_lookup_in_static_trust_cache pmap_map pmap_map_bd 
pmap_map_bd_with_options pmap_map_block pmap_map_block_addr pmap_map_compressor_page 
pmap_map_cpu_windows_copy pmap_map_globals pmap_map_high_window_bd pmap_max_offset pmap_nest 
pmap_next_page pmap_next_page_hi pmap_object_store pmap_page_protect pmap_page_protect_options 
pmap_protect pmap_protect_options pmap_query_page_info pmap_query_page_info_retries 
pmap_query_resident pmap_recycle_page pmap_ref_iommu_table pmap_reference 
pmap_register_iommu_mapping pmap_release_iommu_scratch_area pmap_release_pages_fast pmap_remove 
pmap_remove_options pmap_require pmap_ro_zone_atomic_op pmap_ro_zone_bzero pmap_ro_zone_memcpy 
pmap_set_cache_attributes pmap_set_jit_entitled pmap_set_nested pmap_set_noencrypt 
pmap_set_shared_region pmap_set_tpro pmap_set_vm_map_cs_enforced pmap_shared_region_size_min 
pmap_sign_user_ptr pmap_switch_user pmap_sync_page_attributes_phys pmap_sync_page_data_phys 
pmap_trim pmap_unlock_phys_page pmap_unmap_compressor_page pmap_unmap_cpu_windows_copy pmap_unnest 
pmap_unnest_options pmap_unregister_iommu_mapping pmap_user_va_bits pmap_valid_address 
pmap_valid_page pmap_virtual_region pmap_virtual_space pmap_zero_page pmap_zero_page_with_options 
pmap_zero_part_page ptrauth_utils_sign_blob_generic resume_idle_cpu rorgn_begin rorgn_contains 
rorgn_end rorgn_lockdown rorgn_stash_range rorgn_validate_core sart_get_desc set_mmu_ttb 
set_mmu_ttb_alternate sptm_gen3dart_clamp_tlimits sptm_gen3dart_clear_all_interrupts 
sptm_gen3dart_clear_err sptm_gen3dart_clear_exception sptm_gen3dart_clear_perf_interrupts 
sptm_gen3dart_disable_all_interrupts sptm_gen3dart_disable_translation 
sptm_gen3dart_enable_translation sptm_gen3dart_init sptm_gen3dart_map sptm_gen3dart_map_table 
sptm_gen3dart_powerdown sptm_gen3dart_powerup sptm_gen3dart_query_tlb 
sptm_gen3dart_read_smmu_stt_index sptm_gen3dart_set_smmu_window sptm_gen3dart_test_translation 
sptm_gen3dart_unmap sptm_gen3dart_unmap_table start_cpu t6000dart_get_desc t6000dart_vo_tte 
t8020dart_get_desc t8020dart_vo_tte t8110dart_get_desc t8110dart_max_translation_levels 
t8110dart_vo_tt_index t8110dart_vo_tte thread_bootstrap_return uat_get_desc vm_first_phys 
vm_last_phys ```
