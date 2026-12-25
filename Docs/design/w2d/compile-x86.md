<!-- SPDX-License-Identifier: BSD-2-Clause -->
<!-- Copyright (c) 2026 The GRAPHYX Authors -->

# x86_64 xnu compile lane (wave 2d) - working notes

Build command (every run in a new directory):

    source /home/user/toolchains/env.sh && cd the repository root && \
      JOBS=4 Kernel/make.sh x86_64 .scratch/xnu-make/<run> [VERBOSE=YES]

From build 02 on the byacc of the rebuilt build tools has to be first on PATH
(see fix 9): `export PATH=build/toolchain/buildtools-5343a0402e4fb115c05dfb610ee4c9751f4c4ffe416403265b30338313ee636d/bin:$PATH`
after sourcing env.sh. /home/user/toolchains/env.sh still names the old key
(buildtools-025d14c4...) and was not edited.

## Numbers

| run | compiled | failed | make exit | what changed |
|-----|----------|--------|-----------|--------------|
| w2d-x86-2 (baseline, not mine) | 913 | 111 | 2 | - |
| w2d-cx-01 | 1038 | 17 | 2 | fixes 1-4 |
| w2d-cx-02 | 1056 | 1 | 2 | fixes 5-10 |
| w2d-cx-03 | 1057 | 0 | 2 | fix 11 |
| w2d-cx-04-probe | 1061 | 0 | (summary line lost) | probe only: PLUTIL=true, SEG_HACK=copy stand-in; reaches LD |
| w2d-cx-06 | 1057 | 0 | 2 | final tree state, no VERBOSE |
| w2d-cx-05-arm64 (arm64) | 59 | 712 | 2 | regression check only; floor file says arm64 55 |

## Fix 1 - iig output: missing `override`, shadowed `ivars`, self-recursive Dispatch

* Cause: Tools/iig (our clean-room DriverKit interface generator) emitted
  kernel class bodies whose virtual methods did not carry
  `APPLE_KEXT_OVERRIDE`, redeclared `ivars` in every subclass, and wrote
  `OSMetaClassBase::Dispatch` calling itself for a class with no base.
* Evidence (baseline log): ~554 `-Winconsistent-missing-override`, 7
  `-Wshadow-field` ('ivars'), `-Winfinite-recursion` at OSObject.iig.cpp:17.
  The kernel defines `OSMetaClassBase::Dispatch` itself
  (iokit/Kernel/IOUserServer.cpp:2431).
* Change: Tools/iig/src/model.hh (`Method::isOverride`), parse.cc
  (`clang_getOverriddenCursors`; the model dump prints `override=0|1`),
  emit.cc (`APPLE_KEXT_OVERRIDE` on overriding methods and on `Dispatch`;
  root class gets no `Dispatch` declaration or definition; `C_IVars * ivars;`
  wrapped in a `-Wshadow-field` pragma, which is what a subclass redeclaring
  its own ivars pointer is by design).
* Tests/iig/golden and Tests/iig/model regenerated (see "Tests" below).

## Fix 2 - warning classes upstream clang 21 raises and Apple's clang does not

Demoted through the `demoted` list of Kernel/make.sh (`-Wno-error=<class>`,
the warning still prints and is counted):

* `vla` (15 in build 01): const-sized arrays that clang 21 treats as VLAs
  folded to constant arrays; xnu lists per-file `-Wno-vla` for other files, so
  Apple's clang does not raise it on these.
* `gnu-folding-constant` (6): same sites, the folding half of the same
  diagnostic.
* `implicit-int-float-conversion` (10): xnu passes per-file
  `-Wno-implicit-int-float-conversion` elsewhere; these files compile with
  `-Werror` in Apple's build.

## Fix 3 - `/*` inside a comment in our corecrypto header

* Cause/evidence: Kernel/libcc_kext/include/corecrypto/ccdigest_priv.h had
  `osfmk/corecrypto/*.c` in a block comment (`-Wcomment`, an error here).
* Change: reworded the comment.

## Fix 4 - the two libkern parsers (pruned Bison output)

* Cause: VENDORS prunes libkern/c++/OSUnserialize.cpp and both
  OSUnserializeXMLSharedImplementation.h copies (Bison output); xnu's
  Makefiles have no rule for them ("No rule to make target").
* Change: `yacc_parser` in Kernel/make.sh runs byacc on each grammar and
  applies the post-steps of the grammar's own header comment (first 50 lines
  of the .y, then the parser with the `<stdio.h>` edit), refusing a tree in
  which a pruned file is back.

## Fix 5 - libcc_kext headers against xnu's call sites (build 01 failures)

* `ccmode.h:42 typedef 'cccbc_iv' cannot be referenced with the 'struct'
  specifier` (6 C++ units), `corecrypto_des.o` (ccecb_ctx ** vs *),
  `gss_krb5_mech.o` (undeclared cccbc_ctx_decl / cccbc_iv_decl /
  ccdes3_cbc_*_mode / ccpad_cts3_*), `ccrypto.o` (missing prototypes),
  `esp_chachapoly.o` (`#error "Invalid sizes"`).
* Change (Kernel/libcc_kext/include/corecrypto): ccmode.h declares real
  `struct ccecb_ctx` / `cccbc_ctx` / `cccbc_iv` element types and the
  `*_decl` macros declare arrays of them; ccpad_compat.h and ccmode_compat.h
  declare `ccpad_cts3_{en,de}crypt` and `ccdes3_cbc_{en,de}crypt_mode`
  (xnu's bsd/nfs/gss/ccrypto.c defines them); ccchacha20poly1305.h gains
  `CCCHACHA20_KEY_NBYTES` and `CCCHACHA20POLY1305_NONCE_NBYTES`.

## Fix 6 - `Z_SET_NOTSHARED` in both grammars

* Cause: the grammars pass a zalloc flag this tree does not define; zalloc.h
  calls it `Z_SET_NOT_EARLY` (osfmk/kern/zalloc.h:416,466; used by
  libkern/c++/OSLib.h:62,75). Apple compiles the checked-in Bison output, so
  the grammar's stale name never reaches its compiler.
* Evidence (build 01): `use of undeclared identifier 'Z_SET_NOTSHARED'; did you
  mean 'Z_SET_NOT_EARLY'?` (OSUnserialize.y:491, OSUnserializeXML.y:1134,1407).
* Change: Manifests/xnu/patches/libkern-grammars-zalloc-flag.

## Fix 7 - byacc's stack allocator in the kernel

* Cause: byacc's skeleton grows the parser stacks with the C library's
  two-argument `realloc` and includes `<stdlib.h>`. The kernel has neither:
  `<stdlib.h>` is not on libkern's include path (`fatal error: 'stdlib.h' file
  not found`), and no kernel function is called `realloc` at all
  (osfmk/libsa/stdlib.h declares one, nothing defines it), so a parser that
  compiled would have failed the link on `_realloc`. kalloc must be told the
  old size (`krealloc_data(addr, osize, nsize)`), which the skeleton knows and
  did not pass.
* Change:
  * Tools/toolchain/buildtools/byacc/patches/02-yaccpar-stack-realloc-hook.patch:
    the skeleton grows through `YYSTACK_REALLOC(ptr, osize, nsize)`, default
    `(realloc)(ptr, nsize)` (the call patch 01 left), so other grammars get the
    same parser. Tests/toolchain/byacc-realloc gains a sized-allocator case
    (`-DSIZED`) that exits 1 on a wrong old size.
  * Manifests/xnu/patches/libkern-grammars-byacc-stack: both grammars define
    `YYSTACK_REALLOC` as their own three-argument `realloc` in the KERNEL
    prologue.
  * Kernel/make.sh `yacc_parser` drops the skeleton's `#include <stdlib.h>`
    (as the grammars' recipe drops `<stdio.h>`) and refuses a byacc whose
    output has no `YYSTACK_REALLOC`.
  * The build tools were rebuilt at the new cache key
    (build/toolchain/buildtools-5343a040...), because the byacc series is part
    of the key.

## Fix 8 - `os/firehose_buffer_private.h`

* Cause: libdispatch's header, not xnu's. Apple's build reads it from
  `$(SDKROOT)/usr/local/include/kernel`, where libdispatch's
  libfirehose_kernel target installs it through unifdef
  (xcodeconfig/libfirehose_kernel.xcconfig).
* Evidence: the libdispatch VENDORS pins (swift-corelibs, for host ld64) is
  too old for this xnu: its `__firehose_merge_updates()` returns void and
  bsd/kern/subr_log.c:487 assigns the result to a bool. distribution-macOS
  `macos-265/release.json` pairs xnu-12377.121.6 with libdispatch-1542.100.32.
* Change: Manifests/xnu/patches/firehose-buffer-header adds
  EXTERNAL_HEADERS/os/firehose_buffer_private.h = the output of that install
  step (unifdef with the xcconfig's flags) over the header at
  apple-oss-distributions/libdispatch tag libdispatch-1542.100.32, commit
  701f4d1a24ae9c6863901bbbb22624b7d1b87321, Apache-2.0 notice kept; `cmp`
  against a fresh unifdef run is identical.
* Open for GAP-16: a VENDORS pin of that libdispatch tag, from which
  libfirehose_kernel is built and the header staged; then delete the patch.

## Fix 9 - `CodeSignature/Entitlements.h`

* Cause: header of Apple's closed code signing component; no open project
  publishes it. xnu uses four names (kern_exec.c:1790-1793,
  necp_client.c:12241).
* Change: Manifests/xnu/patches/codesignature-entitlements adds a clean-room
  header defining kCSWebBrowser{Host,GPU,Network,WebContent}Entitlement as the
  publicly documented BrowserEngineKit entitlement keys
  (`com.apple.developer.web-browser-engine.{host,rendering,networking,webcontent}`).
  The GPU -> "rendering" mapping is from the public documentation's naming of
  the rendering (GPU) process, not from Apple's header.

## Fix 10 - TrustCache/API.h (our clean-room header) on the x86_64 path

* Evidence (build 01, kern_trustcache.o): `use of undeclared identifier
  'TCTypeConfig'` (978, 981), `no member named 'allowEngineeringTC' in 'struct
  TrustCacheRuntime'` (1260), `incompatible pointer to integer conversion
  passing 'const img4_runtime_t *const' ... to parameter of type 'uint32_t'`
  (600).
* Change: Manifests/xnu/patches/trustcache-api: `TrustCacheRuntime` gains
  `allowSecondStaticTC` and `allowEngineeringTC`, `TCTypeConfig[kTCTypeTotal]`
  is declared (`const char *entitlementValue`), and the last parameter of
  `trustCacheInitializeRuntime` is `const struct _img4_runtime *`.
  Tests/host/trustcache-api updated (21 checks).

## Fix 11 - `unused function 'free_impl'` in OSUnserialize.cpp (build 02's one failure)

* Evidence (build 02, recompiled from OSUnserialize.cpo.json because the
  parallel log garbles the line): `src/libkern/c++/OSUnserialize.y:124:1:
  error: unused function 'free_impl' [-Werror,-Wunused-function]`.
* Cause: OSUnserialize.y is not a pure parser; for those byacc's skeleton
  keeps the stacks allocated after yyparse() (`#define yyfreestack(data) /*
  nothing */`) unless `YY_NO_LEAKS` is defined, so the grammar's `free` macro
  was never used. A Bison skeleton frees its stack on return.
* Change: the libkern-grammars-byacc-stack patch defines `YY_NO_LEAKS` in
  OSUnserialize.y, so the stacks are released through free() ->
  free_impl() -> kfree_data_addr().
* After: build 03 = 1057 compiled, 0 failed.

## After compilation (build 03, `make -k`, exit 2)

No `error:` line is left in the log (`grep -a -c " error: "` = 0). What still
fails is not compilation:

1. `make[4]: /usr/bin/plutil: No such file or directory` -> `src/config/Makefile:117:
   .../config/<Set>.symbolset.plist] Error 127` for BSDKernel, IOKit, Kasan,
   Kcov, MACFramework, Mach, Private, Unsupported (8 in build 03; which sets
   get reached varies with -j ordering). The rule is `$(PLUTIL) -lint -s $@`
   (config/Makefile:108 in the template) and `PLUTIL = /usr/bin/plutil`
   (makedefs/MakeInc.cmd:350); `-convert binary1` follows at config/Makefile:119
   and makedefs/MakeInc.kernel:562. It is NOT kextsymboltool. First in the log.
2. `libsa.filelist] Error 1` (obj/RELEASE_X86_64/libsa/RELEASE/Makefile:87),
   `osfmk.filelist] Error 1` (.../osfmk/RELEASE/Makefile:1020),
   `iokit.filelist] Error 1` (.../iokit/RELEASE/Makefile:439): the rule runs
   `$(SEG_HACK) -s __TEXT -n __KLD ...` / `-n __HIB` on the objects, and
   SEG_HACK is `setsegname`, which Kernel/make.sh seeds as `false` together
   with kextsymboltool and installfile. bsd, libkern, pexpert, san and security
   write their filelists.

Both are host tools of the link lane (a plist linter/converter and the Mach-O
segment renamer); nothing was changed for them.

## Tests run

* `bash Tests/toolchain/byacc-realloc/run.sh` -> `byacc-realloc: patched parser
  builds and runs, unpatched refused` (now also runs the sized-allocator leg)
* `bash Tests/toolchain/byacc-grammars/run.sh` -> `byacc-grammars: 2 parsers regenerated`
* `bash Tests/host/trustcache-api/run.sh` -> `trustcache api: 21 passed, 0 failed`
* Tests/host libcc_kext_{cts3,des,des_cksum,modes,registry,table2,ct,contract}:
  each printed its test.toml `expect` line.
* Tools/ci: check-spdx, check-host-tools, check-layout, check-xnu-pristine,
  check-corecrypto-contract, check-vendored-licenses print OK; check-format
  needs clang-format 18 (the image) and was not run.
* Tests/iig/golden.sh needs `xcrun` (macOS) and was not run. The goldens (20
  files changed) and the 19 model snapshots were regenerated on Linux with the
  same flags plus `--target=x86_64-graphyx-macosx`; the same recipe with the
  unmodified iig reproduces the committed goldens byte for byte. The committed
  model snapshots were already stale (no `const=` field) before this work.

## Probe past the two missing tools (run w2d-cx-04-probe, nothing in the tree)

`JOBS=4 Kernel/make.sh x86_64 .scratch/xnu-make/w2d-cx-04-probe VERBOSE=YES
PLUTIL=true SEG_HACK=/tmp/claude-0/s/158806692692/scratchpad/probe/seg-copy`
(plutil replaced by `true`, setsegname by a script that copies the object
unchanged; a probe, not a fix). make then compiles the four last units
(lastkerneldataconst.o, lastkernelconstructor.o, nonlto.o, version.o: 1061
units, 0 failed), writes all eight filelists and reaches the kernel link:

    LD kernel.unstripped.noctf
    clang++ --target=x86_64-graphyx-macosx -nostdlib -nostdlib -fapple-kext -Wl,-e,__start ...
    /usr/bin/ld: unrecognised emulation mode: llvm
    clang++: error: linker command failed with exit code 1 (use -v to see invocation)
    make[3]: *** [.../src/makedefs/MakeInc.kernel:236: .../obj/RELEASE_X86_64//kernel.unstripped.noctf] Error 1

i.e. clang falls back to the host's GNU ld because no Mach-O linker is on
PATH. The summary line of that run was lost: I edited Kernel/make.sh (the
guard's message) while it ran and bash read the rest of the script from the
rewritten file (`Kernel/make.sh: line 147: VERBOSE=YES: command not found`);
the make log is complete. Do not edit make.sh during a run.

Link-lane notes collected on the way:
* plutil (`-lint -s`, `-convert binary1`) and setsegname are needed before
  the link; kextsymboltool and installfile are still seeded as `false`.
* The link wants `-lfirehose_kernel` (libdispatch-1542.100.32's
  src/firehose/firehose_buffer.c, GAP-16), a provider of
  `trustCacheInitializeRuntime` and `TCTypeConfig`, and libcc_kext; xnu's
  bsd/nfs/gss/ccrypto.c defines `ccaes_cbc_{en,de}crypt_mode`,
  `ccdes3_cbc_{en,de}crypt_mode` and `ccpad_cts3_{en,de}crypt` itself, so a
  libcc_kext archive that also defines the first pair will collide.

## arm64 check (not this lane)

`JOBS=4 Kernel/make.sh arm64 .scratch/xnu-make/w2d-cx-05-arm64` ->
`xnu make arm64: 59 units compiled, 712 failed, make exit 2`. One cause
dominates (20k lines): `error: statement expression not allowed at file scope`
from exported Mach headers (first at obj/EXPORT_HDRS/osfmk/mach/port.h:238:14).
Nothing in that log points at the files changed here.
