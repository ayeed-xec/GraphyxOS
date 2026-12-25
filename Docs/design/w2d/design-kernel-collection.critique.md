<!-- SPDX-License-Identifier: BSD-2-Clause -->
<!-- Copyright (c) 2026 The GRAPHYX Authors -->

# Critique of design-kernel-collection.md (W2d, topic kernel-collection)

Critic's read, 2026-12-17. Design only: nothing in the repository was edited. Line
references are into `Kernel/xnu` unless prefixed. VERIFIED = read in source now;
INFERENCE = not demonstrated.

## Defects

D1 (high, missed contract). kalloc_type walks every fileset member at startup.
`osfmk/kern/kalloc.c:1049-1075` iterates every `LC_FILESET_ENTRY` of the primary KC,
dereferences `fse->vmaddr` as a mach header, looks up `KALLOC_TYPE_SEGMENT`
(`__DATA_CONST` or `__DATA` depending on config, `osfmk/kern/kalloc.h:1588,1591`) and
copies the views in that section, using the member's `LC_UUID`. C++ kexts that use
`OSObject` allocation / `IOMallocType` emit these views. The design never names the
section: the builder must keep it in the member header, rebase the pointers inside
the views, keep each member's `LC_UUID`, and the kext build flags must select the
same `KALLOC_TYPE_SEGMENT` as the kernel. Add a checker rule and a C++ fixture that
carries a kalloc_type view (VERIFIED code; effect on our kexts INFERENCE).

D2 (high, missed contract). Top-level `__LINKEDIT` is mandatory and is freed.
`OSKext::jettisonFileSetLinkeditSegment` (`libkern/c++/OSKext.cpp:7606-7640`, callers
1365, 1385) panics "FileSet booted with no Linkedit segment" if the collection header
has no `__LINKEDIT`, and without `keepsyms` hands its whole vmaddr/vmsize to
`ml_static_mfree`. The design's layout has region 5 but does not state the
obligations: present even with zero kexts, page-aligned start and size, containing
nothing but kext linkedit (the kernel member's `__LINKEDIT` must stay outside it),
and nothing read from it after bootstrap removal (kext member `LC_SYMTAB` becomes
dangling). Add these to 5.3, the checker, and an L3 negative (collection without
`__LINKEDIT` -> that panic).

D3 (medium, wrong references). `Boot/loader/main.c:227-316` and `build_boot_args`
do not exist. Boot args are filled by `boot_args_begin`
(`Boot/loader/main.c:748-770`, Revision at 751, kaddr/ksize at 763-764);
`BOOT_ARGS_REVISION` is 1 except riscv (`Boot/include/boot_args.h:8-15`). The
loader is being rewritten in parallel (UEFI hand-off work), so section 8 must name
the functions by contract and be coordinated, not by line range.

D4 (medium, misread). `VM_KERNEL_LINK_ADDRESS = 0xfffffe0007004000` holds only for
`PLATFORM=MacOSX` (`makedefs/MakeInc.def:437-447`); the default is
`0xfffffff007004000`. The VIRTBOARD/VMAPPLE build's PLATFORM must be stated. The arm64
kernel is also linked with `-segaddr __PRELINK_TEXT ARM64_PLKSEG_ADDR`
(`MakeInc.def:1037-1038`), 48 MiB below the link address; the design's arm64 layout
and the loader's linear `virtBase/physBase` mapping do not say what happens to that
(empty) kernel segment when the kernel is moved.

D5 (medium, missed contract). On x86_64 `vm_prelink_stext/etext/sinfo/einfo` come from
the kernel's own (empty) `__PRELINK_TEXT`/`__PRELINK_INFO` (`osfmk/i386/i386_vm_init.c:333-336,396-399`),
not from the collection. C10 discusses only `vm_kernel_slid_top`. Every user of
`vm_prelink_*` (kext address checks, `kas_info`, backtrace/unslide) sees kext text as
outside the prelink range. Needs a grep experiment and a decision (INFERENCE that it
is harmless at slide 0).

D6 (medium, arm64 path coverage). The design reads `osfmk/arm/arm_init.c:230-300`
only; an SPTM variant exists (`osfmk/arm64/sptm/arm_init_sptm.c:766,1901`) with a
different linkedit handling (`OSKext.cpp:7621-7626`). boot-path.md says vmapple is not
on the SPTM list; the design must state that and cite it. Also the 2.7 constraints are
`assert()`s: say whether MACH_ASSERT is on in the VIRTBOARD config, otherwise a wrong
layout fails silently later instead of at the assert.

D7 (low). `_PrelinkExecutableSize` is read with `unsigned32BitValue()`
(`OSKext.cpp:2124`); the checker should refuse sizes >= 4 GiB. Fine in practice.

D8 (medium, plan). Step 7 (L1) needs a kext linked by Apple ld64 `-kext` and a test
kernel exporting symbol sets, but the kext build helper is step 9 and E3 (the flag
set) is settled only there; move the helper before step 7. L1's milestone is the test
kernel's own minimal plist reader calling `start`: it validates the builder against
our own reader, not xnu's contract (circular); keep it as a smoke but do not count it
as evidence for R1-R3/C5-C8, which only L2/L3 on real xnu prove.

D9 (medium, test design). L4 matches `KCTest` (an `IOService`, not an
`IOPlatformExpert`) on `IOPlatformExpertDevice` with score 1000 and panics in
`start`. The milestone proves the kext ran, but if it does not panic the boot has no
platform expert; and whether it outranks `IOPanicPlatform` is INFERENCE (E6). State
that L4 is a dead-end fixture and that L6 is the first step proving the real
platform path; make the kext a proper `IOPlatformExpert` subclass if the intent is to
pass `IOPanicPlatform`.

D10 (low, unstated input). Vtable patching maps parent vtable entries to names through
the kernel's full symbol table; the member placed in the collection must be the same
unstripped file (its symtab is read at boot, C7/C8, and its UUID must match the
`--map`). Say the builder refuses a stripped kernel.

D11 (low, process). ADR-50 freezes `Tools/forge` "for Wave 0" (`Docs/DECISIONS.md:1131-1138`);
the draft ADR-K1 should say whether the freeze is still in force rather than lifting
it for one subcommand by assumption. Next free ADR number is 73 (last is ADR-72 at
`Docs/DECISIONS.md:1481`) - correct as stated.

D12 (low, licence). Using `AppCacheBuilder.cpp` (APSL-2.0) and kxld (APSL) as reference
is allowed; the plan must keep a clean-room rule (no transliteration of
`patchVTables`/`getKPI`), and PureDarwin `kc-tools` stays reference only. No GPL
exposure found.

## Simpler architecture?

No simpler design meets the requirement: with `CONFIG_KXLD` off a prelinked fileset is
the only path, and x86 "kernel unmoved, kexts whole" is the minimum. The design is not
too small for x86; for arm64 the split-seg engine is large and its size is unestimated
(E5 only). Not stubs in disguise: slide-0 final pointers are an honest, later-extended
subset (ADR-K2) because `kernel_collection_slide` returns 0 without chained fixups.

## Verified correct

- `CONFIG_KXLD` defined only in `config/MASTER:541`, no `config_kxld` in any MASTER.<arch>.
- C1: `i386_init.c:743-752` condition and call; `ml_static_ptovirt` ORs
  `VM_MIN_KERNEL_ADDRESS` (`machine_routines.c:131-136`) -> physical address.
- C2/C3: `i386_init.c:638-650`, `kernel_mach_header.h:91`.
- C5: MH_FILESET assert `i386_init.c:657-659`; `PE_set_kc_header` lowest top-level
  segment (`pexpert/gen/kcformat.c:79-104`).
- C6: no-chained-fixups return `dyld_kernel_fixups.h:273-275`; multi-start FIXME 312-314.
- C8: `dyld_kernel_fixups.h:378`.
- R1: `bootstrap.cpp:193-209`, no NULL check; R2 `bootstrap.cpp:249`.
- R3: KCID 16-byte panic `OSKext.cpp:10902-10908`; array 10911; KASLR offsets 10922.
- `slidePrelinkedExecutable` fileset early return `OSKext.cpp:6954-6959`;
  `setVMAttributes` skip `8027-8030`; `isInFileset` via `kmod_info->address`
  `16666-16675`; no dealloc for fileset `2187-2196`; E7 (`kc_type` assigned at 2266).
- Version rule `OSKext.cpp:5016-5023`; `IOPanicPlatform` panic
  `IOPlatformExpert.cpp:2356-2368`.
- `__LINKINFO,__symbolsets` sectcreate `MakeInc.def:1139-1145`; aliases
  `Libkern.exports:731,800`; split-seg only arm64e/x86_64 `MakeInc.def:1122-1129`.
- arm64: KC header at `VM_KERNEL_LINK_ADDRESS + slide`, single base pointer
  (`arm_init.c:243-264`); the `arm_vm_init.c` inclusion asserts (2025-2075).
- Repo: `kernelcache.rs` 359 lines; `layout.txt:101 part Tools/forge`; gates refusals
  `gates.sh:269-276`; `sha256` at `codesign.rs:408`.
