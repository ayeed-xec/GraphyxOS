<!-- SPDX-License-Identifier: BSD-2-Clause -->
<!-- Copyright (c) 2026 The GRAPHYX Authors -->

# arm64 xnu compile lane (wave 2d) - working notes

Builds on the x86_64 lane (compile-x86.md). Build command, every run in a new
directory:

    source /home/user/toolchains/env.sh && \
      export PATH=build/toolchain/buildtools-5343a0402e4fb115c05dfb610ee4c9751f4c4ffe416403265b30338313ee636d/bin:$PATH && \
      cd the repository root && JOBS=4 Kernel/make.sh arm64 .scratch/xnu-make/<run>

(`/home/user/toolchains/env.sh` still names the old build tools,
buildtools-025d14c4...; the PATH line is the x86 lane's workaround and is
still needed.)

`Kernel/make.sh arm64` = `ARCH_CONFIGS=ARM64 MACHINE_CONFIGS=VMAPPLE
KERNEL_CONFIGS=RELEASE PLATFORM=MacOSX`; xnu's Makefiles turn that into
`-arch arm64e` (makedefs/MakeInc.def:381), so the kernel is an arm64e kernel
with pointer authentication on.

## Numbers

| run | arch | compiled | failed | make exit | what changed |
|-----|------|----------|--------|-----------|--------------|
| w2d-cx-05-arm64 (x86 lane's check) | arm64 | 59 | 712 | 2 | baseline |
| w2d-ca-01 | arm64 | 223 | 623 | 2 | fix 1 |
| w2d-ca-02 | arm64 | 1017 | 1 | 2 | fix 2 |
| w2d-ca-03 | arm64 | 1018 | 0 | 2 | fix 3 |
| w2d-ca-04-probe | arm64 | 1022 | 0 | 2 | probe only: PLUTIL=true, SEG_HACK=copy stand-in; reaches LD |
| w2d-ca-05-x86 | x86_64 | 1057 | 0 | 2 | regression check after fixes 1-3 |
| w2d-ca-06 | arm64 | 1018 | 0 | 2 | final tree (after the make.sh message reword) |
| w2d-ca-07-x86 | x86_64 | 1057 | 0 | 2 | final tree |

`grep -a -c " error: "` on the w2d-ca-03, -05-x86, -06 and -07-x86 logs is 0.

## The cause of "59 units on arm64" (fix 1)

* Evidence (w2d-cx-05-arm64 log, 20,573 times): `error: statement expression
  not allowed at file scope`, first at
  `obj/EXPORT_HDRS/osfmk/mach/port.h:238:14`, with the note `expanded from macro
  'ptrauth_string_discriminator'` at `src/EXTERNAL_HEADERS/ptrauth.h:362`:
  `#define ptrauth_string_discriminator(__string) ({ (void)__string; (int)0; })`.
* Cause: xnu's own `EXTERNAL_HEADERS/ptrauth.h` (it is found before the
  compiler's: `-I EXTERNAL_HEADERS` with `-nostdlibinc`) picks the real
  intrinsics or the no-op fallbacks with `#ifdef __PTRAUTH_INTRINSICS__`
  (line 125). Only Apple's clang predefines that macro. The stage-1 clang
  (LLVM 21.1.6) predefines `__PTRAUTH__` instead and answers
  `__has_feature(ptrauth_intrinsics)`; its own `<ptrauth.h>` tests
  `__has_feature(ptrauth_intrinsics) || defined(__PTRAUTH__)`. Checked here:

      clang --target=arm64-graphyx-macosx -arch arm64e -E -dM t.c | grep -i ptrauth
      #define __PTRAUTH__ 1          (no __PTRAUTH_INTRINSICS__)

  and `__has_feature(ptrauth_calls)`, `__has_feature(ptrauth_intrinsics)`,
  `__has_builtin(__builtin_ptrauth_string_discriminator)` are all true.
  So pointer authentication was on (`-arch arm64e` makes the driver pass
  `-fptrauth-calls -fptrauth-intrinsics ...`), the headers took their
  `#if __has_feature(ptrauth_calls)` branches, and `ptrauth.h` handed them the
  fallback statement expression inside a struct member's `__ptrauth(...)`
  qualifier. Every unit that sees `mach/port.h` under XNU_KERNEL_PRIVATE
  failed, genassym.c among them, so `assym.s` was never written and the
  assembly units failed too. The 59 that compiled are units that never reach
  such a header (15 bsd, 5 iokit, 19 libkern, 19 osfmk, 1 pexpert).
* It is not a makefile host branch, a missing tool, a -Werror warning or the
  `arm64-without-implicit-sme` patch. x86_64 never takes the branch
  (`__has_feature(ptrauth_calls)` is false there).
* Why a macOS host compiled ~1,000: not verified. STATUS.md's macOS recipe
  passes no `CC=` and `XCRUN="forge sdk ..."`, and `forge sdk -find clang` answers
  the first `clang` on PATH (Tools/forge/src/xcrun.rs:93); if that was Apple's
  clang, both this macro and the option of fix 2 exist there. That is an
  inference from the recipe, not something I could run.
* Change: `Manifests/xnu/patches/ptrauth-intrinsics-feature-test/0001-test-the-feature-not-the-apple-macro.patch`
  (one line): `#if defined(__PTRAUTH_INTRINSICS__) || __has_feature(ptrauth_intrinsics)`.
  Apple's clang takes the same branch as before.
* Not touched: `libsyscall/wrappers/_libkernel_init.h:52` tests the same macro
  (user space, not built by this runner).
* After: w2d-ca-01 = 223 compiled, 623 failed.

## Fix 2 - the fourth `__ptrauth` argument

* Evidence (w2d-ca-01, ~1,100 times): `error: '__ptrauth' qualifier must take
  between 1 and 3 arguments`, from `OS_PTRAUTH_SIGNED_PTR_AUTH_NULL`
  (libkern/os/base.h:358) = `__ptrauth(ptrauth_key_process_independent_data,
  1, ptrauth_string_discriminator(type), "authenticates-null-values")`, used
  by seven fields: ipc_port.h:160,184,185, ipc_service_port.h:41,56,
  task.h:752, ucred.h:173.
* Cause: the option string is parsed only by the clang Apple ships. No
  published clang has it. Read today from the sources
  (clang/lib/Sema/SemaType.cpp builds the qualifier with
  `/*AuthenticatesNullValues=*/false` and takes no fourth argument):
  llvm/llvm-project `main` and `release/22.x`, swiftlang/llvm-project
  `stable/21.x` and `next`; and the stage-1 21.1.6 binary gives the error
  above for a four-argument qualifier. (The string exists in the 21.1.6 binary
  only in the DWARF printer.) So this is not fixable by moving the LLVM pin.
* What the option does: with it a null pointer in the field is signed like any
  value, so zeroed memory does not read back as a valid null; without it null
  is stored as 0 and not authenticated, which is how every
  `OS_PTRAUTH_SIGNED_PTR` field already behaves. Key, address diversity and
  discriminator are the same. The only hand-written store of one of these
  fields, kern_credential.c:3729 (`cr_label`, `ptrauth_sign_unauthenticated`),
  still authenticates: a non-null signed value is authenticated either way.
* Change: `Manifests/xnu/patches/ptrauth-qualifier-without-options/0001-pass-the-null-authentication-option-only-to-apple-clang.patch`:
  libkern/os/base.h passes the option under `#if defined(__apple_build_version__)`
  (Apple's clang predefines it, LLVM's does not; xnu has no feature test for
  the option) and the three-argument qualifier otherwise.
* Cost, stated plainly: under the stage-1 clang those seven fields lose the
  "a zeroing write is not a valid null" hardening. No behaviour changes. The
  alternative is a clang patch carried by the stage-1 toolchain (parse the
  option, set AuthenticatesNullValues); the patch's fate line names it.
  `iokit/IOKit/IOCircularDataQueueImplementation.h:309` has the same macro
  under `#if !KERNEL` and was left alone.
* After: w2d-ca-02 = 1017 compiled, 1 failed. The other errors of w2d-ca-01
  (kern_ntptime.c `-Wshift-negative-value`, kern_stackshot.c
  `-Wshift-count-overflow`, uipc_socket2.c
  `-Wtautological-constant-out-of-range-compare`) were knock-ons of the
  rejected qualifier and are gone.

## Fix 3 - TrustCache/API.h query scopes

* Evidence (w2d-ca-02's one failure): `src/bsd/vm/vm_unix.c:1623:25: error: use
  of undeclared identifier 'kTCQueryTypeAll'; did you mean 'kTCQueryTypeTotal'?`
  (code under `XNU_TARGET_OS_OSX && defined(__arm64__)`).
* Cause: our clean-room `TrustCache/API.h` named one query type,
  `kTCQueryTypeValidation`, a name no xnu source uses. The tree's callers pass
  `kTCQueryTypeAll` (vm_unix.c:1623), `kTCQueryTypeStatic` and
  `kTCQueryTypeLoadable` (osfmk/arm/pmap/pmap.c:14378,14424 and the sptm
  pmap), and compare against `kTCQueryTypeTotal`.
* Change: `Manifests/xnu/patches/trustcache-api/0001-add-trustcache-api-header.patch`:
  `TCQueryType_t` = { All = 0, Static, Loadable, Total }; the invented
  `Validation` name is gone. Values are ours (the implementation will be ours
  too); only the names and "below Total" are the contract.
  `Tests/host/trustcache-api/check.c` checks it (22 checks, test.toml updated).
* After: w2d-ca-03 = 1018 compiled, 0 failed.

## Warning classes

No new class was demoted for arm64. Counts of the existing list in w2d-ca-03:
missing-include-dirs 3994, poison-system-directories 0, reserved-identifier
558967, pointer-to-int-cast 38, void-pointer-to-int-cast 11,
void-pointer-to-enum-cast 3, implicit-int-conversion 0,
unused-but-set-variable 392, unsafe-buffer-usage 69442, vla 22,
gnu-folding-constant 6, implicit-int-float-conversion 19.

## Kernel/make.sh

One line: the byacc guard's message said "predates byacc patch 02", and
`Tools/ci/check-host-tools.sh` reads the word `patch` in Kernel/make.sh as
GNU patch (`Kernel/make.sh:91` was reported). Reworded to "writes parsers
without YYSTACK_REALLOC (byacc series entry 02)". The gate's remaining report,
`Tools/toolchain/ld64/build.sh:213:PROGRAMS=(libtool strip)`, is another
lane's file and was left.

## After compilation on arm64 (w2d-ca-03, `make -k`, exit 2)

Same two host tools as x86_64, nothing arm64-specific first:

1. `make[4]: /usr/bin/plutil: No such file or directory` ->
   `src/config/Makefile:117: obj/RELEASE_ARM64_VMAPPLE/config/<Set>.symbolset.plist] Error 127`
   for BSDKernel, IOKit, Libkern, Mach, MACFramework, Unsupported, Private,
   Kasan, Kcov (9).
2. `libsa.filelist] Error 1` (obj/RELEASE_ARM64_VMAPPLE/libsa/RELEASE/Makefile:87)
   and `osfmk.filelist] Error 1` (.../osfmk/RELEASE/Makefile:981): setsegname,
   seeded as `false`.

## Probe past the two tools (w2d-ca-04-probe, nothing in the tree)

`JOBS=4 Kernel/make.sh arm64 .scratch/xnu-make/w2d-ca-04-probe VERBOSE=YES
PLUTIL=true SEG_HACK=/tmp/claude-0/s/158806692692/scratchpad/probe/seg-copy`
-> `xnu make arm64: 1022 units compiled, 0 failed, make exit 2`. The four
last units compile (lastkerneldataconst.o, lastkernelconstructor.o, nonlto.o,
version.o), `ltolink.filelist` has 997 objects and `nonltolink.filelist` 24,
and make reaches the link. arm64 is built with `-flto=full`, so the first
link command is the LTO pre-link (MakeInc.kernel:223), not the kernel link:

    LD kernel.release.vmapple.unstripped.noctf
    clang++ --target=arm64-graphyx-macosx -nostdlib -arch arm64e -r nonlto.o -filelist ltolink.filelist -Wl,-mllvm,-inline-threshold=100 -Wl,-object_path_lto,.../justlto.o -o .../justlto.tmp.o
    /usr/bin/ld: unrecognised emulation mode: llvm
    clang++: error: linker command failed with exit code 1 (use -v to see invocation)
    make[3]: *** [src/makedefs/MakeInc.kernel:199: obj/RELEASE_ARM64_VMAPPLE//kernel.release.vmapple.unstripped.noctf] Error 1

(no Mach-O linker on PATH, as on x86_64).

## The arm64 link needs more than x86_64's: the KDK "binary support library"

The kernel link line of the probe carries

    -Wl,-force_load,/System/Library/KernelSupport/libVMAPPLE.os.RELEASE.a

from makedefs/MakeInc.def:1155 (`$(KDKROOT)/System/Library/KernelSupport/lib$(CURRENT_MACHINE_CONFIG).os.$(CURRENT_KERNEL_CONFIG).a`,
KDKROOT empty here). That archive is Apple's prebuilt half of the arm64
kernel, shipped in the closed Kernel Debug Kit. The sources it stands for are
the ones osfmk/conf/files.arm64 marks `optional nos_arm_asm` /
`optional nos_arm_pmap`; no MASTER file turns those options on
(config/MASTER:331-332 only declares them), so the Makefiles do not compile
them and the count above (1018) does not include them. Under config_pmap_ppl
(what VMAPPLE gets on MacOSX) that is 21 files:

* 17 are in the tree. Compiled one by one with a sibling unit's exact flags
  into the scratchpad (probe script, w2d-ca-03's headers, nothing written to
  the run directory):
  * compile as they are (13): osfmk/arm/pmap/{pmap_cs,pmap_iommu,pmap_misc,pmap_ppl_interface}.c,
    osfmk/arm64/{caches_asm.s,locore.s,iofilter_asm.s,iofilter.c,gxf_exceptions.s,pinst.s,cswitch.s,pcb.c},
    osfmk/arm/machine_routines_apple.c
  * do not (4):
    * osfmk/arm/pmap/pmap.c:87: `fatal error: 'arm64/ppl/sart.h' file not found`
      (not published; first error only)
    * osfmk/arm/pmap/pmap_data.c:4181: `no previous prototype for function
      'pmap_mark_page_for_cache_flush' [-Werror,-Wmissing-prototypes]`
    * osfmk/arm64/start.s:36: `fatal error: 'arm64/tunables/tunables.s' file not found`
      (not published)
    * osfmk/arm64/machine_routines_asm.s:1645,1650,1678,1680: `expected
      readable system register` for `mrs x9, CPU_OVRD` / `msr CPU_OVRD, x9`
      under `#if !NO_CPU_OVRD` (an Apple system register the published
      headers do not define for this configuration)
* 4 are not published at all: osfmk/arm64/amcc_rorgn_ppl.c,
  amcc_rorgn_ppl_amcc.c, amcc_rorgn_common.c, amcc_rorgn_pv_ctrr.c (only
  amcc_rorgn.h is in the tree).

So an arm64 kernel cannot link from this tree without either Apple's closed
archive (ruled out) or a decision to compile the 17 and write the missing
pieces clean-room (the four amcc_rorgn sources, sart.h's contract,
tunables.s, the CPU_OVRD question). I did not turn the options on: it would
add 8 failing or missing units and it is a design decision (new ADR), not a
compile fix. Nothing like this exists on x86_64 (no `nos_` entry in
files.x86_64).

## Tests and gates run

* `bash Tests/host/trustcache-api/run.sh` -> `trustcache api: 22 passed, 0 failed`
* `Tools/ci/check-spdx.sh` -> `SPDX gate: OK`; `check-layout.sh` -> `layout
  gate: OK`; `check-xnu-pristine.sh` -> clean, matches VENDORS;
  `check-vendored-licenses.sh` -> OK.
* `Tools/ci/check-host-tools.sh` -> exit 1, one line left, not mine:
  `Tools/toolchain/ld64/build.sh:213:PROGRAMS=(libtool strip)`.
* `shellcheck Kernel/make.sh` clean.
* Not run: check-format (needs clang-format 18), Tests/iig (not touched).
