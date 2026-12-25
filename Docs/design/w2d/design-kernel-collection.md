<!-- SPDX-License-Identifier: BSD-2-Clause -->
<!-- Copyright (c) 2026 The GRAPHYX Authors -->

# W2d design: how kexts reach a booting xnu (the kernel collection builder and the loader's part)

Design date 2026-12-17. Repository `the repository root`, branch `wave-2d-boot`, xnu
`Kernel/xnu` (xnu-12377.121.6). Design only: nothing in the repository was edited or
built. Three small link experiments ran in the session scratchpad with the stage-1
LLVM and the repository's Apple ld64 957.1 cache entry
(`build/toolchain/ld64-3841dfb6.../usr/bin/ld64`); their results are quoted where used.

Conventions:

- **VERIFIED** = read in source (file:line given) or shown by a quoted experiment.
- **INFERENCE** = follows from verified facts but was not demonstrated by a run.
- Paths without a prefix are relative to `the repository root`; `xnu/` means
  `Kernel/xnu/`; `dyld/` means `Libraries/dyld/` (Apple dyld-1378, APSL-2.0, vendored).
- "Builder" is the host program that writes the collection; "loader" is `Boot/loader`.

---

## 0. Summary

xnu-12377 has no kext linker (`CONFIG_KXLD` is off in every `MASTER.<arch>`,
`xnu/config/MASTER:541`). A kext reaches the kernel only as a member of an
`MH_FILESET` boot kernel collection whose `__PRELINK_INFO,__info` plist describes it,
with every symbol already bound, every pointer already final, and every C++ vtable
already patched. On x86_64 the booter maps the whole collection and passes the physical
address of its header in `boot_args->KC_hdrs_vaddr`; the kernel then registers the kexts
and starts them on demand. On arm64 the collection header must sit at the kernel's link
address and the kernel's own segments must be regrouped with the kexts' segments.

Decision in brief:

1. The builder is ours, in Rust, as a new host crate `Tools/kernelcache/` (binary
   `kernelcache`), because ADR-50 still freezes `Tools/forge` (ADR-72, accepted
   2026-12-17, cites the freeze as in force); the container writer `forge kernelcache` is
   removed, which the freeze allows. Apple's open-source kernel collection
   builder (`dyld/kernel-collection-builder/AppCacheBuilder.cpp`, APSL) and xnu's kxld
   are its reference specification, not its code.
2. First target (x86_64): the kernel member is not moved, kexts are laid out whole
   (one delta each) above it, all pointers are written final for slide 0, and no
   chained fixups are emitted. Each step is observable on COM1.
3. Second target (arm64): the same tool gains split-segment relocation so the kernel's
   and kexts' segments can be regrouped as `arm_vm_init` requires, and the loader maps
   the collection header at `VM_KERNEL_LINK_ADDRESS`.
4. Chained fixups (KASLR) are a later, separate step; the internal fixup ledger is
   designed for it from the start.
5. Two boot-time readers besides OSKext shape every member: `kalloc_type` walks each
   member's `__DATA_CONST,__kalloc_type`/`__kalloc_var` sections and `LC_UUID` (2.10),
   and OSKext frees the collection's top-level `__LINKEDIT` with `ml_static_mfree` and
   panics if it is missing (2.11). The builder keeps the first and isolates the second.

---

## 1. Scope and non-goals

In scope:

- The on-disk contract xnu-12377 accepts at boot for the primary (boot) collection on
  x86_64 and arm64, established from source.
- The builder: inputs, algorithm, outputs, validation, tests, where it lives, how it is
  built and how its output reaches the ESP.
- The loader's part: mapping a collection and the `boot_args` and device-tree fields it
  implies.
- The input contract for kexts (how a kext must be compiled and linked to be accepted).

Non-goals (each is a later work item, named so that nothing here pretends to cover it):

- KASLR (non-zero slide). Slide is 0 on both architectures; `kslide = 0`.
- Pageable (system) and auxiliary collections, `kernelmanagerd`, on-target `kmutil`,
  third-party kext policy (archived S09 W3 items).
- Code signing of collections and arm64e pointer authentication (VIRTBOARD is plain arm64,
  ADR-11).
- Kext unloading.
- DriverKit dexts.
- The platform kexts themselves (boot-path X8/A5); this design only delivers them.
- Building xnu or linking it; that is the link-tool work running in parallel.

---

## 2. The contract xnu imposes

### 2.1 x86_64 boot sequence that touches the collection

| # | What happens | Where | Kind |
|---|---|---|---|
| C1 | `vstart` checks `Version >= 2 && Revision >= 1 && KC_hdrs_vaddr != 0` and calls `i386_slide_and_rebase_image(ml_static_ptovirt(KC_hdrs_vaddr))`. `ml_static_ptovirt` ORs in `VM_MIN_KERNEL_ADDRESS`, so **`KC_hdrs_vaddr` is a physical address** despite its name. This runs before `PE_init_platform` (769) and `Idle_PTs_init` (772), i.e. on the bootstrap page tables. | `xnu/osfmk/i386/i386_init.c:743-752,769,772`; `xnu/osfmk/i386/machine_routines.c:131-136` | VERIFIED |
| C2 | `i386_slide_and_rebase_image` returns at once unless the kernel's own header has `MH_DYLIB_IN_CACHE` (0x80000000) set. | `i386_init.c:638-641`; `xnu/libkern/libkern/kernel_mach_header.h:91`; `xnu/EXTERNAL_HEADERS/mach-o/loader.h:225` | VERIFIED |
| C3 | Slide = address of the kernel's `_mh_execute_header` minus the vmaddr of the kernel's **first** load command, which must be an `LC_SEGMENT_64` and is assumed to be `__TEXT`. | `i386_init.c:647-650` | VERIFIED |
| C4 | Apple ld64 957.1 puts `__TEXT` first in load-command order even when `-segaddr __HIB` places `__HIB` lower. Experiment: `-static -kernel -pie -segaddr __HIB 0xffffff8000100000 -image_base 0xffffff8000200000` gave LC 0 `__TEXT` 0xffffff8000200000, LC 2 `__HIB` 0xffffff8000100000; the image carries local relocations and `LC_SEGMENT_SPLIT_INFO`. So C3 holds for an unmoved kernel with slide 0. | scratchpad experiment `h.c` | VERIFIED (experiment) |
| C5 | The header at `KC_hdrs_vaddr` must be `MH_FILESET` (assert). `PE_set_kc_header(KCKindPrimary, kc_mh, slide)` records it and sets the collection base pointer to the lowest vmaddr among the collection header's **top-level** `LC_SEGMENT_64`s plus slide. | `i386_init.c:656-659`; `xnu/pexpert/gen/kcformat.c:79-104` | VERIFIED |
| C6 | `kernel_collection_slide(kc_mh, base_pointers)`: finds the top-level `__TEXT`, `__LINKEDIT` and `LC_DYLD_CHAINED_FIXUPS`; **returns 0 at once when there is no `LC_DYLD_CHAINED_FIXUPS`**. Otherwise it walks one chain per page (multi-start pages return 1, "FIXME") and writes `basePointers[cacheLevel] + target` into each location. | `xnu/osfmk/mach/dyld_kernel_fixups.h:211-325` (return at 273-275, multi at 312-314, value at 120-122) | VERIFIED |
| C7 | `kernel_collection_adjust_mh_addrs(kc_mh, slide, ...)`: for every `LC_FILESET_ENTRY` it takes `mh = fse->vmaddr + adj` and adjusts that member's segments, sections and **symbol table** in place; it then adds `adj` to every top-level segment and records `kc_highest_nonlinkedit_vmaddr`. With `adj = 0` the values do not change but every location is still read and written, so each member header and each member's symbol table must be mapped and writable at that point. | `dyld_kernel_fixups.h:394-500` (431), `:333-390` | VERIFIED |
| C8 | The member's symbol table address is computed as `linkedit.vmaddr + symtab.symoff - linkedit.fileoff`. Every member's `LC_SYMTAB` offsets and its `__LINKEDIT` `fileoff` must therefore be in the same (collection) file coordinates. | `dyld_kernel_fixups.h:378` | VERIFIED |
| C9 | `kc_highest_nonlinkedit_vmaddr` bounds `ml_static_verify_page_protections`: a static address is valid only below it. Top-level non-`__LINKEDIT` segments must therefore reach at least the end of the kexts. | `i386_init.c:623,673`; `machine_routines.c:162-169` | VERIFIED |
| C10 | `i386_vm_init` derives kernel ranges from the kernel's own header and sets `vm_kernel_slid_top = vm_slinkedit` for a fileset. With the kernel's `__LINKEDIT` below the kexts this makes `VM_KERNEL_IS_SLID` false for kext addresses; with slide 0 unsliding is the identity, so the effect is cosmetic. | `xnu/osfmk/i386/i386_vm_init.c:326-336,403-431` | VERIFIED (code), effect INFERENCE |
| C11 | `physfree = kaddr + ksize`; the static map covers everything up to it and memory above it is handed to the VM. The whole collection must lie inside `[kaddr, kaddr + ksize)`. | `i386_init.c:723-724` (boot-path E5) | VERIFIED |

### 2.2 Reading the collection (both architectures)

| # | What happens | Where | Kind |
|---|---|---|---|
| R1 | `readStartupExtensions`: if the primary KC format is `KCFormatFileset` (header recorded by C5 and of type `MH_FILESET`), use the collection header, else `_mh_execute_header`. Then `getsectbynamefromheader(mh, "__PRELINK_INFO", "__info")->size` is read **without a NULL check**: a collection without a top-level `__PRELINK_INFO,__info` section faults. Size 0 takes the booter path (`Driver-*`), non-zero the prelinked path. | `xnu/libsa/bootstrap.cpp:183-222` (195-197, 204-209); `kcformat.c:190-213` | VERIFIED |
| R2 | The section's `addr` is passed to `OSUnserializeXML` as a C string: the XML must be NUL-terminated inside the section. | `bootstrap.cpp:249` | VERIFIED |
| R3 | `addKextsFromKextCollection`: `_PrelinkKCID` must be `OSData` of exactly 16 bytes (panic "kcUUID length is %d" otherwise); `_PrelinkInfoDictionary` must be an array of dictionaries; `_PrelinkLinkKASLROffsets` (old style) is used only if present and the slide is non-zero; one `withPrelinkedInfoDict` per entry; logs "%u prelinked kexts". | `xnu/libkern/c++/OSKext.cpp:10888-11000` (10902-10908, 10911, 10922, 10951, 10958-10972, 10995) | VERIFIED |
| R4 | Integers in the plist may be written `<integer size="64">0x...</integer>`: `getNumber` accepts a `0x` prefix (unsigned 64-bit) or decimal. | `xnu/libkern/c++/OSUnserializeXML.y:727-760,1030-1045` | VERIFIED |

### 2.3 Per-kext keys and what the kernel does with them

From `OSKext::initWithPrelinkedInfoDict` (`OSKext.cpp:2055-2352`); key names from
`xnu/libkern/libkern/prelink.h:50-63`. All VERIFIED.

| Key | Required | Meaning for the builder |
|---|---|---|
| Info.plist keys | yes | the kext's own dictionary, unchanged (`CFBundleIdentifier`, `CFBundleVersion`, `OSBundleLibraries`, `IOKitPersonalities`, ...) |
| `_PrelinkBundlePath` | no (removed after use) | bundle path string, e.g. `/System/Library/Extensions/X.kext` (2080-2085) |
| `_PrelinkExecutableRelativePath` | no | e.g. `Contents/MacOS/X` (2093-2099) |
| `_PrelinkExecutableLoadAddr` | for kexts with code | VA of the member's mach header (`__TEXT` start); `0x7FFFFFFFFFFFFFFF` marks a codeless kext (`OSKextLibPrivate.h:66`); slide is added (2112-2126) |
| `_PrelinkExecutableSize` | yes when LoadAddr is present; missing = the kext is dropped | byte length of the kext's mapped image (2114-2123) |
| `_PrelinkExecutableSourceAddr` | no, but if present and different from LoadAddr the kernel copies the kext into `kext_alloc` space | write it equal to LoadAddr (2141-2175) |
| `_PrelinkKmodInfo` | yes when LoadAddr is present; missing = kext dropped | VA of the kext's `kmod_info`. If `kmod_info->address` is 0 the kernel fills address/size from LoadAddr/Size, else it adds the slide (2204-2224) |
| `_PrelinkInterfaceUUID` | interface kexts only | not used by us |
| `ModuleIndex` | builtin kexts only | never written (2227-2241) |

Then: `slidePrelinkedExecutable` returns at once for a member whose header has
`MH_DYLIB_IN_CACHE` (`OSKext.cpp:6954-6959`); `setVMAttributes` does nothing for a
fileset kext in the primary collection ("protections setup as part of collection
loading", `8027-8030`); `isInFileset()` tests the flag on the header at
`kmod_info->address` (`16666-16675`), so **`kmod_info->address` must point at the
member's mach header**. The kext is registered (`2347-2349`); at load time a prelinked
kext skips linking (`7245`), and start runs `OSRuntimeInitializeCPP` (constructors from
every `__mod_init_func`-class section of the member) and then `kmod_info->start`
(`8476-8478`; `OSRuntime.cpp:439-520`). All VERIFIED.

The fileset path never frees individual kext executables (`2187-2196`, VERIFIED);
AppCacheBuilder writes `kmod_info.address/size` as the member's `__TEXT` range
(`dyld/kernel-collection-builder/AppCacheBuilder.cpp:5128-5175`, read as reference).

### 2.4 Dependencies, versions and the pseudo-kexts

- `resolveDependencies` looks every `OSBundleLibraries` id up in `sKextsByID`
  (`OSKext.cpp:9630`); a missing library fails the kext. So the `com.apple.kpi.*`
  pseudo-kexts must be registered: the collection must list them as codeless entries
  in `_PrelinkInfoDictionary`. VERIFIED (lookup); that Apple lists them the same way is
  INFERENCE from AppCacheBuilder's `codelessKexts` handling (`AppCacheBuilder.cpp:5070`).
- Version rule in the kernel: `compatibleVersion <= version && requested <= version`
  (`OSKext.cpp:5016-5023`, VERIFIED). Version grammar: `OSKextParseVersionString`
  (`xnu/libkern/OSKextVersion.c:189`, VERIFIED location).
- A prelinked kext may not depend on a non-prelinked kext with code (`9655-9658`,
  VERIFIED).
- A dependency on `com.apple.kernel` itself is refused ("not permitted",
  `9720-9741`, VERIFIED). Kexts link against `com.apple.kpi.*` only.
- The pseudo-kext Info.plists are `xnu/config/System.kext/PlugIns/*.kext/Info.plist`
  with `###KERNEL_VERSION_LONG###` placeholders filled by `NEWVERS` during the xnu
  build (`xnu/config/Makefile:91-101`, VERIFIED). Libkern's has
  `OSBundleCompatibleVersion 8.0.0d0` and `OSKernelResource true` (VERIFIED, file
  read). Kernel components named in `sKernelComponentNames` are loaded at boot if
  present (`bootstrap.cpp:100-115,572-600`, VERIFIED); a component whose version starts
  with the kernel prefix must equal `osrelease` (`OSKext.cpp:7207-7230`, VERIFIED).

### 2.5 Symbol binding is entirely the builder's job

- The kernel embeds its export sets: `-sectcreate __LINKINFO __symbolsets symbolsets.plist`
  (`xnu/makedefs/MakeInc.def:1139-1145`, VERIFIED). The plist is
  `{SymbolsSets: [{CFBundleIdentifier, CFBundleVersion, OSBundleCompatibleVersion,
  Symbols: [...]}], WeakRefFallbackSymbol: {SymbolName: _gOSKextUnresolved}}`; each
  symbol is `{SymbolName}`, `{SymbolName, AliasTarget}` (export line `a:b`) or
  `{SymbolPrefix}` (export line ending `*`) (`xnu/config/generate_symbolset_plist.sh`,
  `generate_combined_symbolsets_plist.sh`, VERIFIED). It is converted to **binary**
  plist by `plutil -convert binary1` (`xnu/config/Makefile:117-119`, VERIFIED); the
  builder must read `bplist00` and XML.
- Aliases are real: `_kmod_info:_invalid_kmod_info` (`xnu/config/Libkern.exports:731`),
  `_os_ref_init_count_external:_os_ref_init_count_internal` (`:800`); prefix entries
  exist in `Private*.exports` and `Unused.exports` (VERIFIED by grep count).
- No kernel code reads `__LINKINFO,__symbolsets` (link-path survey, OSKext only skips
  `__LINKINFO`); it is input for the builder only. VERIFIED by that survey.
- kxld (`xnu/libkern/kxld/`) shows the work that remains the builder's:
  resolve symbols, relocate, and patch vtables. The patch rules for each child vtable
  entry against the (already patched) parent vtable, `kxld_vtable.c:483-675`, VERIFIED:
  1. entry defined locally: keep; 2. child is `___cxa_pure_virtual`: keep;
  3. same symbol name as the parent entry: keep; 4. parent entry is a pad slot (name
  contains `_RESERVED`) and the child differs: error, the kext was built against newer
  headers; 5. (strict) child undefined and named with the class's own prefix: error,
  declared but not implemented; 6. otherwise rebind the child entry to the parent
  entry's symbol. Naming conventions: vtable `__ZTV<cls>`, metaclass vtable
  `__ZTVN<cls>9MetaClassE`, `<cls>10gMetaClassE`, `<cls>10superClassE`
  (`kxld_sym.c:42-49,270-281`, VERIFIED).
- Apple's own builder does the same in `AppCacheBuilder::patchVTables` and resolves
  against the symbol sets in `getKPI` (`AppCacheBuilder.cpp:3162-3260,3261-3402`,
  read as reference, VERIFIED that the functions exist and read `__LINKINFO,__symbolsets`
  at 3186 and 3518).

### 2.6 What Apple ld64 957.1 `-kext` produces (the builder's input form)

Experiment (`k.cpp`: a C++ class deriving from an undefined `OSObject`, a static, a
global pointer, a string, `kmod_info`; `d.c`: undefined data and function references;
`clang --target=<arch>-apple-macos26.5 -mkernel -fapple-kext -O1|-O2`, then
`ld64 -arch <arch> -kext`), VERIFIED:

| | x86_64 | arm64 |
|---|---|---|
| file type / flags | `MH_KEXT_BUNDLE`, `NOUNDEFS DYLDLINK TWOLEVEL`, linked at 0 | same |
| segments | `__TEXT` (code + cstring), `__DATA` (`__got`, `__const`, `__data`), `__LINKEDIT` | `__TEXT`, `__TEXT_EXEC` (`__text`, `__stubs`), `__DATA`, `__DATA_CONST` (`__got`, `__const`), `__LINKEDIT` |
| fixup encoding | classic `LC_DYSYMTAB` external and local relocations only; no `LC_DYLD_INFO`, no chained fixups | same, plus `LC_SEGMENT_SPLIT_INFO` |
| external relocs | `X86_64_RELOC_UNSIGNED` length 3 (vtable/GOT/data pointers) and `X86_64_RELOC_BRANCH` pcrel length 2 (direct `call rel32` into the kernel) | `ARM64_RELOC_UNSIGNED` length 3 only; calls go through `__stubs` and `__got` |
| local relocs | `UNSIGNED` length 3, `r_symbolnum` = section ordinal | same |
| reloc address base | first segment's vmaddr (0) | same |
| undefined data | through `__got` (`GOT_LD` in the object, an `UNSIGNED` reloc on the `__got` slot in the kext) | same (`GOTLDP`/`GOTLDPOF` in the object) |
| undefineds | "dynamically looked up", e.g. `__ZTV8OSObject`, `__ZN8OSObjectnwEm`, `__ZdlPvm`, `_printf` | same |

The reloc base matches the kernel's own rule for unslid kexts (`OSKext.cpp:6975-6982`,
relocBase = first segment with a vmaddr). x86_64 kexts carry no split-segment info, so
an x86_64 kext can only be moved as a whole; arm64 kexts can be split by segment.

### 2.7 arm64 constraints (fileset)

VERIFIED from `xnu/osfmk/arm/arm_init.c:230-300` and `xnu/osfmk/arm64/arm_vm_init.c:2025-2075`:

- The collection header must be at `VM_KERNEL_LINK_ADDRESS + slide`. That address
  depends on `PLATFORM`: `0xfffffff007004000` by default and `0xfffffe0007004000`
  (`ARM64_LARGE_MEMORY`) when `PLATFORM` is `MacOSX` (`xnu/makedefs/MakeInc.def:437-447`).
  `Kernel/make.sh:213` builds with `PLATFORM=MacOSX`, so for our build it is
  `0xfffffe0007004000` (VERIFIED); the builder reads it from the kernel's `__TEXT`
  vmaddr minus the header-page offset rather than hard-coding it. The kernel's link also
  places an empty `__PRELINK_TEXT` at `ARM64_PLKSEG_ADDR`, 48 MiB below
  (`0xfffffe0004004000`, `MakeInc.def:1033-1038`); in the collection that kernel segment
  stays empty and is moved with the rest of the kernel (its address only bounds
  `vm_prelink_*` for the kernel's own empty range, `arm_vm_init.c:2106-2114`); the
  collection's own top-level `__PRELINK_TEXT` is what `arm_vm_init` uses. The loader's
  linear mapping therefore starts at the collection header, not at the kernel's old
  `__PRELINK_TEXT` (INFERENCE from 2.7 rules; E5 confirms), and `kernel_collection_slide` runs with
  the collection header as the only base pointer (arm_init.c:249-264). The kernel member
  therefore cannot keep its own link address for `__TEXT`: it must be moved.
- `arm_vm_init` asserts that the collection's top-level `__TEXT_EXEC` contains the
  kernel's `__LAST`, top-level `__DATA_CONST` contains the kernel's `__LASTDATA_CONST`,
  top-level `__DATA` contains the kernel's (empty) `__PRELINK_DATA`, and the kernel's
  `__PLK_TEXT_EXEC`, `__PLK_DATA_CONST`, `__PRELINK_DATA`, `__PRELINK_TEXT`,
  `__PRELINK_INFO` are empty. Kext text, const data and data are the ranges right after
  those kernel segments up to the end of the top-level segment (or, for text, before
  the kernel's `__TEXT_EXEC`). `__PRELINK_TEXT`, `__PRELINK_INFO` and `__LINKEDIT` are
  taken from the collection header.
- These rules are `assert()`s. Our arm64 kernel is built `KERNEL_CONFIGS=RELEASE`
  (`Kernel/make.sh:213`), and `assert` compiles to nothing unless `MACH_ASSERT` (or
  `APPLE_KEXT_ASSERTIONS`) is set (`xnu/osfmk/kern/assert.h:189,258`). VERIFIED: in the
  RELEASE build a bad layout is not caught at `arm_vm_init` and fails later and silently
  (wrong protections, kext text unmapped as executable). The builder's checker therefore
  enforces every one of them (section 7), and the A-steps run once against a
  DEVELOPMENT kernel if the A6 decision of the boot-path survey provides one.
- SPTM: `xnu/osfmk/arm64/sptm/arm_init_sptm.c` is a different early boot, and
  `jettisonFileSetLinkeditSegment` differs under `CONFIG_SPTM` (`OSKext.cpp:7621-7626`).
  vmapple is not in the SPTM enablement list (`MakeInc.def:34,1164-1186`) and
  `MASTER.arm64.MacOSX:13-24` selects PPL unless SPTM (boot-path survey section 5,
  VERIFIED there). This design covers the non-SPTM path only.
- Consequence (INFERENCE, strong): an arm64 collection needs the kernel's segments and
  the kexts' segments regrouped by protection class, which needs split-segment
  information for the kernel (`-add_split_seg_info`, given only to arm64e and x86_64 in
  `MakeInc.def:1122-1129`; VIRTBOARD needs it by patchseries, link-path survey) and for the
  kexts (present, 2.6). Apple's builder does exactly this
  (`AppCacheBuilder::assignSegmentRegionsAndOffsets`, `AppCacheBuilder.cpp:363-1286`;
  `KernelAdjustDylibSegments.cpp`).
- Non-fileset arm64 (static kernelcache) uses `__thread_starts` (arm_init.c:286-292)
  and the kernel's own `__PRELINK_*` segments; it would need the same segment moves to
  make room, and macOS on arm64 does not use it (INFERENCE).

### 2.8 Booter obligations

x86_64 (VERIFIED unless noted):

- Map every byte of the collection at `PA = VA - 0xffffff8000000000`, below 4 GiB (the
  loader's rule, `Boot/loader/macho.c:38-59`), including each member's `__LINKEDIT` (C7,
  C8) and the top-level `__PRELINK_INFO` (R1).
- `boot_args.Revision >= 1` (loader uses 1, `Boot/include/boot_args.h`), `KC_hdrs_vaddr`
  = **physical** address of the collection header (C1), `kslide = 0`, `kaddr`/`ksize`
  covering the whole collection (C11).
- No `/chosen/memory-map` entry is read for the collection: the only `Kernelcache`
  string in xnu is in a test (`xnu/tests/kas_info.c:281`); `Kernel-__HEADER` and friends
  (`OSKext.cpp:1162-1372`) describe booter-loaded kernel segments for freeing, and
  `Driver-*` entries are the booter-kext path (`bootstrap.cpp:375-470`), which needs
  kxld. VERIFIED by grep.

arm64 (VERIFIED): collection header at `VM_KERNEL_LINK_ADDRESS`, `virtBase`/`physBase`
describing the linear mapping of the whole collection (`xnu/pexpert/pexpert/arm64/boot.h:50-64`).
`AuxKC` / `AuxKC-mach_header` memory-map entries exist only for the auxiliary
collection (`arm_vm_init.c:1367-1380`), a non-goal.

### 2.9 Zero kexts

- A bare x86_64 `MH_EXECUTE` kernel boots without wrapping: C5 never runs, the primary
  format is `KCFormatDynamic` (`kcformat.c:190-213`), `readStartupExtensions` uses the
  kernel's own empty `__PRELINK_INFO,__info` (created by `-sectcreate ... /dev/null`,
  `MakeInc.def:899-912`) and falls to the booter path, which logs "Can't read booter
  memory map" and continues. The boot then stops in `IOPanicPlatform`
  ("Unable to find driver for this platform", `xnu/iokit/Kernel/IOPlatformExpert.cpp:2356-2368`;
  table `xnu/iokit/KernelConfigTables.cpp:35-47`). VERIFIED code path.
- A kernel-only collection must still carry a top-level `__PRELINK_INFO,__info` (R1),
  may leave it empty (booter path) or carry a plist with only codeless entries.
  AppCacheBuilder skips the plist when the kernel is the only member
  (`AppCacheBuilder.cpp:5043-5053`). VERIFIED.
- So the kernel need not be wrapped until the first kext exists. The platform kexts
  (boot-path X8) make the collection a prerequisite of getting past `IOPanicPlatform`.

### 2.10 kalloc_type reads every member

VERIFIED (`xnu/osfmk/kern/kalloc.c:1049-1075`): for `KCFormatFileset`, at startup the
kernel walks the primary collection's `LC_FILESET_ENTRY`s, takes `fse->vmaddr` as the
member's header, looks up section `KALLOC_TYPE_SECTION(type)` in segment
`KALLOC_TYPE_SEGMENT` with `getsectbynamefromheader`, and copies the views from
`sect->addr .. sect->addr + sect->size`, tagging them with the member's `LC_UUID`
(`getuuidfromheader`). `KALLOC_TYPE_SEGMENT` is `"__DATA_CONST"` unless
`__BUILDING_XNU_LIBRARY__` (user-mode test builds only, `xnu/osfmk/kern/kalloc.h:1586-1592`).
Obligations:

- Every member header (kernel and kexts) keeps its section headers for
  `__DATA_CONST,__kalloc_type` and `__DATA_CONST,__kalloc_var` with `addr` rewritten to
  the final VA and `size` unchanged; the bytes stay inside the member's mapped
  `__DATA_CONST`.
- The views hold pointers (type name, signature strings, zone hints); they are ordinary
  local `UNSIGNED` relocations in the kext and are rebased by step 7 like any other
  pointer (INFERENCE; E11 checks it on a C++ kext).
- Kexts are compiled with `-DKERNEL` and without `__BUILDING_XNU_LIBRARY__`, so they
  emit the same segment name as the kernel (INFERENCE from kalloc.h; E11 shows the
  section name in the object).
- Each kext keeps its `LC_UUID` (ld64 `-kext` emits one; the builder refuses a kext
  without it).
- The kernel member is not moved on x86_64, so its section is untouched there; on arm64
  the split-seg move must rewrite its section `addr` too.

### 2.11 The collection's top-level `__LINKEDIT` is freed

VERIFIED (`xnu/libkern/c++/OSKext.cpp:7604-7640`, callers `:1362-1366` (VM_MAPPED_KEXTS,
x86_64) and `:1382-1386` (arm64)): unless `keepsyms` is set, after the kexts are
registered OSKext calls `jettisonFileSetLinkeditSegment(PE_get_kc_header(KCKindPrimary))`,
which panics with "FileSet booted with no Linkedit segment" when the collection header
has no `__LINKEDIT`, and otherwise hands the whole segment range to `ml_static_mfree`.
Obligations:

- The collection always has a top-level `__LINKEDIT`, also with zero kexts (one page
  holding at least the collection's own empty string table is enough).
- It is page-aligned in VA and file and holds only kext linkedit data. The kernel
  member's own `__LINKEDIT` is outside it (on x86_64 it stays at the kernel's link
  address below the collection header, 5.3); otherwise the kernel's symbol table, which
  the kernel reads later through its own header, would be freed.
- Nothing is read from kext linkedit after registration without `keepsyms`: symbol
  lookups in kext symbol tables (backtraces, dtrace) then fail cleanly. The checker
  enforces that no member's non-LINKEDIT segment overlaps the top-level `__LINKEDIT`.
- Negative boot test (10.3, L2n): a collection without top-level `__LINKEDIT` boots to
  the exact panic string. The checker refuses such a file by default, so the test uses
  the builder's test-only `--unsafe-omit-linkedit` switch, present only when the crate is built with the
  cargo feature `negative-fixtures`.

### 2.12 Range variables that do not cover kexts (x86_64)

VERIFIED (`xnu/osfmk/i386/i386_vm_init.c:333-336,396-399`): `vm_prelink_stext/etext`
and `vm_prelink_sinfo/einfo` come from the kernel's own (empty) `__PRELINK_TEXT` and
`__PRELINK_INFO` segments, not from the collection. Their users, by grep over
`xnu/` (VERIFIED): the `kaslr` log lines (`OSKext.cpp:11964-11970`) and
`VM_KERNEL_IS_PRELINKTEXT/INFO` inside an `#if 0` block (`OSKext.cpp:12145-12146`).
No protection or validation code consults them on x86_64. Decision: accept; kext text
is reported outside the prelink range only in diagnostics. R8 stays the hardening
item. Experiment E12 re-runs the grep after each xnu update (one line in the checker's
test notes).

### 2.13 Sizes

`_PrelinkExecutableSize` is read as 32 bits (`OSKext.cpp:2124-2125`,
`unsigned32BitValue`). The checker refuses a member of 4 GiB or more. VERIFIED.

---

## 3. What exists today

| Item | State | Kind |
|---|---|---|
| `Tools/forge/src/kernelcache.rs` (359 lines) | Container writer: kernel first as `com.apple.kernel`, members appended on 16 KiB boundaries, `LC_FILESET_ENTRY` with `vmaddr` = first segment's vmaddr, segment and section file offsets rewritten. No top-level segments, no `__PRELINK_INFO`, no `MH_DYLIB_IN_CACHE`, no symbol resolution, no relocation, no vtable patching. Kext ids are file stems. **It does not rewrite `LC_SYMTAB`/`LC_DYSYMTAB`/linkedit-data offsets**, so against real xnu C8 would compute symbol-table addresses from mixed coordinates and `kernel_collection_adjust_fileset_entry_addrs` would touch the wrong memory. With no top-level `__PRELINK_INFO`, R1 dereferences NULL. | VERIFIED (read 34-247) |
| `Boot/loader/macho.c:242-318` | Walks `LC_FILESET_ENTRY`, parses and maps only `com.apple.kernel`, counts other members (accepts `MH_EXECUTE`, `MH_BUNDLE`, `MH_KEXT_BUNDLE`), ignores top-level segments, no fixups. | VERIFIED |
| `Boot/loader/main.c` (`boot_args_begin`, at :748 on 2026-12-17) | `Revision 1`, `kslide 0`, `KC_hdrs_vaddr` never set. The loader is being rewritten by another agent; section 8 states its part by contract. | VERIFIED |
| `Tests/boot/smoke-kernelcache.sh` | Packs the Mach-O test kernel and `testkext-macho` (an `MH_BUNDLE` from `clang -bundle`), boots, checks `LOADER fileset com.apple.kernel` and `kexts=0x00000001`. | VERIFIED |
| `Boot/testkernel/kext.c` | One exported `uint32_t` marker; "Nothing maps or starts it". | VERIFIED |
| `Tools/ci/gates.sh:269-276` | `forge kernelcache` must refuse an ELF member and a missing `-o`. | VERIFIED |
| ADR-04 (`Docs/DECISIONS.md:47-53`) | Apple ld64 for "the kernel and kernelcache links". | VERIFIED |
| ADR-34 (`:396-425`) | `mkkernel` moves ld64.lld test kernels; removed once Apple ld64 links them. Irrelevant to real kexts, relevant to the test-kernel steps below. | VERIFIED |
| ADR-15 (`:177-183`) | Rust for new tools. | VERIFIED |
| ADR-50 (`:1131-1138`) | `Tools/forge` frozen "for Wave 0": no new subcommands, flags or manifest schema. Still in force: ADR-72 (`:1483`, accepted 2026-12-17) says "ADR-50 freezes `Tools/forge` except for removals". Removing `forge kernelcache` is allowed; growing it is not. | VERIFIED |
| STATUS GAP-21 (`Docs/STATUS.md:1105-1112`), WP1.10 (`:1873-1905`) | Describe the container writer and loader walk above; "a real XNU kernel are not covered yet". | VERIFIED |
| Archived S09 (`Docs/design/archive/SYSTEM-DESIGN.md:2089-2240`) | Prelinked `MH_FILESET` collections only (no kxld), tool `Tools/kernelcache` in Rust, symbol sets from `__LINKINFO`, `OSBundleLibraries` resolution, chained fixups, golden tests, `boot-kc-*` tests. Written before the vendored dyld's kernel collection builder was noticed. | VERIFIED |
| `Libraries/dyld/kernel-collection-builder/` | Apple's real kernel collection builder (13,783 lines: `AppCacheBuilder.cpp` 5,912, `KernelAdjustDylibSegments.cpp` 1,888, `dyld_app_cache_util.cpp` 1,873 with `-create-kernel-collection`), APSL-2.0. Depends on CoreFoundation, libdispatch, CommonCrypto and dyld's `common/`, `mach_o/`, `cache_builder/` (about 27,000 + 42,000 lines). A host syntax check stops at the first Darwin SDK header (`TargetConditionals.h`). | VERIFIED (counts and experiment) |
| `Commands/kext_tools` | APSL; its `kextcache` builds the old non-fileset prelinked kernel through IOKitUser and kxld; manifest `state = "incomplete"`. | VERIFIED (grep) |
| PureDarwin `kc-tools` | BSD-3 repository licence, no per-file headers; "take after header check" (`Docs/design/archive/PUREDARWIN-SEEDS.md:53,64-66`). Not in the tree. | VERIFIED (doc) |

---

## 4. Architecture and component breakdown

```
 xnu build (Kernel/make.sh)            kext builds (Kernel/Extensions/<K>, Tests/boot/kc/*)
   kernel Mach-O  ---------------+       X.kext/Contents/{Info.plist, MacOS/X}
   System.kext/PlugIns/*.plist --+                 |
                                 v                 v
                     kernelcache  (Tools/kernelcache/, host crate)
                       read -> resolve deps -> layout -> bind+relocate
                       -> vtable patch -> prelink plist -> write -> self-check
                                 |
                                 v
                    collection file  ->  Boot/image.sh  ->  ESP \system\kernel
                                 |
                                 v
                    Boot/loader: map every segment, KC_hdrs_vaddr, ksize
                                 |
                                 v
                    xnu: i386_slide_and_rebase_image -> readPrelinkedExtensions
                         -> OSKext registration -> IOKit matching -> kmod start
```

| Piece | Directory | Layout change |
|---|---|---|
| Builder library and CLI | `Tools/kernelcache/` (new crate, `src/`): `main.rs` (CLI), `macho.rs` (reader/writer), `plist.rs` (XML and `bplist00` reader, XML writer), `bundle.rs` (kext bundle and Info.plist), `symbols.rs` (symbol sets, export tables), `deps.rs` (`OSBundleLibraries`, versions), `layout.rs`, `reloc.rs` (x86_64 and arm64 relocation), `vtable.rs`, `prelink.rs`, `check.rs` (structural checker), `splitseg.rs` (arm64 step), `sha256.rs` (own copy; `forge`'s at `Tools/forge/src/codesign.rs:408` is not shared because forge is frozen) | `Tools/ci/layout.txt`: `part  Tools/kernelcache` after `part  Tools/forge` (:101); `Docs/DESIGN.md` 3.2 tree: `│   ├── kernelcache/              the boot kernel collection builder` under `Tools/` (after the `forge/` line, :124) |
| Removal | `Tools/forge/src/kernelcache.rs` and its `main.rs` wiring; gate refusals `gates.sh:269-276` move to the new binary | removal is allowed by ADR-50/ADR-72 |
| Loader | `Boot/loader/macho.c`, `Boot/loader/main.c`, `Boot/loader/kernelimg.h` | none (`part`) |
| Test kernel collection hooks | `Boot/testkernel/` (test kernel exports one symbol set; `testkext.kext` bundle replaces `kext.c`'s bare marker) | none (`part`) |
| Builder fixtures and tests | `Tests/forge/kernelcache/` (new subdirectory, `test.toml`, fixture sources) | none (`Tests/forge` children are free; verify with `check-layout.sh`) |
| Boot tests | `Tests/boot/kc/` (test kexts: `kctest`, `kclib`, `kcuser`; `run.sh`; `test.toml` kind `qemu`) | none (`Tests/boot` is `part`) |
| Kext compile support | `Tests/boot/kc/kext.mk`-free shell helper `Tests/boot/kc/build-kext.sh` (no make, ADR-60) compiling against xnu's exported headers, adding `kmod_info` and xnu's `libkern/kmod/c_start.c`/`cplus_start.c` objects; later shared by `Kernel/Extensions/*` manifests | none now; when `Kernel/Extensions/<K>` appear each is a `comp` with `Manifests/<K>/manifest.toml` (rule in repo-rules 2.5) |
| Documents | `Docs/DECISIONS.md` (ADRs below), `Docs/STATUS.md` (GAP-21, WP1.10, new GAP numbers from GAP-71), `Docs/DESIGN.md` 3.2 one line | as above |

One new `Tools/` directory, `Tools/kernelcache/`, which is also the archived design's
choice (S09). Its crate licence gate is the same as forge's (no new external crates).

---

## 5. Data structures and interfaces

### 5.1 Command line (ADR-K1)

```
kernelcache -o <out> --kernel <kernel-macho> --pseudo <dir-with-PlugIns>
               [--arch x86_64|arm64] [--map <out.map>] [--check-only <kc>]
               <bundle.kext>...
```

- `--kernel`: the linked xnu (`MH_EXECUTE`, `-kernel`). Its `__LINKINFO,__symbolsets`
  is required when any kext is given.
- `--pseudo`: directory holding `System.kext/PlugIns/*.kext/Info.plist` produced by the
  xnu build (placeholders already substituted). Optional with zero kexts.
- bundles: `X.kext/Contents/Info.plist` + `X.kext/Contents/MacOS/<CFBundleExecutable>`;
  a codeless bundle has no executable.
- `--map`: deterministic text map (member, segment, VA range, file range) for tests and
  symbolication.
- `--check-only`: run the structural checker (section 7) on an existing file and exit.
- `forge kernelcache -o <out> <kernel> [kext...]` is removed in the same change; the two
  gate refusals (`gates.sh:269-276`) are kept against the new binary.
- Refusals at input: a stripped kernel (no `LC_SYMTAB`, or no local/non-exported
  symbols, detected by the absence of `__ZTV` names for classes listed in the
  `com.apple.kpi.iokit` set): vtable patching needs the full table (6, step 8) and the
  kernel member's symbol table is read at boot (C8); a kext without `LC_UUID` (2.10).

### 5.2 Internal types (Rust, sketched)

```rust
struct MachO { bytes: Vec<u8>, cpu: Cpu, filetype: u32, flags: u32,
               segs: Vec<Seg>, symtab: Option<Symtab>, dysymtab: Option<Dysymtab>,
               linkedit_data: Vec<LinkeditData>, uuid: Option<[u8;16]> }
struct Seg { name: [u8;16], vmaddr: u64, vmsize: u64, fileoff: u64, filesize: u64,
             maxprot: u32, initprot: u32, sects: Vec<Sect>, lc_offset: usize }
struct SymbolSet { id: String, version: Version, compat: Version,
                   names: Vec<String>, aliases: Vec<(String, String)>, prefixes: Vec<String> }
struct ExportTable { by_name: HashMap<String, Export> }   // name -> final VA + owner
struct Kext { id: String, version: Version, compat: Option<Version>,
              info: plist::Value, libs: Vec<(String, Version)>,
              image: Option<MachO>, bundle_path: String, exec_rel_path: Option<String> }
struct Placement { member: usize, header_va: u64, file_off: u64,
                   seg_moves: Vec<(SegIndex, u64 /*new va*/, u64 /*new fileoff*/)> }
enum Fixup {                            // the ledger, kept for chained fixups later
    Rebase  { va: u64, target_va: u64 },            // pointer inside the collection
    Bind    { va: u64, symbol: String, addend: i64, target_va: u64 },
    Branch32{ va: u64, target_va: u64 },            // x86_64 rel32, patched in place
}
struct Collection { kc_header: Vec<u8>, top_segs: Vec<Seg>, members: Vec<Placement>,
                    prelink_xml: Vec<u8>, fixups: Vec<Fixup>, uuid: [u8;16] }
```

### 5.3 Collection layout, x86_64 (first target)

All addresses page-aligned to 4 KiB; `K_end` = end of the kernel's highest segment.

| Order | Region | Top-level LC | Contents |
|---|---|---|---|
| 1 | kernel member | none (described by the member) | the kernel's segments at their link VAs, bytes unchanged except the header (flag, file offsets) |
| 2 | `K_end` | `__TEXT` r--/r-- | collection `mach_header_64` (`MH_FILESET`, same cpu as kernel, flags 0), top-level segment commands, one `LC_FILESET_ENTRY` per member, `LC_UUID`; padded to page |
| 3 | next | `__PRELINK_INFO` rw-/rw- with section `__info` | NUL-terminated XML plist |
| 4 | next | `__PRELINK_TEXT` rwx max / r-x init (spans 4) | each kext member whole and contiguous, in dependency order, each at a page boundary: its `__TEXT` (header first), `__DATA`, ... at one delta |
| 5 | next | `__LINKEDIT` r--/r-- | page-aligned; each kext's `LC_SYMTAB` data (symbols with final `n_value`, strings), function starts; relocation entries are not copied. Never the kernel's linkedit. Present (at least one page) even with zero kexts (2.11). Freed by the kernel after registration without `keepsyms` |

Rules: kernel member is entry 0 with id `com.apple.kernel`; `fse.vmaddr` = VA of the
member's mach header; every member's `flags |= MH_DYLIB_IN_CACHE`; every member's file
offsets (segments, sections, `LC_SYMTAB`, `LC_DYSYMTAB`, every `linkedit_data_command`)
are collection-file offsets; each kext's own `__LINKEDIT` segment command is rewritten
to the slice of region 5 that holds its data; each kext's `LC_DYSYMTAB` relocation
counts are zeroed and `LC_SEGMENT_SPLIT_INFO` is dropped (or kept with offsets fixed,
arm64 step). Each member keeps its `__DATA_CONST,__kalloc_type`/`__kalloc_var` section headers with
final addresses (2.10). File offsets equal `VA - K_base` throughout so the loader can map by
segment. Top-level `__TEXT.vmaddr` equals the collection header's VA (C6 slide 0).

### 5.4 Collection layout, arm64 (second target)

Collection header at `VM_KERNEL_LINK_ADDRESS` of the input kernel (`0xfffffe0007004000`
for our `PLATFORM=MacOSX` build, 2.7); top-level `__TEXT`, `__PRELINK_INFO`,
`__DATA_CONST`, `__TEXT_EXEC`, `__PRELINK_TEXT`, `__DATA`, `__LINKEDIT` in Apple's
region order (`AppCacheBuilder::getRegionOrder`, `AppCacheBuilder.cpp:4408`, reference);
the kernel's segments moved into those regions by split-segment relocation, kernel
`__LAST`/`__LASTDATA_CONST`/`__PRELINK_DATA` placed so that kext segments follow them
(2.7); 16 KiB alignment. Exact region assignment is fixed by experiment E5.

### 5.5 Prelink plist written

```xml
<dict>
  <key>_PrelinkInfoDictionary</key>
  <array>
    <dict> ...pseudo-kext Info.plist (codeless)... </dict>
    <dict> ...kext Info.plist...
      <key>_PrelinkBundlePath</key><string>/System/Library/Extensions/X.kext</string>
      <key>_PrelinkExecutableRelativePath</key><string>Contents/MacOS/X</string>
      <key>_PrelinkExecutableLoadAddr</key><integer size="64">0x...</integer>
      <key>_PrelinkExecutableSourceAddr</key><integer size="64">0x...</integer>
      <key>_PrelinkExecutableSize</key><integer size="64">0x...</integer>
      <key>_PrelinkKmodInfo</key><integer size="64">0x...</integer>
    </dict>
  </array>
  <key>_PrelinkKCID</key><data>(16 bytes, base64)</data>
</dict>
```

`kmod_info.address` and `kmod_info.size` inside the kext are written as the member's
`__TEXT` VA and the whole member size (2.3). Never written: `_PrelinkLinkKASLROffsets`,
`ModuleIndex`, `_BootKCID` (aux only).

---

## 6. Algorithm

1. **Read the kernel.** Parse the Mach-O; require `MH_EXECUTE`, the expected cpu, first
   load command `__TEXT` (C3), no `MH_DYLIB_IN_CACHE` yet, not stripped (5.1). Build the kernel symbol
   table: external defined symbols (`N_EXT`, `N_SECT`) name -> VA. Read
   `__LINKINFO,__symbolsets` (XML or `bplist00`) into `SymbolSet`s. Each listed symbol
   must exist in the kernel symbol table (alias targets too); a missing one is an error
   naming the set (it would mean the export list and the kernel disagree).
2. **Read the pseudo-kexts.** For each `System.kext/PlugIns/*.kext/Info.plist`: id,
   version, compat version. Each id that has a symbol set must agree with it on
   `CFBundleVersion` and `OSBundleCompatibleVersion`; disagreement is an error.
3. **Read the kext bundles.** Info.plist (XML; `bplist00` also accepted) must have
   `CFBundleIdentifier`, `CFBundleVersion` (parsable by the `OSKextVersion.c` grammar),
   `CFBundlePackageType KEXT`; executable present iff `CFBundleExecutable`; executable
   must be `MH_KEXT_BUNDLE`, single cpu (no fat on input; arm64e refused), linked at 0,
   no `LC_DYLD_INFO*`, no `LC_DYLD_CHAINED_FIXUPS`, has `LC_UUID`, must define `_kmod_info` with
   `info_version == 1` (`xnu/osfmk/mach/kmod.h:87-100,145`). Duplicate ids are an error.
4. **Resolve dependencies.** For each kext and each `OSBundleLibraries` entry: the
   library is a symbol set / pseudo-kext or another kext in the input; refuse
   `com.apple.kernel` (2.4); check `compat <= requested <= version` (stricter than the
   kernel's rule, never looser); detect cycles; produce a topological order (ties by
   id, so the order is deterministic).
5. **Lay out** (5.3): kernel fixed; header page(s) sized from the final load-command
   count (computed before placement: one `LC_FILESET_ENTRY` per member, fixed top-level
   set); prelink region sized by generating the plist once with placeholder 64-bit
   values of fixed width (hex digits fixed at 16), so the second generation has the same
   length; kexts in topological order; linkedit last.
6. **Build export tables.** For kext K: visible symbols = union over K's libraries of
   (symbol-set names -> kernel VA, aliases -> VA of the target, prefixes -> every kernel
   external symbol with that prefix) and (library kext's external defined symbols,
   `N_EXT` and not `N_PEXT`, at their final VAs). If two libraries export the same name
   with different VAs, error. K's own defined symbols win over imports (so K's
   `_kmod_info` hides the alias `_kmod_info:_invalid_kmod_info`).
7. **Bind and relocate** each kext at delta `d = new __TEXT VA`:
   - local `UNSIGNED` length 3 at `r_address` (relative to the first segment): add `d`
     to the 64-bit value; ledger `Rebase`.
   - external `UNSIGNED` length 3: value = `S + addend_in_place`; ledger `Bind`.
     Undefined weak (`N_WEAK_REF`) and unresolved: bind to the kernel's
     `_gOSKextUnresolved` (the set's `WeakRefFallbackSymbol`); unresolved non-weak:
     error "kext K: undefined symbol N (not exported by any of: libs)".
   - x86_64 external `BRANCH` pcrel length 2: `rel32 = S + addend - (P + 4)`; error if it
     does not fit in 32 bits (layout keeps kexts within 2 GiB of the kernel; Apple's
     builder generates branch stubs instead, `AppCacheBuilder.cpp:255-258`).
   - any other relocation type, scattered relocations, or a length other than listed:
     error naming the kext, address and type (no silent skip).
   - symbol `n_value`s of K are moved by `d` for its own sections.
8. **Patch vtables** with the kxld rules (2.5) before step 7 writes bound values: for each
   vtable `__ZTV<cls>` defined in K whose class has a superclass reachable through
   `<cls>10superClassE` (its relocation target names `<super>10gMetaClassE`), take the
   parent vtable (kernel: from the kernel image bytes at `__ZTV<super>` with entry
   addresses mapped back to names through the kernel's full symbol table; library kext:
   from its already-processed table), apply rules 1-6, and rebind entries in the
   ledger. Process classes parent-first. Metaclass vtables are handled the same way.
   A stripped kernel is refused at step 1, so every parent entry has a name.
9. **Rewrite member headers**: flags, segment and section addresses and file offsets,
   `LC_SYMTAB`/`LC_DYSYMTAB`/linkedit-data offsets, zeroed relocation counts.
10. **Write `kmod_info.address/size`** and generate the prelink plist (5.5), NUL
   terminated.
11. **UUID**: write the file with a zero `LC_UUID` and zero `_PrelinkKCID` bytes, hash
   with SHA-256, take 16 bytes, set the RFC 4122 variant bits and version 8 nibble, write
   both places. Output is byte-identical for identical inputs (tested).
12. **Self-check**: run the structural checker (section 7) on the written bytes; a
   failure deletes the output and exits non-zero.

arm64 additions (second target): step 5 regroups segments by class and moves the
kernel's segments; step 7 additionally applies the kernel's and each kext's
`LC_SEGMENT_SPLIT_INFO` (v2: the `DYLD_CACHE_ADJ_V2_*` kinds for pointers, `adrp`,
`add`/`ldr` imm12, `b`/`bl` imm26, deltas; format in `dyld/` and ld64 sources, APSL,
reference) to keep PC-relative references correct when a segment moves by a different
delta than its neighbour; the kernel's own absolute pointers are moved through its
local relocations.

---

## 7. Validation

**Structural checker** (`check.rs`, also `--check-only`), each rule tied to the contract:

- `MH_FILESET`; one `com.apple.kernel` entry; every entry's `vmaddr` lands on a mapped
  byte range whose first bytes are a mach header with `MH_DYLIB_IN_CACHE` (C2, C7).
- Top-level `__TEXT.vmaddr` == header VA; top-level `__PRELINK_INFO,__info` present,
  NUL-terminated, parses, `_PrelinkKCID` 16 bytes, equal to `LC_UUID` (R1-R3).
- For each member: symbol-table address computed as in C8 lies inside that member's
  `__LINKEDIT` mapping; all file offsets inside the file; segments of all members and
  top-level segments either disjoint or identical in both VA and file mapping.
- For each prelink entry with an executable: LoadAddr == SourceAddr == member header VA;
  Size covers the member; KmodInfo inside the member's writable segment; `kmod_info`
  fields `address`/`size` match; `start`/`stop` point into the member's executable
  section (2.3).
- Every library id of every kext names a prelink entry (2.4); no
  `_PrelinkLinkKASLROffsets`; no `LC_DYLD_CHAINED_FIXUPS` (first target).
- x86_64: kernel first LC is `__TEXT` (C3); all bytes below 4 GiB physical; top-level
  non-LINKEDIT segments reach the last kext byte (C9).
- arm64: the `arm_vm_init` inclusions of 2.7 hold (they are compiled out in RELEASE,
  so this is the only place they are enforced).
- Top-level `__LINKEDIT` present, page-aligned, non-empty, disjoint from every member's
  non-LINKEDIT segment and from the kernel member's `__LINKEDIT` (2.11).
- Every member with `__DATA_CONST,__kalloc_type` or `__kalloc_var`: section lies inside
  the member's mapped `__DATA_CONST`; every member has `LC_UUID` (2.10).
- `_PrelinkExecutableSize < 2^32` (2.13).

**Comparison with Apple's format, from public sources only.** The reference is Apple's
open-source builder and dumper in the tree: `dyld_app_cache_util` (`-list`, prelink
UUID checks at `dyld_app_cache_util.cpp:736-778`), `MachOAppCache.cpp`,
`AppCacheBuilder::generateCacheHeader/generatePrelinkInfo` (`AppCacheBuilder.cpp:4803,5042`),
plus `xnu/EXTERNAL_HEADERS/mach-o/loader.h:1204-1211` and `fixup-chains.h:99-210`, and
xnu's own reader `xnu/tools/kt-dump`. A test fixture table lists each property Apple's
builder sets and the checker rule that covers it; differences are deliberate and
documented (no branch stubs on x86_64, no chained fixups yet, kernel not regrouped on
x86_64). No Apple binary collection is used or disassembled.

---

## 8. Loader changes

The loader (`Boot/loader/`) is being rewritten by another agent; this section states
what it must do, not where. Names below are roles.

x86_64 (first target), contract:

1. Parsing `MH_FILESET`: collect the top-level `LC_SEGMENT_64`s and every member's
   segments; map them all with the loader's VA-to-PA rule (today
   `PA = VA - 0xffffff8000000000`, below 4 GiB); allow an overlap only when both
   describe the same bytes (equal `vmaddr - fileoff`), refuse otherwise; refuse a kext
   member that is not `MH_KEXT_BUNDLE`, a member without `MH_DYLIB_IN_CACHE`, and a
   collection with no top-level `__TEXT`, `__PRELINK_INFO` or `__LINKEDIT` (2.11). Entry
   point stays the kernel member's `LC_UNIXTHREAD`.
2. Recording the collection header's physical address and the collection's lowest and
   highest PA in the loader's kernel-image description.
3. Filling `boot_args` (today in `boot_args_begin`): `KC_hdrs_vaddr` = the header's
   physical address (C1); `ksize` from the lowest kernel PA to the end of the collection
   plus the arena (C11); `kslide` 0.
4. Serial line `LOADER kc hdr=0x<pa> members=0x<n> prelink=0x<pa>+0x<len>
   linkedit=0x<pa>+0x<len>`.
5. No fixups in the loader: slide is 0 and the kernel applies chained fixups itself
   when they exist (C6).

arm64 (second target): map the collection linearly starting at its header, placed at
the PA chosen for `VM_KERNEL_LINK_ADDRESS`; set `virtBase`/`physBase` accordingly; the
kernel's old `__PRELINK_TEXT` address 48 MiB below is not mapped separately (2.7);
entry from the kernel member's thread state. Coordinated with the VIRTBOARD loader work
(boot-path A3).

---

## 9. Build integration

- **Builder**: compiled with `forge` itself (`cargo build --locked`, Rust 1.97.0 per
  `rust-toolchain.toml`), no new crates (plist parsing and SHA-256 are in-tree code; the
  crate-licence gate stays untouched); `cargo test` and `cargo clippy -D warnings` gate
  it (`gates.sh:133-134`); the static musl build (`gates.sh:139-148`) still applies.
- **Kernel input**: the linked xnu from `Kernel/make.sh` (the only place make runs,
  ADR-60). It must contain `__LINKINFO,__symbolsets` (needs the plutil replacement the
  link-tool work is providing). The pseudo-kext plists come from the same xnu object
  tree (`$(TARGET)/System.kext/...` written by `kext_plist_template`,
  `xnu/config/Makefile:91-101`); `Kernel/make.sh` prints their directory.
- **Kexts**: compiled with stage-1 clang, `--target=<arch>-apple-macos26.5 -mkernel
  -fapple-kext -nostdinc -fno-builtin -DKERNEL -DKERNEL_PRIVATE`(only where the kext needs
  private KPI) `-I <xnu EXPORT_HDRS kernel headers>`; one generated `kmod_info.c` using
  `KMOD_EXPLICIT_DECL(id, version, start, stop)` (`xnu/osfmk/mach/kmod.h:155`) plus
  xnu's `libkern/kmod/c_start.c`/`c_stop.c` (C) or `cplus_start.c`/`cplus_stop.c` (C++),
  compiled from the pristine tree; linked with Apple ld64 `-arch <arch> -kext
  -platform_version macos 26.5 26.5` (ADR-04; `ld64.lld` has no `-kext`, link-path
  survey 3.1). Bundle assembled by the script. The exact header root and the
  `-fapple-kext` flag set are fixed by experiment E3.
- **Builder build**: `cargo build --locked` of `Tools/kernelcache` in `gates.sh` next to
  forge's three cargo lines (`gates.sh:136-143`: test, clippy `-D warnings`, static musl
  release); the gates job builds it and boot scripts take its path from an env var set
  there.
- **Licence rule for the reference sources (clean room).** Apple's `AppCacheBuilder`,
  `KernelAdjustDylibSegments` and kxld (APSL-2.0) may be read as specification. No
  function is translated line by line, in particular not `patchVTables`, `getKPI` or
  kxld's `kxld_vtable_patch`: the Rust code is written from this document's rules (2.5,
  6) and the Mach-O headers. PureDarwin `kc-tools` stays reference only. No GPL source is
  read for this component.
- **To the boot image**: `kernelcache ... -o <run>/kernelcache`, then
  `Boot/image.sh --kernel <run>/kernelcache` (the loader already reads the collection
  from the kernel path); nothing new in `image.sh`.
- **CI**: builder unit tests run in the `gates` job through `cargo test`; fixture tests
  (`Tests/forge/kernelcache`, kind `script`) need clang and Apple ld64, so they run where
  `Tools/toolchain/ld64.sh --print-bin` is available (gates job; it already builds
  stage-1 tools); boot ladders are kind `qemu` tests plus `Tests/boot/smoke-kc.sh` in the
  `boot` job, which then needs the ld64 cache entry (risk R7).

---

## 10. Test plan

### 10.1 Unit tests (`cargo test`, synthetic, no toolchain)

Built in Rust as byte vectors: a minimal kernel Mach-O with a symbol table and a
`__LINKINFO,__symbolsets` section (XML and binary variants), and minimal
`MH_KEXT_BUNDLE`s with chosen relocations.

| Test | Expect |
|---|---|
| plist round trip: XML and `bplist00` readers on the same data | equal values; integers above `i64::MAX` kept |
| version grammar against `OSKextVersion.c` examples (`8.0.0d0`, `1.2.3b4`, `25.5.0`) | same ordering as the kernel's parser |
| local `UNSIGNED` reloc at delta d | value + d |
| external `UNSIGNED` to alias symbol | value = alias target VA + addend |
| prefix set export | resolves any matching kernel symbol |
| x86_64 `BRANCH` | rel32 correct; out of range is an error |
| weak undefined | bound to `_gOSKextUnresolved` |
| vtable rules 1-6 (synthetic parent/child tables) | each rule's outcome; rule 4 and 5 errors with exact messages |
| layout determinism | two runs byte-identical; UUID changes when one input byte changes |
| checker | each rule fails on a planted defect (missing `__PRELINK_INFO`, wrong `fse.vmaddr`, symoff in member coordinates, 15-byte KCID) |

Negative builder tests (each an exact error line): unresolved symbol; library missing;
`com.apple.kernel` dependency; version too new; compat too old; dependency cycle;
duplicate id; `MH_BUNDLE`/`MH_EXECUTE` given as a kext; arm64e cpu; kext with chained
fixups; missing `_kmod_info`; `info_version != 1`; scattered relocation; unknown
relocation type; symbol set lists a symbol the kernel lacks; pseudo-kext version
disagreeing with its symbol set; ELF input and no `-o` (the existing gate refusals).

### 10.2 Fixture tests (`Tests/forge/kernelcache`, kind `script`; clang + Apple ld64)

Real `-kext` outputs of the 2.6 experiment sources become fixtures; the test builds a
collection against a synthetic kernel, runs `--check-only`, and compares `--map` with a
golden file. Expect line: `kernelcache fixtures: N passed, 0 failed`.

### 10.3 Boot ladder, each step one serial milestone

| Step | Collection | Milestone (exact line or pattern on COM1) | Negative check |
|---|---|---|---|
| L1 | Test kernel (exports one symbol set `org.graphyx.testkernel.kpi` with `_tk_print`) + `testkext.kext` (C, calls `_tk_print` from its `kmod_info.start`). The test kernel follows `KC_hdrs_vaddr`, finds the member by id, reads `_PrelinkKmodInfo` from the plist by a minimal scan, and calls `start`. | `TESTKERNEL kc kext-start-ok` and `LOADER kc hdr=0x...` | `KC_hdrs_vaddr` zero in a loader debug build of the test: test kernel prints `TESTKERNEL kc missing` and the smoke fails |
| L2n | as L2 but without top-level `__LINKEDIT` (negative fixture build, 2.11) | `FileSet booted with no Linkedit segment` panic | this row is itself the negative test; with `keepsyms=1` the same file passes the jettison point (shows the path) |
| L2 | Real xnu, kernel-only collection, empty `__PRELINK_INFO`, one-page top-level `__LINKEDIT` (boot args `serial=3 -v debug=0x14e kextlog=0xfff`) | same stop as the bare kernel: `Unable to find driver for this platform` | collection without top-level `__PRELINK_INFO`: checker refuses; the loader refuses |
| L3 | xnu + pseudo-kexts only (codeless entries) | `... prelinked kexts` log from `OSKext.cpp:10995`, no "Can't read booter memory map" | `_PrelinkKCID` of 15 bytes (planted in a test build only): panic `kcUUID length is 15, expected 16` |
| L4 | + `kctest` (C++ `IOPlatformExpert` subclass `KCTest`, so a non-panicking start would leave a platform expert in place rather than a dead end; it also defines one `kalloc_type`-typed allocation via `OSDefineMetaClassAndStructors`/`IONew`, 2.10) with `OSDeclareDefaultStructors`, personality `IOProviderClass IOPlatformExpertDevice`, `IOProbeScore 1000`, `IOClass KCTest`; its `start` prints, makes one virtual call through a kernel class (`getName()`) and one through its own vtable, then ends the run with `panic("kctest: ok %d", value)`) | `KCTest::start` line, then `panic(... "kctest: ok 42")`; no `Unable to find driver` | build `kctest` against a header with an extra virtual in a pad slot (fixture): builder refuses with the rule-4 message |
| L5 | + `kclib` (library kext, `OSBundleCompatibleVersion 1.0`, exports `kclib_value()` and a C++ base class `KCBase` with a virtual), `kctest` subclasses `KCBase` and lists `org.graphyx.kc.lib` | `kclib: start` before `KCTest::start`; `kctest: ok 42` where 42 comes from the library and from an overridden virtual | `kctest` asking `org.graphyx.kc.lib 2.0`: builder error "version too new" |
| L6 | Platform kexts (boot-path X8) instead of `kctest` | boot passes `PE_lockdown_iokit` into `bsd_init` | — |
| L4k | `kctest` with `kalloc_type` view, booted with `kextlog=0xfff` | its `start` allocates and frees one typed object and prints `kctest: kt ok`; the kalloc_type walk (2.10) did not fault | checker refuses a planted fixture whose `__kalloc_type` section addr is outside its `__DATA_CONST` |
| A1..A3 (arm64) | L2, L4, L5 repeated on VIRTBOARD with the regrouped layout | same lines on PL011 | collection whose kext text is outside `__TEXT_EXEC`: checker refuses (2.7) |

L1 runs against our own test kernel's plist reader, so it proves only the builder and
loader mechanics (layout, mapping, `KC_hdrs_vaddr`, relocation, calling `start`); it
proves nothing about xnu's contract. Only L2..L6 on real xnu do.
`KCTest` deriving from `IOPlatformExpert` makes L4 a real platform expert skeleton
(it overrides `start` and `getMachineName`); the deliberate panic keeps the run
deterministic while it has no platform services. Ending each kext step with a deliberate, uniquely worded panic gives a deterministic
end of run before the platform kexts exist; it is a test fixture, not product code.
That IOKit matches `IOPlatformExpertDevice` personalities from the catalogue and a
higher probe score beats `IOPanicPlatform` (score 0) is INFERENCE from
`KernelConfigTables.cpp:35-47`; experiment E6 confirms it at L4.

---

## 11. ADR drafts

### ADR-K1 — Kexts reach the kernel in a prelinked boot collection built by `Tools/kernelcache`

**Proposed.** xnu-12377 has no runtime kext linker in any configuration
(`CONFIG_KXLD` only in `config/MASTER:541`), so every kext is prelinked into an
`MH_FILESET` boot collection. The builder is ours, in Rust, a new host crate
`Tools/kernelcache/` (`part` in `layout.txt`, one line in DESIGN.md 3.2). ADR-50's freeze
of `Tools/forge` is still in force (restated by ADR-72 on 2026-12-17), so the builder is not
a forge subcommand; the existing `forge kernelcache` container writer is removed, which the
freeze allows. Apple's open-source kernel collection builder
(`Libraries/dyld/kernel-collection-builder`, APSL-2.0) and xnu's kxld are its reference
specification under the clean-room rule of section 9; their code is not copied or
translated.

*Rejected:* (1) grow `forge kernelcache`: needs the owner to lift ADR-50 for one
subcommand while the freeze is restated as current. (2) build Apple's
`dyld_app_cache_util` as a stage-1 host tool: needs CoreFoundation, CommonCrypto,
libdispatch and about 80,000 lines of dyld's Darwin-only code ported to Linux; its first
host compile stops at the Darwin SDK; possible later oracle (E8). (3) enable
`CONFIG_KXLD` and pass `Driver-*` kexts: a path this release does not ship, still needs
symbol sets, moves linking into the kernel. (4) the old non-fileset prelinked kernel via
kext_tools/IOKitUser/kxld: CoreFoundation on the host, and xnu marks it for removal
(`OSKext.cpp:10956-10958`). (5) PureDarwin `kc-tools`: no per-file licence header;
reference only.

### ADR-K2 — Slide 0 and final pointers first; chained fixups later

**Proposed.** The first collections carry no `LC_DYLD_CHAINED_FIXUPS`; every pointer is
written final for slide 0 and the kernel's fixup walk returns at once
(`dyld_kernel_fixups.h:273-275`). The builder keeps a fixup ledger so that emitting
`DYLD_CHAINED_PTR_X86_64_KERNEL_CACHE` / `DYLD_CHAINED_PTR_64_KERNEL_CACHE` chains (one
start per page, `:312-314`) is a writer change, made together with KASLR in the loader.

*Rejected:* chains from the start: exercised only with a non-zero slide, which needs
loader KASLR, the x86 question of how the booter-slid kernel and the collection walk
interact (boot-path open item), and multi-start pages the kernel does not implement;
none of it is needed to boot T0.

### ADR-K3 — x86_64: the kernel member is not moved; kexts move whole

**Proposed.** On x86_64 the kernel keeps its link addresses and bytes (only its header
changes); the collection header, prelink info, kexts and kext linkedit follow it.
x86_64 kexts from `ld64 -kext` have no split-segment info (2.6), so each kext moves by
one delta and stays contiguous; direct `call rel32` to the kernel are patched in place.

*Rejected:* regrouping as Apple's builder does on x86_64: needs split-seg relocation of
the kernel, gives `__BRANCH_STUBS`/`__BRANCH_GOTS`, and nothing in the x86_64 kernel
asserts the grouping (2.1). Placing the collection header below `__HIB`: physical
memory below 1 MiB.

### ADR-K4 — arm64: kernel and kexts are regrouped by split-segment relocation

**Proposed.** On arm64 the builder places the collection header at
`VM_KERNEL_LINK_ADDRESS` and regroups the kernel's and kexts' segments into top-level
`__TEXT_EXEC`, `__DATA_CONST`, `__DATA` as `arm_vm_init` asserts (2.7), applying
`LC_SEGMENT_SPLIT_INFO` v2. The VIRTBOARD kernel link carries `-add_split_seg_info -kernel`
(patchseries, link-tool work).

*Rejected:* reserving fixed holes in the VIRTBOARD link with `-segaddr` (caps kext size at
link time, diverges from Apple's layout, still leaves the header-at-link-address rule);
a static (non-fileset) arm64 kernelcache (same moves needed, not how macOS boots arm64).

### ADR-K5 — Kext input is Apple ld64 `-kext` output with classic relocations

**Proposed.** The builder accepts `MH_KEXT_BUNDLE` linked at 0 by Apple ld64 957.1 with
`-kext`, single architecture, `LC_DYSYMTAB` relocations only (types in 2.6), and a
`_kmod_info` of version 1. Kexts depend on `com.apple.kpi.*` and other kexts in the same
collection, never on `com.apple.kernel`.

*Rejected:* `MH_BUNDLE` from `ld64.lld` (dyld info or chained fixups instead of
relocations, not a kext file type; ADR-04 reserves kext links to Apple ld64); accepting
chained-fixup kexts now (no producer in our toolchain needs it).

### ADR-K6 — The builder performs kxld's vtable patching

**Proposed.** Even though kexts are built against the same headers as the kernel, the
builder applies kxld's six vtable rules (`kxld_vtable.c:483-675`) and fails on rules 4
and 5 instead of trusting the compiler. This is the binary-compatibility contract of
IOKit's pad slots and the one check that catches a kext built against other headers.

*Rejected:* resolve by name only (silently wrong for a pad-slot mismatch); verify-only
without rebinding (refuses kexts kxld would have accepted).

---

## 12. Risks and unknowns

| # | Risk / unknown | Experiment that settles it |
|---|---|---|
| E1 | Real xnu's load-command order: `__TEXT` first (C3) was shown for a small ld64 `-kernel` link, not for xnu itself. | After the first xnu link: `llvm-otool -l` on the kernel; assert LC 0 is `__TEXT`. The builder enforces it (step 1). |
| E2 | `__LINKINFO,__symbolsets` content as produced by our `plutil` replacement (XML or binary; complete). | Dump the section from the first linked xnu; run the builder's reader; count symbols per set against `config/*.exports`. |
| E3 | Exact kext compile flags and header root under our SDK (`-fapple-kext`, `-mkernel`, `KERNEL`, include dirs from `EXPORT_HDRS`). | Build `kctest` with the helper; confirm the object has only the relocation kinds of 2.6; link with ld64 `-kext`. |
| E4 | Whether xnu reads anything else from member headers at boot (e.g. `LC_FUNCTION_STARTS`, `__LINKEDIT` of kexts) that the rewrite must keep valid. | Grep `getcommandfromheader` uses in `libkern/`, `osfmk/kern/`, `osfmk/kdp/`; boot L4 with `kextlog=0xfff` and backtrace a deliberate panic inside the kext. |
| E5 | arm64 region assignment and the kernel's split-seg v2 kinds under ld64 957.1 for plain arm64. | Link VIRTBOARD with `-add_split_seg_info`; dump split info kinds; build an arm64 collection; run the checker's 2.7 rules before booting. |
| E6 | IOKit matching order: does `KCTest` (probe score 1000) beat `IOPanicPlatform` reliably? | L4 run ten times; all show `kctest: ok 42`. |
| E7 | `kc_type` is read in `initWithPrelinkedInfoDict` before it is assigned (`OSKext.cpp:2193` vs `2266`), so the fileset no-dealloc branch may not be taken; harmless without unload. | Read the constructor default of `kc_type`; note in STATUS if it matters for unload later. |
| E8 | Is our output equivalent to Apple's builder for the same inputs? | Only if `dyld_app_cache_util` can be built for a host (CF, CommonCrypto, SDK headers); if so, compare maps for the L5 inputs. Not on the critical path. |
| E9 | Pseudo-kext `CFBundleVersion` must equal `osrelease` for kernel components (`OSKext.cpp:7207-7230`); our `newvers` replacement fills both. | L3: no "Kernel component ... has incorrect version" lines with `kextlog=0xfff`. |
| E10 | Bootstrap page tables cover the collection when `i386_slide_and_rebase_image` writes headers and symbol tables (C1, C7). | L2/L3 boot; a fault there shows as a triple fault before any console output, so add a loader option to place the collection right after the kernel (default) and keep everything below 4 GiB. |
| E11 | kalloc_type sections of a C++ kext: segment name and that their pointers are covered by local relocations. | Build `kctest` with the helper (step 6), `llvm-objdump --section-headers` shows `__DATA_CONST,__kalloc_type`; `llvm-objdump --macho -r` shows `UNSIGNED` relocs inside it. |
| E12 | New users of `vm_prelink_*` after an xnu update. | `grep -rn 'vm_prelink_\|IS_PRELINK' Kernel/xnu` on each xnu bump; compare with 2.12. |
| E13 | Size of the arm64 split-seg engine (not estimated before). | Count `DYLD_CACHE_ADJ_V2_*` kinds actually present in the VIRTBOARD kernel and a C++ kext (E5 dump); estimate one function per kind; reassess ADR-K4 if the kernel uses kinds beyond pointer, adrp, add/ldr imm12, branch26. |
| R7 | The CI `boot` job has only stage-1 LLVM on PATH; kexts need Apple ld64. | Add `Tools/toolchain/ld64.sh --print-bin` to the boot smoke, measure its cache restore time; or build the collection in the gates job and pass it as an artifact. |
| R8 | x86_64 kext pages stay writable and executable (fileset protections are skipped, `OSKext.cpp:8027-8030`, and x86 sets none from the collection). | Read `i386_vm_init`/`pmap` protection code for `vm_prelink_*`; if confirmed, record as a hardening gap (GAP number) rather than block boot. |

---

## 13. Ordered implementation plan

Each step is one commit series an engineer can verify alone; "milestone" is what proves it.

1. **ADR-K1..K6 and STATUS.** ADRs numbered from ADR-73 (last is ADR-72,
   `DECISIONS.md:1481`); GAP-21 becomes the prelinker gap; GAPs for R7, R8.
   Milestone: gates pass (`check-layout`, commit gate).
2. **Crate skeleton and removal.** `Tools/kernelcache/` with `layout.txt` and DESIGN.md
   3.2 lines; `forge kernelcache` removed; gate refusals moved; cargo test/clippy/musl
   lines in `gates.sh`. Milestone: `check-layout` passes; the two refusals pass against
   the new binary.
3. **Plist and Mach-O readers.** `plist.rs`, `macho.rs`, `sha256.rs`. Milestone: unit
   tests 10.1 rows 1-2; clippy clean.
4. **Collection writer v2 (no kexts).** Top-level `__TEXT`, `__PRELINK_INFO`, one-page
   `__LINKEDIT`; `MH_DYLIB_IN_CACHE`; linkedit offsets rewritten; kalloc_type section
   headers kept; UUID; checker with all section 7 rules; stripped-kernel refusal.
   Milestone: checker unit tests each fail on a planted defect.
5. **Loader contract (section 8)**, coordinated with the loader rewrite. Milestone:
   `Tests/boot/macho-parse.sh` new cases; serial `LOADER kc hdr=... linkedit=...`.
6. **Kext build helper and E3/E11.** `Tests/boot/kc/build-kext.sh`. Milestone:
   `kctest`, `kclib` bundles build with `ld64 -kext`; objects show only 2.6
   relocation kinds and a `__DATA_CONST,__kalloc_type` section.
7. **Kext reading, dependencies, symbol sets.** Section 6 steps 1-4, 6. Milestone:
   unit tests for symbol sets, versions, negative dependency tests.
8. **Relocation and binding (x86_64).** Step 7. Milestone: relocation unit tests;
   fixture test on step-6 kexts against a synthetic kernel.
9. **Test kernel L1** (mechanics only, see 10.3). Milestone: `TESTKERNEL kc kext-start-ok`.
10. **Vtable patching.** Step 8. Milestone: rule tests 1-6; pad-slot negative fixture.
11. **Real xnu L2n, L2, L3** (needs the first linked xnu and the loader's boot work).
    Milestone: `FileSet booted with no Linkedit segment` for L2n; `Unable to find driver
    for this platform` for L2; the "prelinked kexts" log line for L3. E1, E2, E9, E10.
12. **L4, L4k, L5.** Milestone: `kctest: ok 42`, `kctest: kt ok`, with and without
    the library kext; version and pad-slot negatives. E4, E6, E11 settled.
13. **Platform kexts (L6)** with boot-path X8. Milestone: boot into `bsd_init`.
14. **arm64 split-seg engine and regrouped layout** (ADR-K4) after E13 sizes it.
    Milestone: checker 2.7 rules on an arm64 collection, then A1..A3 on PL011; once on a
    DEVELOPMENT kernel so the `arm_vm_init` asserts run. E5 settled.
15. **Later:** chained fixups with loader KASLR (ADR-K2); on-target `kmutil` (W3).

---

## Changes after review

Review: `design-kernel-collection.critique.md`. Each point was checked in source.

Fixed:

1. kalloc_type (`kalloc.c:1049-1075`, `kalloc.h:1586-1592`): new 2.10, layout rule in
   5.3, checker rules, `LC_UUID` required, test L4k, experiment E11, plan step 6/12.
2. Top-level `__LINKEDIT` jettison (`OSKext.cpp:7604-7640`, callers 1362-1366 and
   1382-1386): new 2.11; always present, page-aligned, kext data only, disjoint from the
   kernel's; checker rule; negative test L2n; loader refuses a collection without it.
3. Loader references: `main.c:227-316` and `build_boot_args` removed; section 8 is
   now a contract; `boot_args_begin` named as today's place.
4. arm64 address: partly refuted. `0xfffffe0007004000` is correct for our build because
   `Kernel/make.sh:213` passes `PLATFORM=MacOSX`; the dependency on `PLATFORM`
   (`MakeInc.def:437-447`) is now stated and the builder derives the address from the
   kernel. The kernel's empty `__PRELINK_TEXT` 48 MiB below is now handled (2.7, 8).
5. x86_64 `vm_prelink_*`: grep done (2.12); only diagnostics and `#if 0` code use them;
   decision recorded; E12.
6. SPTM out of scope with the survey's evidence (2.7). Assertions: verified off in our
   RELEASE build (`assert.h:189,258`); the checker is the enforcement, and arm64 runs
   once on DEVELOPMENT.
7. `_PrelinkExecutableSize` 32-bit (`OSKext.cpp:2124-2125`): checker rule (2.13).
8. Plan order: kext helper and E3 moved to step 6, before L1 (step 9); L1 stated as
   mechanics-only, xnu contract proven only from L2 on.
9. `KCTest` is now an `IOPlatformExpert` subclass; E6 stays open.
10. Stripped kernel refused (5.1, step 1).
11. ADR-50 checked: still in force (ADR-72). ADR-K1 changed: builder is a new crate
    `Tools/kernelcache/`, `forge kernelcache` removed (an allowed removal); layout.txt and
    DESIGN.md 3.2 additions given. ADR numbering from ADR-73 confirmed.
12. Clean-room rule stated in section 9.

Added: E13 to size the arm64 split-seg engine before step 14.
Refuted: only the "address misread" part of point 4, as above.
