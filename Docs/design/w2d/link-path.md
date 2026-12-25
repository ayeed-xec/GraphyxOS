<!-- SPDX-License-Identifier: BSD-2-Clause -->
<!-- Copyright (c) 2026 The GRAPHYX Authors -->

# W2d link path: from "all translation units compile" to "a kernel Mach-O exists"

Scope: xnu-12377.121.6 at `Kernel/xnu` (pristine) as driven by
`Kernel/make.sh`. Read-only survey; nothing in the repo was edited or built.
Scratch experiments ran only under `/tmp/claude-0/s/158806692692/scratchpad/`.

Conventions: **VERIFIED** = I read the code or ran the quoted command in this task.
**INFERENCE** = reasoned from verified facts, not directly observed. **Not verified:** = not checked.
Paths under `makedefs/`, `config/`, `libsa/`, `osfmk/`, `SETUP/` are relative to `Kernel/xnu/`.

---

## 0. Headline findings

1. **No link has ever been attempted.** `Kernel/make.sh` seeds `kextsymboltool`, `setsegname`, `installfile`
   with `/bin/false` (make.sh:71-73) and the last observed x86_64 run
   (`.scratch/xnu-make/w2d-x86-2`) ended with 913 units compiled, 111 unit failures and
   none of `version.o`, `lastkerneldataconst.o`, `nonlto.o`, `.LDFLAGS`, `link.filelist` present. (VERIFIED)
2. **ld64.lld 21.1.6 cannot do the kernel link.** `-kernel` is a hard error; `-static`, `-r`, `-alias_list`,
   `-image_base`, `-segaddr`, `-seg_page_size`, `-segment_order`, `-no_zero_fill_sections` are accepted and
   silently ignored. (VERIFIED by running it, section 3.) Path of record is Apple ld64 957.1 from
   cctools-port (ADR-04, WP1.4a); it is pinned but not fetched, not in a cache entry, manifest `incomplete`.
3. **Without an explicit linker, the link would exec GNU `/usr/bin/ld`.** `LD = $(KC++) -nostdlib`
   (MakeInc.def:890) is the clang++ driver; for a Darwin target on a Linux host it runs `/usr/bin/ld`
   unless `--ld-path=`/`-fuse-ld=` is given. (VERIFIED with `clang -###`.) GPL tool, and not Mach-O capable.
4. **`-lcc_kext` is not corecrypto.** `LD_KERNEL_LIBS = -lcc_kext` (MakeInc.def:1150) is a reserved clang
   driver option that maps to `<resource-dir>/lib/darwin/libclang_rt.cc_kext.a` (compiler-rt kext builtins)
   and is **silently dropped** if that file is absent. (VERIFIED.) So today: no builtins archive would be
   linked, and `Kernel/libcc_kext/libcc_kext.a` would never be picked up by that flag. The comment in
   `Manifests/libcc_kext/manifest.toml` ("The archive the kernel links as -lcc_kext") is wrong.
5. **RELEASE objects are LLVM bitcode.** LTO is on for RELEASE (MakeInc.def:1301-1326) and make.sh does not
   pass `BUILD_LTO=0`; 37 of 40 sampled objects in the finished run have magic `de c0 17 0b`. The pinned
   ld64 build script does not define `LTO_SUPPORT` and stage 1 builds no libLTO. (VERIFIED)
6. **Required host tools that do not exist today:** `setsegname` (no variable skips it), `plutil`
   (hard-coded `/usr/bin/plutil`; its absence already kills `symbolsets.plist`, a link input), `strip`
   (Mach-O capable), `newvers.pl` replacement (perl; ADR-69 says not supplied), `kextsymboltool` (only for
   `config_all`), `libtool` (arm64 only). `forge sdk -find nm|strip` currently returns GNU binutils from
   `/usr/bin`. (VERIFIED)
7. **Missing link inputs:** `libfirehose_kernel.a` (+ header `os/firehose_buffer_private.h`),
   `libclang_rt.cc_kext.a`, the corecrypto archive wired by path, and on arm64 the closed Apple board
   library `lib$(MACHINE).os.$(CONFIG).a` that must be replaced by our own `librvvirt.a`. (VERIFIED absent)

---

## 1. The link path through xnu's makefiles

### 1.1 Phases (VERIFIED)

- `Makefile:218` `DEFAULT_TARGET = all`; `Makefile:238` re-invokes `make -f makedefs/MakeInc.top` for top targets.
  `Makefile:246-255` `ALL_SUBDIRS = security bsd iokit osfmk pexpert libkern libsa config san`;
  `Makefile:257` `CONFIG_SUBDIRS = config tools san`; `Makefile:271` `SETUP_SUBDIRS = SETUP san bsd`.
- `makedefs/MakeInc.top:397-420` setup; `:535-543` `build: build_all_bootstrap` (needs setup, exporthdrs);
  `:549-557` `all config: config_all_bootstrap` (needs build_all); `:569-624` install phases;
  `:651-652` `install: installhdrs install_nohdrs`.
- Consequence: **`make build` stops after the kernel link/strip**; `make all` (make.sh's default goal) also
  runs `config_all`, which is where `nm` and `kextsymboltool` are used (config/Makefile:123-152, 193-194).
- `MakeInc.def:78` `COMPONENT_LIST = osfmk bsd libkern iokit pexpert libsa security san`.
- `Makefile:125-137`: libkmod is a separate xcodebuild project (`libkern/kmod/libkmod.xcodeproj`, sources
  `c_start.c c_stop.c cplus_start.c cplus_stop.c`). It is for kexts; it is **not** an input to the kernel link.

### 1.2 Per-component stage (VERIFIED)

Each component's `conf/Makefile.template` produces `$(COMPONENT).filelist` (a list of object paths, no `ld -r`):

- `osfmk/conf/Makefile.template:464-473`: before writing the filelist, runs
  `$(SEG_HACK) -n __HIB -o $${hib_file}__ $${hib_file}` over `HIB_FILES`
  (`osfmk/conf/Makefile.x86_64`: `WKdmDecompress_new.o WKdmData_new.o hibernate_restore.o bcopy.o bzero.o`,
  all compiled with `CFLAGS_NOLTO_FLAG` because "Unconfigured __HIB files must be Mach-O for setsegname").
- `libkern/conf/Makefile.template:155` and `iokit/conf/Makefile.template:222`: same `$(SEG_HACK) -n __HIB`
  (iokit: `IOHibernateRestoreKernel.o`).
- `libsa/conf/Makefile.template:67-79`: every libsa object (`bootstrap.o`) is rewritten with
  `$(SEG_HACK) -s __TEXT -n __KLD` then `$(SEG_HACK) -i __KLD -n __KLDDATA`.
- `osfmk/conf/Makefile.template:488-503`: `genassym.o` is `genassym.c` compiled to assembly
  (`${GENASSYM_KCC} ${CFLAGS} ${CFLAGS_NOLTO_FLAG} -fno-integrated-as -MD -S`), `assym.s` is a `sed`
  extraction of its `DEFINITION__define__` lines, and `${SOBJS}: assym.s`. Needs only clang + sed. In the
  finished run osfmk assembly units compiled, so genassym works on this host (INFERENCE from the 913-unit
  count; I did not open `assym.s`).

### 1.3 Top-level link stage: `makedefs/MakeInc.kernel` (VERIFIED, file read in full)

- `:88` `do_build_kernel: $(TARGET)/$(KERNEL_FILE_NAME) $(TARGET)/$(KERNEL_FILE_NAME).unstripped $(KERNEL_STATIC_LINK_TARGETS)`;
  `:91-93` adds the dSYM when `BUILD_DSYM=1`; `:102-106` `compile_commands.json`.
- `:109-112` `.LDFLAGS` / `.CFLAGS` stamp files written with `$(REPLACECONTENTS)`.
- `:191` link prerequisites: every `<component>.filelist`, `lastkerneldataconst.o`,
  `lastkernelconstructor.o`, `nonlto.o`, `version.o`, `$(LDFILES_KERNEL_ONLY)`, `.LDFLAGS`.
- `:233-237` normal (non-PRE_LTO) link:
  `$(CAT) $(filter %.filelist,$+) > link.filelist` then
  `$(LD) $(LDFLAGS_KERNEL) $(LDFLAGS_KERNEL_ONLY) -filelist link.filelist $(filter %.o,$+) -o $@ $(LD_KERNEL_LIBS) $(LD_KERNEL_ARCHIVES)`.
- `:32-41`, `:192-232` PRE_LTO path (only `BUILD_STATIC_LINK=1 && USE_LTO=1`): sorts objects by bitcode
  magic `0b17c0de`, does `$(LD) $(ARCH_FLAGS) -r nonlto.o -filelist ltolink.filelist $(LDFLAGS_KERNEL_LTO) -Wl,-object_path_lto,$(TARGET)/justlto.o -o justlto.tmp.o`,
  then the final link. This is the only use of `ld -r` in the kernel link, and it is arm64+LTO only.
- `:137-154` strip: `$(STRIP) $(STRIP_FLAGS) $< -o $@` (kernel.unstripped -> kernel), then
  CTFMERGE/CTFINSERT/CTFDUMP only under `DO_CTFMERGE`. `:157-171` kernel.unstripped = `cp` of the link
  output (+ optional CTF). `:129-134` CTFCONVERT only `ifeq ($(DO_CTFMERGE),1)`.
- `:173-181` dSYM: `$(DSYMUTIL) $(DSYMUTIL_FLAGS) $< -o $@` if `BUILD_DSYM=1`, else just `mkdir`.
- `:252-269` (BUILD_STATIC_LINK only) `.link/kernel.a` via
  `$(LIBTOOL) -ca -filelist link.filelist version.o lastkerneldataconst.o lastkernelconstructor.o -o $@`
  plus `.exp`, `.alias.exp`, `.linkarchives`, `.linkarguments`; `:250,:342`
  `EXTRA_KC_LINKARGS = -Wl,-rename_segment,__LASTDATA_CONST,__LAST`.
- `:271-275` `nonlto.o` from `libsa/nonlto.c` (33 lines) with `CFLAGS_NOLTO_FLAG`.
- `:278-287` `version.o` from `$(OBJPATH)/version.c` = `cp config/version.c.template` + `$(NEWVERS) $@`.
- `:292-309` `xnuVersion` from `RC_DARWIN_KERNEL_VERSION` (make.sh passes it), else `$(PLUTIL) -extract`
  from the SDK's System.kext Info.plist.
- `:311-319` `lastkerneldataconst.o` from `libsa/lastkerneldataconst.c` (50 lines: one page of `0xFF`
  padding in `__DATA,__const` plus `_lastkerneldataconst` / `_lastkerneldataconst_padsize` in
  `__DATA,__data`; `CONFIG_SPTM` define only when SPTM is enabled).
- `:322-341` `lastkernelconstructor.o` from `libsa/lastkernelconstructor.c` (40 lines) with
  `CFLAGS_NOLTO_FLAG`, then `$(SEG_HACK) -s __DATA -n __LASTDATA_CONST -o $${last_file}__ $${last_file}`.
  All three sources are in the tree; nothing is missing there.
- `:393-405` install: `$(INSTALL) $(EXEC_INSTALL_FLAGS)` for the first arch, `$(LIPO) -create` for a
  second; `:445-499` SYMROOT installs with LIPO; `:557-563` Info.plist via NEWVERS and
  `$(PLUTIL) -convert binary1` if `USE_BINARY_PLIST`.

### 1.4 Link inputs generated in `config/` (VERIFIED)

- `config/Makefile:213-219`: `$(OBJPATH)/all-kpi.exp` (generate_linker_exports.sh) and
  `$(OBJPATH)/all-alias.exp` (generate_linker_aliases.sh), built in `do_build_all`. Plain sh/grep/awk/sort.
  **These already work on this host**: the finished run has `all-alias.exp` (113 lines) and `all-kpi.exp`
  (6423 lines) in `obj/RELEASE_X86_64`.
- `config/Makefile:103-111`: per-set `*.symbolset.plist` via `generate_symbolset_plist.sh` then
  `$(PLUTIL) -lint -s $@` (line 108). `:117-119`: `$(OBJPATH)/symbolsets.plist` via
  `generate_combined_symbolsets_plist.sh` then `$(PLUTIL) -convert binary1 -s $@`.
  `symbolsets.plist` is embedded with `-sectcreate __LINKINFO __symbolsets` (MakeInc.def:1131-1143) and is a
  prerequisite of the link (`LDFILES_KERNEL_ONLY`, MakeInc.def:1145).
  **Fails today**: `make[4]: /usr/bin/plutil: No such file or directory`, Error 127 at config/Makefile:117
  in `.scratch/xnu-make/w2d-x86-2/x86_64-graphyx/make.log`.
- `config/Makefile:72-87`: System.kext pseudo-kext symbol sets:
  `$(KEXT_CREATE_SYMBOL_SET) $(ARCH_FLAGS_…) -import $(TARGET)/allsymbols $(MY_EXPORTS_ARGS) -output $@`;
  `:123-124` `allsymbols` = `$(NM) -gj $(OBJPATH)/$(KERNEL_FILE_NAME) | sort -u`; `:126-140`
  `check_all_exports` (kextsymboltool twice); `:150-152` `build_symbol_sets`; `:158-169` install uses
  `$(LIPO) -create` and a bare `lipo -detailed_info` from PATH; `:193-194`
  `do_build_all:: build_symbol_set_plists`, `do_config_all:: build_symbol_sets`.
  `:17-37` sets: BSDKernel IOKit Libkern Mach MACFramework Unsupported Private (+ Kasan, Kcov plists).
  `makedefs/MakeInc.san:15-28` does the same for the san symbolset.
- `libkern/c++/OSKext.cpp:13730, 14054` only *skip* `__LINKINFO`; I found no kernel-side reader of
  `__symbolsets`. INFERENCE: the binary1 conversion is cosmetic for boot; an XML plist in that section boots
  the same. The System.kext pseudo-kexts matter only once real kexts are linked against KPI sets.

### 1.5 The exact x86_64 link command (VERIFIED flag-by-flag from MakeInc.def; assembled by me)

```
clang++ --target=x86_64-graphyx-macosx -nostdlib                       # LD, MakeInc.def:890 + make.sh CXX
  -nostdlib -fapple-kext -Wl,-e,__start                                 # LDFLAGS_KERNEL_GEN :899-912
  -Wl,-sectalign,__TEXT,__text,0x1000 -Wl,-sectalign,__DATA,__common,0x1000 -Wl,-sectalign,__DATA,__bss,0x1000
  -Wl,-sectcreate,__PRELINK_TEXT,__text,/dev/null -Wl,-segprot,__PRELINK_TEXT,r-x,r-x
  -Wl,-sectcreate,__PRELINK_INFO,__info,/dev/null
  -Wl,-pagezero_size,0x0 -Wl,-version_load_command -Wl,-function_starts -Wl,-headerpad,152
  [LTO on: -Wl,-mllvm,-inline-threshold=100 -Wl,-object_path_lto,$(TARGET)/lto.o]     # :1301-1326
  -L$(SDKROOT)/usr/local/lib/kernel -L$(SDKROOT)/usr/local/lib/kernel/platform        # :915-918
  -arch x86_64                                                                         # :333-334
  -Wl,-pie -Wl,-segaddr,__HIB,$(KERNEL_HIB_SECTION_BASE) -Wl,-image_base,$(KERNEL_TEXT_BASE)   # :948-973
  -Wl,-seg_page_size,__TEXT,0x200000 -Wl,-sectalign,__HIB,…,0x1000 (several) -Wl,-sectalign,__DATA,__percpu,0x1000
  -Wl,-rename_section,__DATA,__const,__DATA_CONST,__const -Wl,-segprot,__DATA_CONST,r--,r--
  -Wl,-rename_section,__KLD,__const,__KLDDATA,__const -Wl,-rename_section,__KLD,__cstring,__KLDDATA,__cstring
  -Wl,-segprot,__KLDDATA,rw-,rw- -Wl,-segprot,__KLD,r-x,r-x -Wl,-no_zero_fill_sections
  [LTO on: -rdynamic]                                                                  # LDFLAGS_NOSTRIP_FLAG
  -mmacosx-version-min=$(SDKVERSION)                                                   # :101-103
  -Wl,-add_split_seg_info -Wl,-kernel                                                  # :1122-1129 (x86_64)
  -Wl,-alias_list,$(TARGET)/all-alias.exp
  -Wl,-sectcreate,__LINKINFO,__symbolsets,$(TARGET)/symbolsets.plist -Wl,-segprot,__LINKINFO,r--,r--   # :1131-1143
  -filelist link.filelist lastkerneldataconst.o lastkernelconstructor.o nonlto.o version.o -o kernel.unstripped
  -lcc_kext                                                                            # LD_KERNEL_LIBS :1150
  -L… -lfirehose_kernel                                                                # LD_KERNEL_ARCHIVES :1151
```

- Addresses (`:930-946`): `KERNEL_MIN_ADDRESS 0xffffff8000000000`, `KERNEL_BASE_OFFSET 0x100000`,
  `KERNEL_HIB_SECTION_BASE = base + (slide << 21)`, `KERNEL_TEXT_BASE = HIB base + 0x100000`.
- x86_64 **never** uses `-exported_symbols_list`; `all-kpi.exp` is only a prerequisite there
  (`LDFLAGS_KERNEL_ONLY_CONFIG_RELEASEARM64`, `:1101-1102`, is the only user).
- The driver adds, for a Darwin target (VERIFIED with `clang -###`): `-static` first (because of
  `-fapple-kext`), `-arch x86_64 -macosx_version_min 26.0.0`,
  `-mllvm -disable-atexit-based-global-dtor-lowering -mllvm -enable-linkonceodr-outlining`.
  It does **not** forward `-rdynamic`, and it does not forward `-lcc_kext` (section 4.2).
- Not verified: that ld64 with `-static -kernel` emits `LC_UNIXTHREAD` (not `LC_MAIN`) for this link.
  `Boot/loader/macho.c:177-203` requires `LC_UNIXTHREAD` for the x86_64 kernel. INFERENCE: yes, that is
  ld64's behaviour for static/kernel outputs and it is why ADR-34 says mkkernel is retired once ld64 links.

### 1.6 arm64 differences (VERIFIED in MakeInc.def unless marked)

- `:345-381`: `ARCH_STRING_FOR_CURRENT_MACHINE_CONFIG` defaults to the lowercased arch and **`arm64` is
  rewritten to `arm64e`** (`:372-374`); `BUILD_STATIC_LINK := 1` (`:379`); `ARCH_FLAGS_ARM64 = -arch $(ARCH_STRING…)`.
- `:439-446`: `ARM64_PLKSEG_ADDR = 0xfffffe0004004000`, `ARM64_LINK_ADDR = 0xfffffe0007004000` for the
  macOS layout (`0xfffffff0…` for the other layout); `:471` bakes `VM_KERNEL_LINK_ADDRESS` into CFLAGS.
- `:1034-1068` `LDFLAGS_KERNEL_GENARM64`: `-Wl,-pie -Wl,-static -Wl,-segaddr,__PRELINK_TEXT,… -Wl,-image_base,…`,
  16K sectaligns, `__TEXT,__text` and `__TEXT,__stubs` renamed into `__TEXT_EXEC`, `__HIB` renamed to
  `__HIBDATA`, `__mod_init_func/__mod_term_func/__auth_ptr/__auth_got/__const` into `__DATA_CONST`,
  `-sectcreate` of `__PLK_TEXT_EXEC`, `__PRELINK_DATA`, `__PLK_DATA_CONST`, `__PLK_LLVM_COV`, `__PLK_LINKEDIT`.
- `:1081-1094`: `-segment_order __TEXT:__DATA_CONST:__DATA_SPTM:__LINKEDIT:__TEXT_EXEC:__TEXT_BOOT_EXEC:__KLD:__PPLTEXT:__PPLTRAMP:__PPLDATA_CONST:__LASTDATA_CONST:__LAST:__PPLDATA:__KLDDATA:__DATA:__HIBDATA:__BOOTDATA`
  and segprots (`__PPLTEXT`/`__PPLTRAMP` r-x, `__PPLDATA_CONST`/`__LASTDATA_CONST` r--, `__LAST` r-x). These
  are layout only; KTRR/PPL *enforcement* is code selected by config options
  (`config/MASTER.arm64:19` `config_pmap_ppl`; `config/MASTER.arm64.MacOSX:18-22` `config_sptm…`).
- `:1096-1102`: RELEASE adds `$(LDFLAGS_KERNEL_STRIP_LTO)` and
  `-Wl,-exported_symbols_list,$(TARGET)/all-kpi.exp`.
- `:1122-1129`: `LDFLAGS_KERNEL_ONLY_SUBARCH_arm64e = -Wl,-add_split_seg_info -Wl,-kernel`. **There is no
  `LDFLAGS_KERNEL_ONLY_SUBARCH_arm64`.** ADR-11 wants plain arm64 (no PAC); a plain-arm64 ARCH string would
  get neither `-kernel` nor split-seg info. Needs a patchseries.
- `:1154-1156`: for any machine config other than NONE:
  `LDFLAGS_KERNEL_ONLY += -rdynamic -Wl,-force_load,$(KDKROOT)/System/Library/KernelSupport/lib$(CURRENT_MACHINE_CONFIG).os.$(CURRENT_KERNEL_CONFIG).a`.
  That archive is closed Apple code (KDK). It must be replaced, never used (licence rule; ADR-11; GAP-19).
- `:1161-1186` SPTM/Exclaves add `-lTrustedExecutionMonitor_Kernel -lsptm_xnu` (closed) when enabled;
  `:1193-1208` Tightbeam `-force_load` only if the lib exists (it will not).
- Fixups: `osfmk/arm/arm_init.c:217-218, 288-291` reads `section$start$__TEXT$__thread_starts` and calls
  `rebase_threaded_starts()` for a static kernelcache; `:264-273, 331-333` and
  `osfmk/i386/i386_init.c:595-601` call `kernel_collection_slide()` /
  `kernel_collection_adjust_mh_addrs()` for MH_FILESET collections. I found no `-fixup_chains` or
  `-threaded_starts_section` in `makedefs/` (INFERENCE: the standalone kernel link does not ask for chained
  fixups; a booter that loads the bare kernel at its link address with slide 0 needs none. Not verified:
  how an unslid `-pie -static` arm64 kernel's absolute pointers are represented by ld64 957.1.)
- MH_FILESET: xnu's makefiles never produce one. The repo's `forge kernelcache`
  (`Tools/forge/src/kernelcache.rs`; STATUS GAP-21/WP1.10) writes MH_FILESET collections and
  the loader accepts them (per `Docs/STATUS.md:1102-1108, 1870-1904`; I did not re-read
  kernelcache.rs in this task).

### 1.7 LTO (VERIFIED)

- `MakeInc.def:1301-1326`: `LTO_ENABLED_RELEASE=1`, `DEVELOPMENT=1`, `DEBUG=0`, `KASAN=0`;
  `ifneq ($(BUILD_LTO),) USE_LTO = $(BUILD_LTO)`. `USE_LTO=1` adds `-flto -DBUILT_LTO=1`,
  `LDFLAGS_KERNEL_LTO = -Wl,-mllvm,-inline-threshold=100`, `-Wl,-object_path_lto,$(TARGET)/lto.o`,
  `LDFLAGS_NOSTRIP_FLAG = -rdynamic`, `LDFLAGS_KERNEL_STRIP_LTO = -Wl,-dead_strip,-no_dead_strip_inits_and_terms`,
  `CFLAGS_NOLTO_FLAG = -fno-lto`.
- make.sh passes `KERNEL_CONFIGS=RELEASE` and no `BUILD_LTO` (make.sh:86-98) => objects are bitcode.
- cctools-port ld64 guards LTO with `#ifdef LTO_SUPPORT` (`ld64/src/ld/Options.cpp:4515, 4546`,
  `parsers/lto_file.cpp:25`, read from the pinned commit) and uses the libLTO C API.
  `Tools/toolchain/ld64/build.sh` defines only `HAVE_BCMP/BZERO/BCOPY/INDEX/RINDEX`.
  `Tools/toolchain/llvm/build.sh:59-60` lists no LTO library component.
- Decision needed: `BUILD_LTO=0` on the make line (smallest, objects become Mach-O, and `llvm-nm` then sees
  real undefined libcalls), or build libLTO + `-DLTO_SUPPORT` + `-lto_library`. INFERENCE: take `BUILD_LTO=0`
  for first link and first boot; LTO is an optimisation, not architecture, and can be a later WP.

---

## 2. Every auxiliary tool: required or skippable, what exists, what is missing

Tool lookup (VERIFIED): `makedefs/MakeInc.cmd:227-298` resolves tools with `$(XCRUN) -sdk $(SDKROOT) -find <tool>`
only when the variable's `origin` is undefined, so **each is overridable on the make command line**.
make.sh sets `XCRUN="$FORGE sdk -t $target"`; `Tools/forge/src/xcrun.rs` answers `-find` by
scanning PATH and prints nothing (exit 1) when absent. `MakeInc.cmd:323-329` fixes the SETUP tool paths under
`$(OBJROOT)/SETUP/…`; `:332-352` hard-codes BSD tool paths including `PLUTIL = /usr/bin/plutil` (`:350`);
`:358-378` host tool variables.

Host state after `source /home/user/toolchains/env.sh` (VERIFIED with `command -v`): present: clang,
ld64.lld, llvm-ar, llvm-nm, llvm-strip, llvm-lipo, llvm-libtool-darwin, llvm-objdump, llvm-otool,
llvm-objcopy, dsymutil, llvm-readobj, config, byacc, unifdef, mig, perl, python3, make, csh, install.
Absent: ld64, libtool, lipo, otool, nmedit, ctfconvert, ctfmerge, ctf_insert, ctfdump, plutil, codesign.
`nm`, `strip`, `ld` resolve to `/usr/bin` (GNU binutils). Note `/home/user/toolchains/llvm` is a full LLVM
distribution, larger than the repo's stage-1 component list (`Tools/toolchain/llvm/build.sh:59-60`: clang,
lld, llvm-ar, llvm-nm, llvm-symbolizer, llvm-strip, llvm-objdump, llvm-lipo, llvm-readtapi, llvm-cov,
dsymutil; **no llvm-libtool-darwin**).

| Tool | Where used | Required? / skip variable | make.sh today | Repo has | Missing |
|---|---|---|---|---|---|
| linker (`LD`) | MakeInc.kernel:233-237 | Required. `LD=` overridable | not set => clang++ driver => `/usr/bin/ld` (GNU) | ld64 recipe (incomplete), ld64.lld (unusable) | built ld64 in a cache entry; `LD="clang++ --target=… -nostdlib --ld-path=<ld64>"` |
| setsegname (`SEG_HACK`) | libsa/osfmk/libkern/iokit filelists; MakeInc.kernel:322-341 | **Required, no skip variable** | `/bin/false` (make.sh:71-73) | nothing | native host tool |
| kextsymboltool (`KEXT_CREATE_SYMBOL_SET`) | config/Makefile:72-87,126-140; MakeInc.san:15-28 | Only in `config_all`: skipped by goal `build` instead of `all` | `/bin/false` | nothing | native host tool (needed for System.kext / kext links) |
| installfile (`INSTALL`) | headers, kernel install | Replaced: `INSTALL=install` | `/bin/false` seed + `INSTALL=install` override | coreutils-style `install` from buildtools | nothing for the link; see note below |
| decomment, replacecontents | MakeInc.rule:85-121; MakeInc.kernel:109-112 | Required | built from xnu SETUP by make.sh hostcompat | works | nothing |
| config | setup | Required | seeded with the real `config` | works | nothing |
| newvers.pl (`NEWVERS`) | version.c (MakeInc.kernel:278-287), kext Info.plists (config/Makefile:91-101), kernel Info.plist (:557-563) | **Required** for `version.o`; `NEWVERS=` overridable | not replaced; ADR-69: "version.c does not compile and counts as a failure" | perl exists on this host | native replacement (planned as a `forge` hook in the archived design) |
| plutil (`PLUTIL`) | config/Makefile:108,119; MakeInc.kernel:292-309,557-563 | **Required** for `symbolsets.plist` (link input); `PLUTIL=` overridable; `-extract` use avoided by `RC_DARWIN_KERNEL_VERSION` | not set => `/usr/bin/plutil` missing => Error 127 | nothing | native `-lint` and `-convert binary1` (or a patchseries that keeps XML and lints natively) |
| strip (`STRIP`) | MakeInc.kernel:137-154 | Required for `$(TARGET)/kernel`; `STRIP=` overridable | not set => `forge sdk -find strip` => GNU `/usr/bin/strip` | llvm-strip in stage 1 | pass `STRIP=llvm-strip`. `llvm-strip -S -x a.o -o out` exit 0 on a Mach-O object (VERIFIED); not verified on a `-kernel` image |
| nm (`NM`) | config/Makefile:123-124 (`-gj`) | Only `config_all`; `NM=` overridable | GNU `/usr/bin/nm` | llvm-nm | pass `NM=llvm-nm`; `llvm-nm -gj` works (VERIFIED) |
| lipo (`LIPO`) | install of 2nd arch; config/Makefile:158-169 | Not needed for a single-arch build dir; `LIPO=` overridable | absent | llvm-lipo | `llvm-lipo -create` works; **`-detailed_info` is not implemented** ("unknown argument", VERIFIED) and config/Makefile calls a bare `lipo` |
| libtool (`LIBTOOL`) | MakeInc.kernel:252-269 | Only `BUILD_STATIC_LINK=1` (arm64, forced at MakeInc.def:379 with `:=`; a command-line `BUILD_STATIC_LINK=0` overrides it) | absent | llvm-libtool-darwin only in the local full LLVM | **`llvm-libtool-darwin -ca` fails: "unknown argument '-ca'"** (VERIFIED). Use cctools `libtool` (in the pinned tree, not built by build.sh) or skip the static-link archive |
| dsymutil (`DSYMUTIL`) | MakeInc.kernel:173-181 | `BUILD_DSYM=0` on the command line skips (default `:= 1`, MakeInc.def:408-409) | found on PATH | stage-1 component | nothing; Not verified on a kernel image |
| ctfconvert/ctfmerge/ctf_insert/ctfdump | MakeInc.kernel:129-171 | Auto-skipped: `DO_CTFMERGE := 0` when ctfmerge is not found (MakeInc.cmd:281-286); ADR-21 says no CTF | skipped | n/a | nothing |
| codesign | SETUP tools only | `HOST_CODESIGN=true` | skipped | `forge` has codesign.rs (not needed here) | nothing |
| nmedit, otool, vtable/kxld | not in the kernel link rules | n/a (`CONFIG_KXLD` is a kernel option, config/MASTER:541, not a build tool) | n/a | n/a | nothing |
| unifdef | headers, syscalls.master (MakeInc.rule:89-99,553-559) | Required (pre-link) | on PATH | works | nothing |
| json compilation db | MakeInc.kernel:102-106, `-MJ` in rules | not a link dependency | works with clang | - | nothing |
| lastkerneldataconst/constructor, nonlto | MakeInc.kernel:271-341 | Required | never reached | sources in tree | only setsegname |
| sysctl | MakeInc.top:301, Makefile:196-198 | overridden by `MEMORY_SIZE`, `SYSCTL_HW_*` | warnings only (log lines 1-5) | - | cosmetic |

Note on `INSTALL=install`: xnu's defaults are `-c -S -m …` (MakeInc.def:1356-1359); make.sh overrides the
flag variables to plain `-m` forms (make.sh:86-98), so the non-installfile `install` works. That is a sound
substitution, not a stub.

**Licence hazard (VERIFIED mechanism):** `forge sdk -find nm`/`-find strip` return the first PATH hit, which on
this host is GNU binutils. They must never be reached: pass `NM=`, `STRIP=`, `LIPO=`, `LIBTOOL=`,
`DSYMUTIL=`, `PLUTIL=`, `NEWVERS=`, `LD=` explicitly from make.sh, or make `forge sdk -find` map the Apple tool
names to the stage-1 LLVM/cctools tools and refuse anything outside the toolchain cache.

### 2.1 Can xnu's own SETUP tools be built for a Linux host? (VERIFIED by reading the sources)

SETUP Makefiles compile with `$(HOST_CC) -isysroot $(HOST_SDKROOT) -mmacosx-version-min=$(HOST_OS_VERSION)` and
sign with `$(HOST_CODESIGN)`; make.sh already neutralises those and supplies `hostcompat/libc.h`, `host.h`
(make.sh:54-56), which is why `decomment` and `replacecontents` build.

- `SETUP/setsegname/setsegname.c` (276 lines): includes `<libc.h>`, `<mach-o/swap.h>`; uses `vm_offset_t`,
  `vm_size_t`, `boolean_t`, `OSSwapInt32`, `MAP_FILE`, `getprogname`, `typeof`. It calls **no** libmacho
  function; the need is headers and types only. Semantics: mmap the object, for every `LC_SEGMENT(_64)`
  section without `S_ATTR_DEBUG` rewrite `segname` (`-s old` filter, `-i ignore`, `-n new`, `-o out`).
- `SETUP/kextsymboltool/kextsymboltool.c` (975 lines): includes `<libc.h>`, `<mach/mach_init.h>`,
  `<mach-o/arch.h>`, `fat.h`, `loader.h`, `nlist.h`, `swap.h`, `<uuid/uuid.h>`; uses `NXArchInfo` (own table
  at 465-483), `NXGetLocalArchInfo` (527), `uuid_generate` (735), `mach_vm_round_page` (748, 786), and
  `swap_mach_header_64` / `swap_segment_command_64` / `swap_symtab_command` / `swap_uuid_command` /
  `swap_nlist(_64)` (only executed for foreign byte order, but they must link). Makefile adds `-lstdc++`.
- `SETUP/installfile/installfile.c`: `<copyfile.h>` `fcopyfile(…, COPYFILE_DATA)`, `futimes`, `sysexits.h`.
- Header availability: `Kernel/xnu/EXTERNAL_HEADERS/mach-o/` has `fat.h`,
  `fixup-chains.h`, `loader.h`, `nlist.h`, `reloc.h`, `stab.h`, `arm/`, `arm64/`, `x86_64/` but **no
  `swap.h` or `arch.h`**; `EXTERNAL_HEADERS/architecture/byte_order.h` exists. cctools-port carries
  `include/mach-o/swap.h`, `arch.h` and libmacho (APSL-2.0) but is not fetched (`build/vendor` holds only
  bmake, byacc, chimerautils, unifdef).

Blockers therefore: (a) host Mach-O/mach headers and typedefs, (b) `uuid_generate` (libuuid on Linux is
BSD-3-Clause, or generate from `getrandom`), (c) libmacho `swap_*` and `NXGetLocalArchInfo`,
(d) `mach_vm_round_page`, (e) `copyfile.h`, (f) the SETUP Makefiles' macOS flags.

INFERENCE / recommendation: two sound options. (A) Build the pristine xnu sources against a small host
compatibility layer (extend `hostcompat/` with a self-contained `mach-o/swap.h`, `mach-o/arch.h`,
`mach/mach_init.h`, `uuid/uuid.h` written by us, BSD-2). (B) Implement them as our own tools, which the
archived design already names: `Docs/design/archive/SYSTEM-DESIGN.md:887-898` plans
`Tools/xnu-setup/` (kextsymboltool, setsegname, decomment, installfile, replacecontents). `forge` already has a
Mach-O reader (`Tools/forge/src/macho.rs`), so `setsegname` is a small, fully-real tool
either way. (A) keeps Apple's exact semantics and tracks upstream; (B) removes perl/`libc.h` shims. Either
is a real implementation; seeding `false` is not.

---

## 3. Linker choice

### 3.1 ld64.lld 21.1.6 (VERIFIED by running `/home/user/toolchains/llvm/bin/ld64.lld`)

`ld64.lld --help` saved at `/tmp/claude-0/s/158806692692/scratchpad/ld64lld-help.txt`.

- Listed in help: `-alias`, `-exported_symbols_list`, `-sectcreate`, `-pagezero_size`, `-sectalign`,
  `-segprot`, `-rename_section`, `-rename_segment`, `-headerpad`, `-function_starts`, `-object_path_lto`,
  `-mllvm`, `-dead_strip`, `-pie`, `-e`, `-filelist`, `-force_load`, `-platform_version`, `-fixup_chains`,
  `-export_dynamic`, `-order_file`.
- Not listed: `-kernel`, `-static`, `-r`, `-alias_list`, `-segaddr`, `-image_base`, `-seg1addr`,
  `-seg_page_size`, `-segment_order`, `-version_load_command`, `-no_zero_fill_sections`,
  `-add_split_seg_info`, `-preload`, `-kext`.
- Empirical, on a tiny `x86_64-graphyx-macosx` object built with `-mkernel -nostdlibinc -ffreestanding`:
  - `-kernel` => `error: unknown argument '-kernel'`, exit 1.
  - `-static`, `-r`, `-alias_list`, `-image_base`, `-segaddr`, `-seg_page_size`, `-no_zero_fill_sections`,
    `-segment_order`, `-preload` => `warning: Option … is not yet implemented. Stay tuned...`, exit 0,
    option has no effect.
  - `-version_load_command`, `-add_split_seg_info`, `-kext` => "undocumented. Should lld implement it?".
- Conclusion: it cannot place `__HIB` at a fixed address, cannot set the image base, cannot produce a static
  kernel image, cannot apply the alias list, and rejects `-kernel`. This matches ADR-34
  (`Docs/DECISIONS.md:396-425`) and `Boot/mkkernel/mkkernel.c:4-10`, which exists only to
  move ld64.lld-linked *test* kernels and "is removed when Apple ld64 links the test kernels".
  Using mkkernel on real xnu would be a forbidden shortcut: it refuses any image with absolute pointers.

### 3.2 Apple ld64 (cctools-port) is the path of record (VERIFIED)

- ADR-04 (`Docs/DECISIONS.md:47-53`): Apple ld64 "for fully static executables and for the kernel and
  kernelcache links". `Kernel/README.md` says the kernel link "needs Apple ld64 (-kernel, -alias_list)".
- Pin (`VENDORS`): cctools-port tag `1035.1.102-ld64-957.1`, commit
  `ef969083aecf77dee1814d6961a06b88af23edef`, `fetch = true`, path `build/vendor/cctools-port`;
  libdispatch `swift-6.4.3-RELEASE`, commit `2017c8a7ed86a201604cec55cd648b725afadab5`.
- I fetched `ld64/src/ld/Options.cpp` at that commit (scratch only). Every option xnu passes is parsed:
  `-kernel` 2687, `-static` 2654, `-r` 2450/2680, `-alias_list` 3676, `-exported_symbols_list` 3009,
  `-image_base` 2949, `-segaddr` 3253, `-seg_page_size` 3841, `-segment_order` 4151,
  `-no_zero_fill_sections` 3876, `-add_split_seg_info` 4255, `-rename_section` 4114, `-rename_segment` 4121,
  `-version_load_command` 3937, `-function_starts` 3941, `-headerpad` 3536, `-sectcreate` 2923,
  `-segprot` 3290, `-sectalign` 2518/3344, `-pagezero_size` 3303, `-object_path_lto` 3959, `-mllvm` 3827,
  `-no_dead_strip_inits_and_terms` 3520, `-force_load` 2869, `-macosx_version_min` 2624, `-pie` 3747,
  `-filelist` 2965, `-dead_strip` 2502/3514, `-fixup_chains` 4314, `-threaded_starts_section` 4302,
  `-kext` 2683, `-lto_library` 2734. Parsing is not proof of a correct kernel link; that is only shown by
  doing it.
- State in the repo:
  - `Tools/toolchain/ld64/manifest.toml`: `state = "incomplete"`, no `recipe`.
  - `Tools/toolchain/ld64/build.sh` (118 lines): compiles `cctools/ld64` only
    (`src/**/*.cpp` except `src/other`, `src/**/*.c`), `-std=gnu++20 -fblocks -O2 -w`, requires
    `DISPATCH_INCLUDE`/`DISPATCH_LIB`, installs only `bin/ld64`. No `-DLTO_SUPPORT`. No cctools `misc/`
    tools (`libtool`, `lipo`, `strip`, `nmedit`, `seg_hack`, `ctf_insert`), which need libmacho + libstuff.
  - `Tools/toolchain/ld64/_PROVENANCE` still says "The tree is not fetched or built yet".
  - `Tools/toolchain/libdispatch/manifest.toml`: `incomplete` ("builds and runs … but it
    is not wired into a cache entry").
  - `Tools/toolchain/stage1.sh` builds only LLVM into `build/toolchain/<key>`.
  - `Docs/STATUS.md:1917-1950` (WP1.4a): with libdispatch, `ld64 -arch x86_64 -static -e _main`
    produced a static x86_64 executable and `-kext` a kext bundle; "Still open: wiring the pair into a cache
    entry, the kext bundle link inside forge, and Tests/forge/upward-link (GAP-66)".
  - Locally: `build/vendor` has neither cctools-port nor libdispatch; `build/toolchain` has only the
    buildtools entry. So nothing of ld64 exists on this machine right now.
- Interesting detail: cctools `misc/` contains `seg_hack`, the ancestor of xnu's `setsegname`
  (`cctools/misc/Makefile.am` bin_PROGRAMS: checksyms lipo size strings nm libtool … seg_hack …
  strip nmedit … ctf_insert …). Not verified: flag compatibility between `seg_hack` and `setsegname -s/-i`.

### 3.3 What remains to wire ld64 (INFERENCE, ordered)

1. `forge` vendor fetch of cctools-port and libdispatch at the pinned commits (network needed).
2. libdispatch cache entry (`libdispatch.a` + headers + BlocksRuntime) keyed by `key.sh`.
3. ld64 cache entry consuming it; add `recipe` and flip both manifests when `Tests/forge/upward-link` passes.
4. Extend stage 1 so `clang` finds it: either install as `<toolchain>/bin/ld64` and pass
   `--ld-path=<abs>` in `LD` (VERIFIED honoured for an existing path), or teach the wrapper/`forge sdk -find ld`.
5. Decide LTO (section 1.7).
6. Build cctools `libtool` (needed for arm64 `.link/kernel.a`, since `llvm-libtool-darwin` rejects `-ca`)
   or override `BUILD_STATIC_LINK=0`.

---

## 4. corecrypto and `-lcc_kext`: the link-time contract only

### 4.1 How xnu expects corecrypto (VERIFIED)

- Apple's model is split:
  (a) a small built-in set compiled into the kernel from `osfmk/corecrypto/*.c` (29 `standard` units in
  `osfmk/conf/files`), and (b) the rest delivered at runtime by `corecrypto.kext`, which calls
  `register_crypto_functions()` (`libkern/libkern/crypto/register_crypto.h:284`) to fill `g_crypto_funcs`
  (`libkern/crypto/register_crypto.c:35-44`, NULL until registered) and `register_and_init_prng()`
  (`osfmk/prng/prng_random.c:332-349`).
- GRAPHYX: `VENDORS` prunes `osfmk/corecrypto/*` (44 files) and
  `EXTERNAL_HEADERS/corecrypto/*` (42); patch `osfmk-conf-without-corecrypto` in
  `Manifests/xnu/patches/series` removes the 29 lines with the stated reason "the kernel
  gets its corecrypto symbols from that component's objects at link time".
  `Manifests/xnu/manifest.toml` lists `deps internal = ["libcc_kext"]`.
  ADR-12 / ADR-63 (`Docs/DECISIONS.md:116-157, 693-761`): own implementation, interface =
  `Kernel/libcc_kext/include/corecrypto/`, gate `Tools/ci/check-corecrypto-contract.sh`.
- So the contract has three parts:
  1. **Static definitions** for everything the 29 pruned units defined and the kernel references directly:
     `cc_clear`, `cc_cmp_safe`, `cc_abort`/`cc_try_abort`, `cccbc_*`, `ccdrbg_*` + `ccdrbg_factory_nisthmac`,
     `ccdigest_init/update/final_64be`, `ccgcm_*` (+ gf_mult), `cchkdf`, `cchmac_init/update/final/cchmac`,
     `ccsha256_di`/`ccsha512_di`, and the **data** symbols `ccsha256_ltc_di`, `ccsha512_ltc_di`
     (`osfmk/prng/prng_random.c:162, 196`). Direct call-site census over xnu `.c/.cpp`: `cc_clear` 48,
     `cchmac_update` 30, `cccbc_init` 10, `cchmac_init` 8, `cchmac_final` 8, `cc_rand_generate` 8,
     `cc_cmp_safe` 8. In the 913 compiled objects of the last run the directly-undefined cc symbols were
     `_cc_clear _cc_cmp_safe _cchmac_final _cchmac_init _cchmac_update _ccsha256_di` (incomplete: the
     crypto consumers in bsd/ and libkern/ failed to compile, and bitcode hides some references).
  2. **Runtime registration**: something must call `register_crypto_functions(&table)` and
     `register_and_init_prng(ctx, funcs)` during startup, because libkern's wrappers dereference
     `g_crypto_funcs` (56 function/descriptor fields, `register_crypto.h`). libcc_kext exposes the table
     (`Kernel/libcc_kext/src/table/g_crypto_funcs.c`, behind
     `cckeckext_crypto_functions()` in `<corecrypto/cckext.h>`) but **I found no call to either
     registration function anywhere in `Kernel/libcc_kext/src`** (grep hit only comments). With the provider
     linked in rather than loaded as a kext, no kext start routine exists to do it.
  3. **Freestanding closure**: `Docs/design/LIBCC_KEXT-PROGRESS.md:27` states the
     archive's undefined set is `memcmp memcpy memmove memset strlen` only, all of which xnu defines.
     `Kernel/libcc_kext/src/glue/stack_guard.c:34` has an `__attribute__((constructor))`; with
     `-rename_section __DATA,__mod_init_func` (arm64) and xnu's own constructor walk this needs a look by
     the owner (INFERENCE: xnu runs `__mod_init_func` entries in `kernel_startup`/OSRuntime, order vs
     early crypto use is not verified).

### 4.2 `-lcc_kext` (VERIFIED)

- `MakeInc.def:1150` `LD_KERNEL_LIBS = -lcc_kext`.
- `clang -### … -lcc_kext`: with a `-resource-dir` lacking `lib/darwin/libclang_rt.cc_kext.a` the argument
  disappears from the linker line with no diagnostic; after creating that file the driver passes its
  absolute path. `strings` on the clang binary shows `-lcc_kext`, `libclang_rt.cc_kext.a`.
  Upstream at the pinned LLVM commit: `clang/lib/Driver/ToolChains/Darwin.cpp:2886-2909`
  (`DarwinClang::AddCCKextLibArgs`); `compiler-rt/cmake/Modules/CompilerRTDarwinUtils.cmake:470-503` builds
  `clang_rt.cc_kext` = builtins (+ some profile sources) for kernel use.
- `/home/user/toolchains/llvm/lib/clang/21/lib` contains only `x86_64-unknown-linux-gnu`; there is no
  `lib/darwin`. ADR-70's runtimes are host asan/ubsan/profile.
- Consequences:
  - A real `libclang_rt.cc_kext.a` (Apache-2.0 WITH LLVM-exception; compiler-rt builtins compiled
    `-mkernel` for x86_64 and arm64 Mach-O, e.g. `__udivti3`, `__umodti3`, `__divti3`, …) must be produced
    by stage 1 into the resource dir. Whether xnu needs any builtin on x86_64 is only knowable from the
    non-LTO undefined list (Not verified).
  - The corecrypto archive must be passed another way: add it to `LD_KERNEL_ARCHIVES` by absolute path on
    the make command line (command-line variables override the makefile's `=`), e.g.
    `LD_KERNEL_ARCHIVES="-L<sdk>/usr/local/lib/kernel -lfirehose_kernel <path>/libcc_kext.a"`, or rename the
    installed archive (e.g. `libcorecrypto_kernel.a`) to avoid the reserved name altogether. Fix the
    manifest comment.

---

## 5. Other link inputs

- **libfirehose_kernel.a** (`MakeInc.def:1151`, searched in `$(SDKROOT)/usr/local/lib/kernel`, `:915-918`).
  Not in the tree (GAP-16, `Docs/STATUS.md:1076-1085`). The kernel side has only
  `libkern/firehose/{chunk_private.h, firehose_types_private.h, ioctl_private.h, private.h, tracepoint_private.h}`;
  `firehose_buffer_private.h` is missing and is included by `libkern/c++/OSKext.cpp`, `libkern/os/log.c`,
  `bsd/kern/subr_log.c` (three of the compile failures). The library must define
  `__firehose_buffer_create`, `__firehose_buffer_tracepoint_reserve`, `__firehose_buffer_tracepoint_flush`,
  `__firehose_buffer_push_to_logd`, `__firehose_merge_updates`, `__firehose_kernel_configuration_valid`;
  the kernel supplies `__firehose_allocate`, `__firehose_critical_region_enter/leave`.
  Source of record: swift-corelibs-libdispatch (Apache-2.0) at the pinned commit; HTTP 200 for
  `src/firehose/firehose_buffer.c` (45,408 bytes), `os/firehose_buffer_private.h` (4,614),
  `src/firehose/firehose_buffer_internal.h`, `src/firehose/firehose_inline_internal.h`.
  Archived plan (`Docs/design/archive/SYSTEM-DESIGN.md:1422-1462`): `Kernel/libfirehose_kernel` compiling
  `firehose_buffer.c` with `-DKERNEL=1 -DDISPATCH_USE_DTRACE=0 -DOS_ATOMIC_CONFIG_MEMORY_ORDER_DEPENDENCY=1`.
  Not verified: that the open libdispatch's `firehose_buffer.c` matches the firehose chunk ABI of
  xnu-12377 headers; expect a small patchseries series on our side of the library.
- **compiler-rt builtins**: section 4.2.
- **libkmod.a**: not a kernel link input (section 1.1). Needed later for kexts (`_start`/`_stop` glue).
- **lastkerneldataconst / lastkernelconstructor / nonlto / version**: sources present; blocked only by
  setsegname and newvers.
- **.exports / .alias_list generation**: works today (section 1.4).
- **assym.s / genassym**: no extra tool (section 1.2).
- **symbolsets.plist**: blocked by plutil (section 1.4).
- **Linker-defined symbols** seen in the undefined census (`___dso_handle`, `__mh_execute_header`) come from
  ld64 itself.
- **Undefined-symbol census** (`llvm-nm -A` over the 913 objects of the last run): 568 symbols undefined and
  defined nowhere, dominated by units that failed to compile (IOKit, OSKext, pexpert, aes/des, gss, os_log).
  Not a link verdict; rerun with `BUILD_LTO=0` once the compile frontier is closed. The archived design's
  acceptance artifact is an `undefs.txt` that must be empty.
- **arm64 board library** `lib$(MACHINE).os.$(CONFIG).a`: section 1.6. ADR-11
  (`Docs/DECISIONS.md:102-114`): VIRTBOARD board derived from VMAPPLE, arm64 not arm64e, no PAC, classic pmap,
  own code in place of Apple's closed board library. The archive's required symbol set is unknown until an
  arm64 link is attempted and its undefined list read (Not verified: which symbols; candidates include the
  `rorgn_*` family declared in `osfmk/arm64/amcc_rorgn.h:42-45`, INFERENCE).
- **Booter contract for the product** (`Boot/loader/macho.c:36-51, 177-203`): PA = VA -
  `0xffffff8000000000` (x86_64) / VA - `0xfffffe0000000000` (arm64), image below 4 GB, entry from
  `LC_UNIXTHREAD`. xnu's default link addresses satisfy this with slide 0 (x86_64 `__HIB` at
  `0xffffff8000100000`, text at `0xffffff8000200000`; arm64 at `0xfffffe0007004000`). The x86_64 kernel is
  linked `-pie`; with slide 0 no relocation pass is required (INFERENCE; KASLR is a later item).

---

## 6. Ordered work list

### A. To a linked x86_64 kernel

1. **Close the compile frontier** (other lane): 111 failing units, including the three firehose consumers
   and the bsd/libkern crypto wrappers. Add `BUILD_LTO=0` to `Kernel/make.sh` so objects are Mach-O and the
   undefined census is exact.
2. **Stage-1 Apple ld64**: fetch cctools-port + libdispatch at the pins; libdispatch cache entry; ld64 cache
   entry; manifests get `recipe`, flip state on `Tests/forge/upward-link`; refresh `_PROVENANCE`.
   Pass `LD="clang++ --target=$target-macosx -nostdlib --ld-path=<cache>/bin/ld64"` from make.sh.
   Gate: a `clang -###` check that the linker path is inside the toolchain cache, never `/usr/bin/ld`.
3. **Native host tools replacing the `false` seeds** (`Tools/xnu-setup/` per the archived design):
   `setsegname` first (blocks libsa/osfmk/libkern/iokit filelists and lastkernelconstructor), then
   `kextsymboltool`. Remove the `false` seeds from make.sh:71-73 in the same change.
4. **Native `newvers` and `plutil`**: `NEWVERS=` (token substitution into version.c and Info.plists from
   `xnuVersion` and the RC_* environment) and `PLUTIL=` (`-lint`, `-convert binary1`); natural homes are
   `forge` subcommands. Unblocks `version.o` and `symbolsets.plist`.
5. **Explicit tool variables in make.sh**: `NM=llvm-nm STRIP=llvm-strip LIPO=llvm-lipo DSYMUTIL=dsymutil`
   (or `BUILD_DSYM=0` for the first link), so GNU binutils are unreachable. Add a check that fails the run
   if any resolved tool lives outside the toolchain/buildtools caches.
6. **`libclang_rt.cc_kext.a`**: add darwin kext builtins (x86_64, arm64) to stage 1's resource dir.
7. **corecrypto wiring** (contract for the owner): archive passed by path via `LD_KERNEL_ARCHIVES` (not
   `-lcc_kext`), the 29-unit built-in symbol set defined, and a startup call to
   `register_crypto_functions()` + `register_and_init_prng()`; correct the manifest comment.
8. **libfirehose_kernel**: new component from pinned libdispatch `src/firehose`, installs
   `usr/local/lib/kernel/libfirehose_kernel.a` and `usr/local/include/kernel/os/firehose_buffer_private.h`
   into the SDK root that make.sh's `forge sdk` reports.
9. **First link with goal `build`** (skips `config_all`): iterate the ld64 undefined list to empty; record
   it as the gate artifact. Check the product: `MH_EXECUTE`, `LC_UNIXTHREAD`, `__HIB` at
   `0xffffff8000100000`, `__TEXT` at `0xffffff8000200000`, `__KLD`/`__LAST` segments present.
10. **Then goal `all`**: `allsymbols`, System.kext pseudo-kext symbol sets (kextsymboltool), strip, install.
    Fix the bare `lipo -detailed_info` use in config/Makefile:158-169 only if the install phase is needed.
11. **Retire `Boot/mkkernel`** for Mach-O test kernels once ld64 links them (ADR-34), and boot the real
    kernel through `Boot/loader` (other lane).

### B. Then arm64

12. **VIRTBOARD machine config** (ADR-11) as a patchseries: plain `arm64` ARCH string (stop the `arm64` ->
    `arm64e` rewrite at MakeInc.def:372-374), add `LDFLAGS_KERNEL_ONLY_SUBARCH_arm64 = -Wl,-add_split_seg_info -Wl,-kernel`,
    select `config_pmap_ppl` off / classic pmap, SPTM and Exclaves off.
13. **`librvvirt.a`**: our board library; patchseries MakeInc.def:1154-1156 so the `-force_load` points at it
    instead of `$(KDKROOT)/…/lib$(MACHINE).os.$(CONFIG).a`. Symbol set comes from the first arm64 undefined list.
14. **Static-link archive**: build cctools `libtool` (`-ca -filelist`) or pass `BUILD_STATIC_LINK=0`;
    `llvm-libtool-darwin` is not a drop-in.
15. **arm64 link flags on ld64**: `-exported_symbols_list all-kpi.exp` (RELEASE), `-segment_order`, 16K
    alignment, `__TEXT_EXEC` renames; verify the product against `Boot/loader/macho.c` (LC_UNIXTHREAD,
    base `0xfffffe0007004000`).
16. **Kernel collection**: package with `forge kernelcache` (MH_FILESET) once kexts exist; decide whether the
    bare kernel or a fileset is what the loader boots first.

---

## 7. Commands run for the VERIFIED claims (all exit statuses as observed)

- `ld64.lld --help` (exit 0); `ld64.lld -arch x86_64 -kernel …` => `error: unknown argument '-kernel'` (exit 1);
  the "not yet implemented" options (exit 0 with warnings).
- `clang --target=x86_64-graphyx-macosx -### -nostdlib -fapple-kext … -lcc_kext -lfirehose_kernel` with and
  without `--ld-path=` and with two `-resource-dir` variants (exit 0).
- `llvm-strip -S -x a.o -o a.stripped.o` (exit 0); `llvm-nm -gj a.o` (exit 0);
  `llvm-libtool-darwin -ca -filelist fl.txt -o k.a` => `unknown argument '-ca'` (exit 1);
  `llvm-lipo -create a.o -output fat.o` (exit 0); `llvm-lipo -detailed_info fat.o` =>
  `error: unknown argument '-detailed_info'`.
- `llvm-nm -A` over the 913 objects of `.scratch/xnu-make/w2d-x86-2` (read-only).
- `curl` of single files from the pinned cctools-port, llvm-project and swift-corelibs-libdispatch commits
  into the scratchpad (HTTP 200).
- No build of xnu, ld64, libdispatch or any repo component was run in this task. Nothing here is reported
  as "passing"; every item in section 6 is work to do.
