<!-- SPDX-License-Identifier: BSD-2-Clause -->
<!-- Copyright (c) 2026 The GRAPHYX Authors -->

# Design: the VIRTBOARD arm64 board (ADR-11) for QEMU `virt`

Status: design only, revised after review, 2026-12-17, branch `wave-2d-boot`. Nothing in
the repository was edited and xnu was not built. Every contract carries **VERIFIED**
(read in source, or observed with a command quoted here) or **INFERENCE** (reasoned, not
observed). Line numbers are into `Kernel/xnu` (xnu-12377.121.6, pristine) unless a path
says otherwise. Experiments: `/tmp/claude-0/s/158806692692/scratchpad/a64/` (QEMU device
trees in `dtb/`, FDT reader `tools/fdt.py`, BTI probe `bti.c`),
`/tmp/claude-0/s/158806692692/scratchpad/crit/` (the reviewer's BTI reproduction) and
`/tmp/claude-0/s/158806692692/scratchpad/uf/` (unifdef behaviour, 2.1).

Inputs read: `Docs/DECISIONS.md` ADR-10, 11, 18, 19, 30, 34, 37, 71; `Docs/STATUS.md`
BUG-02, BUG-06; `Docs/DESIGN.md` 3.2 and `Tools/ci/layout.txt`;
`Docs/design/archive/SYSTEM-DESIGN.md` S07 (lines 1761-1966);
`Docs/spec/QEMU-MINIMAL-PLATFORM.md`; `Boot/loader/*`, `Boot/run-arm64.sh`,
`Tests/boot/smoke-arm64.sh`, `smoke-macho-arm64.sh`; `/home/user/w2d-notes/boot-path.md`
section 5, `compile-arm64.md`, `link-path.md`, `repo-rules.md`, `loader.md`;
`design-arm64-board.critique.md`.

---

## 1. Scope and non-goals

In scope: everything that makes an arm64 xnu kernel configure, compile, link and boot on
QEMU `virt` without Apple's closed Kernel Debug Kit board archive, up to the T0 gate
(`/sbin/launchd` = T0 exits 42, observed as the init-exit panic line):

1. the `VIRTBOARD` machine configuration as a patchseries series on pristine xnu;
2. the replacement for `libVMAPPLE.os.<CONFIG>.a` and the KDK headers, and its home in
   the DESIGN 3.2 layout;
3. the loader's arm64 work: QEMU FDT to Apple device tree (ADT), placement of an arm64
   kernel **or kernel collection** (fileset), `boot_args` values;
4. the QEMU invocation;
5. the contracts of the three arm64 platform drivers that sit on the T0 critical path
   (`VirtualBoardPlatform`, `GICv3`, `VirtualBoardPMGR`): what xnu calls, with what data, in what
   order. Their internal code is the kext design's;
6. the kernel configuration that can exec a static T0 on arm64;
7. the arm64 kernel ABI rule for everything linked into or loaded by the kernel (BTI).

Non-goals: Apple Silicon hardware (ADR-18); hardware-accelerated QEMU (KVM, HVF): VIRTBOARD
is a **TCG-only** board (D-13); the ACPI arm64 path (S07 W3); SMP beyond one CPU (added
since: `design-smp-arm64.md`, which replaces what is said here about processors); arm64e user binaries; SPTM, PPL, TXM, exclaves; the
generic link toolchain (Apple ld64, `setsegname`, `kextsymboltool`, compiler-rt kext
builtins, `libfirehose_kernel`) and the kernel collection builder, which other agents
own (this document states what it requires of them); display, NVRAM, RTC, PCIe.

## 2. The contract xnu imposes

### 2.1 How xnu defines a machine (board)

- **Machine list.** `SUPPORTED_ARM64_MACHINE_CONFIGS` (`makedefs/MakeInc.def:32`);
  VMAPPLE is the only virtual board. VERIFIED.
- **Machine flags.** `MACHINE_FLAGS_ARM64_VMAPPLE = -DARM64_BOARD_CONFIG_VMAPPLE
  -march=armv8.5a+sme2` (`MakeInc.def:95`). The define selects the block at
  `pexpert/pexpert/arm64/board_config.h:307-319` (includes `VMAPPLE.h`; `MAX_L2_CLINE 7`,
  `MAX_CPUS 32`, `MAX_CPU_CLUSTERS 1`, `USE_APPLEARMSMP 1`,
  `NO_XNU_PLATFORM_ERROR_HANDLER 1`). VERIFIED.
- **Board header.** `VMAPPLE.h:32-62` defines `NO_MONITOR`, `NO_ECORE`,
  `HAS_PARAVIRTUALIZED_CTRR`, `VMAPPLE`, `APPLEVIRTUALPLATFORM`, `CPU_HAS_APPLE_PAC`,
  `HAS_PARAVIRTUALIZED_PAC`, `HAS_GIC_V3`, `HAS_ARM_FEAT_SSBS2`, `HAS_ARM_FEAT_SME`,
  `HAS_ARM_FEAT_SME2`, `HAS_ARM_FEAT_PAN3`, `__ARM_PAN_AVAILABLE__`, `__ARM_16K_PG__`,
  `__ARM_RANGE_TLBI__`, `ARM_PARAMETERIZED_PMAP`, `__ARM_MIXED_PAGE_SIZE__`, then
  `apple_arm64_common.h`, `PL011_UART`, `PLATFORM_PANIC_LOG_DISABLED` and GICv3 offsets
  (`:65-80`). It does **not** define `HAS_IPI` (consequence in 2.9). VERIFIED.
- **Derived macros.** `apple_arm64_common.h:62-74` turns `HAS_PARAVIRTUALIZED_CTRR` into
  `KERNEL_INTEGRITY_PV_CTRR`; `:76-78` defines `HAS_APPLE_PAC` only with
  `CPU_HAS_APPLE_PAC && __arm64e__`; `:112` sets `BTI_ENFORCED 1`; `:59` defines
  `APPLE_ARM64_ARCH_FAMILY`, which makes cache cleans to PoC/PoU `dsb`-only
  (`osfmk/arm64/caches_asm.s:217-225,257-272`) and skips `platform_cache_idle_enter`
  (`osfmk/arm64/cpu.c:588-590`). VERIFIED. Consequence: correct under TCG (coherent by
  construction), unsafe under KVM/HVF (D-13).
- **Monitor.** `XNU_MONITOR` is defined per board inside `board_config.h` blocks
  (`:63-65` and the other Apple SoC blocks), not by the absence of `NO_MONITOR`, which is
  read only at `osfmk/arm64/cpu.c:1228`. The VIRTBOARD block defines no `XNU_MONITOR`, so
  there is no PPL monitor. VERIFIED.
- **Arch string.** `ARCH_STRING_FOR_CURRENT_MACHINE_CONFIG ?=` (`MakeInc.def:353`);
  defaulted to `arm64e` only when empty (`:368-374`); `ARCH_FLAGS_ARM64 = -arch
  $(ARCH_STRING_FOR_CURRENT_MACHINE_CONFIG)` (`:381`). The arm64e-only link flags
  `-add_split_seg_info -kernel` are keyed by arch string
  (`LDFLAGS_KERNEL_ONLY_SUBARCH_arm64e`, `:1122-1124`, used at `:1141`). VERIFIED.
- **BTI.** `BTI_BUILD = 1` adds only `-DXNU_BUILT_WITH_BTI` ("-mkernel contains BTI by
  default", `MakeInc.def:58-67`). Experiment (stage-1 clang 21.1.6, `a64/bti.c`, and the
  reviewer's `crit/b.c`): `-mkernel -O2` emits **no** `bti`/`hint #34` for `arm64` or
  `arm64e`; adding `-mbranch-protection=bti` does. VERIFIED. Kernel text is mapped
  guarded when `BTI_ENFORCED` (`osfmk/arm64/arm_vm_init.c:1079-1086`); **boot-collection
  kext text** `__PLK_TEXT_EXEC` is mapped `ARM64_PAGE_GUARDED` too (`:1408`);
  `ml_static_protect` rewrites AP/NX and keeps GP
  (`osfmk/arm64/machine_routines.c:1953-2030`); only the auxiliary KC is unguarded
  (`arm_vm_init.c:1249-1256`); `SCTLR_BT1` is in `SCTLR_EL1_DEFAULT`
  (`proc_reg.h:739-744`). VERIFIED. Consequence: every indirect-branch target in the
  kernel **and in every kext and every library linked into either** needs a landing pad
  on `-cpu max` (D-7).
- **Link address.** `ARM64_LINK_ADDR = 0xfffffe0007004000` (`MakeInc.def:444-447`),
  `-pie -static ... -image_base $(ARM64_LINK_ADDR)` (`:1033-1038`). VERIFIED.
- **Board archive.** For `CURRENT_MACHINE_CONFIG != NONE` the link gets
  `-rdynamic -Wl,-force_load,$(KDKROOT)/System/Library/KernelSupport/lib$(CURRENT_MACHINE_CONFIG).os.$(CURRENT_KERNEL_CONFIG).a`
  (`MakeInc.def:1153-1156`): one archive **per kernel config**. VERIFIED.
- **KDK headers.** With `KDKROOT`, every unit gets `-I$(KDKROOT)/$(KPINCDIR)
  -I$(KDKROOT)/System/Library/KernelSupport` (`:1232-1235`, in `INCFLAGS` `:1237`); the
  link gets `-L$(KDKROOT)/usr/local/lib/kernel/platform` (`:916-917`). VERIFIED.
- **SPTM.** Per SoC from `SPTM_ENABLED_SOCS_MacOSX` (`:34`, `:1175-1186`); off for a board
  not listed. VERIFIED.
- **Configuration files.** `doconf -c -cpu arm64 -soc <machine_lc> -platform MacOSX`
  (`osfmk/conf/Makefile:24-26`); file choice `MASTER.arm64.<soc>.<platform>`,
  `MASTER.arm64.<soc>`, `MASTER.arm64.<platform>`, `MASTER.arm64`
  (`SETUP/config/doconf:186-191`); `SOC_IS_VIRTUALIZED` only when `awk
  substr($0,0,2)` of the SoC name is `vm` (`:111`; implementation-defined in awk, safe
  because `Kernel/make.sh:36-41` pins bsdutils awk); the MASTER text goes through
  `unifdef -t -DSOC_CONFIG_${SOC_CONFIG} ...` (`:212`). VERIFIED.
  `MASTER.arm64.MacOSX` already branches on SoC: `:17-23` (`ARM_EXTRAS_BASE`),
  `:48-52` (`SOC_CONFIG_t8020 || SOC_IS_VIRTUALIZED`), `:61-65` (`CPU_COUNTERS_BASE`),
  `:71-75` (`PARAVIRT_BASE`). VERIFIED. Experiment (`scratchpad/uf`, buildtools
  unifdef): with `-DSOC_CONFIG_virtboard` a `#if SOC_CONFIG_virtboard/#elif/#else` block
  resolves to the virtboard line; with another SoC it passes through unresolved, exactly as
  `SOC_CONFIG_t8020` at `:48` already does for every non-t8020 board. VERIFIED. Whether
  doconf's later `sed` makes the unresolved block harmless for other boards is what
  Apple's `:48` already relies on (INFERENCE; experiment E1 in 9).
- **Correction to `boot-path.md` 3.3/5.** The arm64 MacOSX kernel is configured from
  `MASTER.arm64.MacOSX`; `config_enforce_signed_code` and `secure_kernel` are only in
  `MASTER.arm64:19,24`. VERIFIED.
- **Option semantics.** A `files` line is compiled only when all its options are set,
  `not` negates (`SETUP/config/mkmakefile.c:353-372`). `nos_arm_asm`/`nos_arm_pmap` are
  declared (`config/MASTER:331-332`) and set by no public MASTER. VERIFIED.
- **DEVELOPMENT adds units.** `KERNEL_DEV` adds `mach_assert config_xnupost ...`
  (`MASTER.arm64.MacOSX:26`); `config_xnupost` compiles `osfmk/arm64/platform_tests.c`
  and `platform_tests_asm.s` (`osfmk/conf/files.arm64:111-112`). No arm64 DEVELOPMENT
  compile has been run. VERIFIED (that it is unrun: `compile-arm64.md`).

### 2.2 What the closed archive stands for, file by file

The archive stands for the `nos_arm_asm`/`nos_arm_pmap` lines of `files.arm64` under
`config_pmap_ppl`. INFERENCE for "only these" (the archive is closed and is not inspected;
the first VIRTBOARD link's undefined list is the oracle, step S5).

| File (`files.arm64` line) | Public state | VIRTBOARD needs |
|---|---|---|
| `arm/pmap/pmap.c` (10) | fails: `arm64/ppl/sart.h` absent (`pmap.c:87`); includes `arm64/ppl/uat.h` (`:88`), nothing of which is used; calls `sart_bootstrap()` (`:2337`) | `sart.h` from KernelSupport; `sart_bootstrap` from our library; the `uat.h` include removed by patchseries 0006 |
| `arm/pmap/pmap_data.c` (12) | fails: `pmap_mark_page_for_cache_flush` (defined `:4181`, return type on `:4180`) has no prototype; nothing in the public tree calls it | prototype patch 0005 |
| `pmap_cs.c`, `pmap_iommu.c`, `pmap_misc.c`, `pmap_ppl_interface.c` (11, 13-15) | compile | none |
| `arm64/start.s` (65) | fails: `#include <arm64/tunables/tunables.s>` (`:36`), macro `APPLY_TUNABLES` (`:784-787`) | `tunables.s` from KernelSupport |
| `arm64/machine_routines_asm.s` (72) | fails: `CPU_OVRD` under `#if !NO_CPU_OVRD` (`:1643-1651`, `:1677-1680`) | `NO_CPU_OVRD 1` in `VIRTBOARD.h` (knob used by Apple boards: `board_config.h:201,217,273,295`) |
| `caches_asm.s`, `locore.s`, `iofilter_asm.s`, `iofilter.c`, `gxf_exceptions.s`, `pinst.s`, `cswitch.s`, `pcb.c`, `arm/machine_routines_apple.c` | compile as VMAPPLE/arm64e | re-probe as VIRTBOARD/arm64 (S1) |
| `amcc_rorgn_*` (38-41) | not published | nothing (2.4) |

All rows VERIFIED except the re-probe column.

### 2.3 Pointer authentication

- Non-paravirtual PAC key setup is empty: `SET_JOP_KEY_REGISTERS`/`SET_ROP_KEY_REGISTERS`
  have bodies only under `HAS_PARAVIRTUALIZED_PAC` (`osfmk/arm64/pac_asm.h:99-140`).
  VERIFIED.
- An `arm64` build turns off `HAS_APPLE_PAC` (`apple_arm64_common.h:76-78`),
  `SCTLR_PAC_KEYS_DEFAULT` is 0 (`proc_reg.h:732-736`), `cpuid.c:92-96` reports
  `CPU_ARCH_ARMv8`, the kernel subtype is `CPU_SUBTYPE_ARM64_V8` (`cpu.c:729-735`); the
  grading gives V8=10, ALL=9, no arm64e row (`bsd/dev/arm/kern_machdep.c:86-95`).
  VERIFIED. `__has_feature(ptrauth_calls)` is false for `-arch arm64` (experiment `m.c`).
  VERIFIED. `-cpu max` still implements PAuth/FPAC; with keys never enabled this is inert
  (INFERENCE; S0 records the ID fields).

### 2.4 Kernel integrity regions (`rorgn_*`)

The interface (`osfmk/arm64/amcc_rorgn.h:38-45`) and every caller compile only under
`KERNEL_INTEGRITY_KTRR || _CTRR || _PV_CTRR` (`machine_routines.c:610-617,1539-1543`,
`arm/arm_init.c:804-806`, `kern/zalloc.c:6627-6662`, `pmap.c:90-92`,
`platform_tests.c:1465`). `VIRTBOARD.h` defines none of `HAS_PARAVIRTUALIZED_CTRR`,
`HAS_KTRR`, `HAS_CTRR`, so no `rorgn_*` is referenced. VERIFIED (references); the link
confirms it at S5.

### 2.5 Sites guarded by `APPLEVIRTUALPLATFORM` or `VMAPPLE`

Found by `grep -rn 'APPLEVIRTUALPLATFORM\|VMAPPLE' osfmk bsd pexpert iokit` and each
read. The first table version missed nine sites; this one lists all hits outside
`VMAPPLE.h`/`board_config.h`. VERIFIED unless marked.

| Site | What it does | VIRTBOARD |
|---|---|---|
| `pac_asm.h:100-140,236-241`, `machine_routines_asm.s:110-134`, `cswitch.s` PAC | `hvc #0` PAC hypercalls; MTE-only paths | compiled out (no `HAS_PARAVIRTUALIZED_PAC`, no MTE) |
| `arm64_hypercall.c:35-292` | Apple OEM hypercalls; `hvg_is_hcall_available` issues `hvc #0` `VMAPPLE_PAC_NOP` (`:193-198`) | patch 0004: `#if VMAPPLE`; VIRTBOARD takes Apple's `#else` (`:293-313`) |
| `bsd/kern/hvg_sysctl.c:183-210` (`bsd/conf/files:506`) | `STARTUP(SYSCTL)` probe every boot | safe after 0004 |
| `arm/locks_arm.c:208-221` | `lck_init_pv` | only with `config_pv_ticket`; not set (VIRTBOARD is not `SOC_IS_VIRTUALIZED`) |
| `machine_routines_asm.s:1552-1574` | sleep: PSCI `CPU_OFF`/`SYSTEM_SUSPEND` by `hvc 0` then `b .` | keep (PSCI over HVC, D-5) |
| `machine_routines_asm.s:1659-1663` | Apple IPI register after `wfi` | unreachable: the branch above ends in `hvc; b .` |
| `arm/arm_init.c:191,367` | defines/sets `reset_vector_vaddr` | keep: it is the CPU-start entry (`VirtualBoardPMGR` contract, 2.9) |
| `cpu.c:93-100,350-354,1113-1125` | sleep entry passes `reset_vector_vaddr` PA | keep |
| `arm/cpu_common.c:695` | no power-down poll on virtual | keep |
| `caches_asm.s:174` | skips Apple implementation registers | keep |
| `cswitch.s:62-66,129-133` | SSBS saved only if `gARM_FEAT_SSBS` | keep |
| `proc_reg.h:707-709` | EPAN made optional | keep |
| `proc_reg.h:1802`, `arm/memory_types.h:44`, `arm/loose_ends.c:380` | `VM_WIMG_RT` as write-combine | keep |
| `arm/rtclock.c:91` | timebase handling on virtual | keep (INFERENCE that it is benign under TCG; S6 sees the tick) |
| `kern/debug.c:1352` | debugger path difference | keep |
| `machine_routines.c:3224,3253` | MTE-only | out |
| `arm/machine_routines_apple.c:46` | Apple-SoC-specific skip | keep |
| `bsd/kern/mach_loader.c:119` with `kern/host.c:401` | `ALLOW_FORCING_ARM64_32` | keep (unused by T0) |
| `sleh.c:3076-3077,3122-3127`, `pexpert/arm/pe_fiq.c:71-172` | GICv3 group-0 FIQ for the timer | keep |
| `start.s:750-759` | `#if !VMAPPLE`: `cmp` of x0 with `SCTLR_EL1_DEFAULT` after `MSR_SCTLR_EL1_X0` | harmless: see below |
| `sme.c:82,105` | SME | out with `HAS_ARM_FEAT_SME*` |

`start.s:750-759`: `MOV64 x0, SCTLR_EL1_DEFAULT; MSR_SCTLR_EL1_X0; isb` then under
`!VMAPPLE` `MOV64 x1, SCTLR_EL1_DEFAULT; cmp x0, x1; bne .`. Without
`KERNEL_INTEGRITY_KTRR` the macro is a plain `msr SCTLR_EL1, x0` (`start.s:76-89`), so x0
still holds the constant and the compare always passes. No code reads SCTLR_EL1 back
against the default (only `rsr64("SCTLR_EL1")`: `osfmk/arm/commpage/commpage.c:465`).
VERIFIED. A bit that `-cpu max` does not implement is ignored; it does not hang. The
real silent early failures are exceptions into the `b .` vectors (`start.s:113-123,
246-279`) and the fileset `bne .` (`start.s:568`).

### 2.6 Entry and early-boot contract

- **Entry.** `_start` at EL1, MMU off, `x0` = PA of `boot_args` (`start.s:320-321,
  484-485`). VERIFIED.
- **`boot_args` v2** (`pexpert/pexpert/arm64/boot.h:50-64`); `arm_vm_init` takes
  `gVirtBase`/`gPhysBase` (`arm_vm_init.c:1826-1827`), free memory starts at
  `topOfKernelData` (`:1941`). VERIFIED. The loader fills it (`Boot/loader/main.c:
  982-986,1049-1053`). VERIFIED.
- **Kernel image forms** (`arm/arm_init.c:236-290`). VERIFIED:
  1. `MH_FILESET` primary collection containing the kernel: `slide = k_mh -
     first_segment.vmaddr`; the **collection** header must sit at
     `VM_KERNEL_LINK_ADDRESS + slide` (`:248-253`, `assert(kc_mh->filetype ==
     MH_FILESET)`), then `kernel_collection_slide` and `PE_set_kc_header`. `start.s`
     computes the mapping base from the first segment when `MH_DYLIB_IN_CACHE` is set
     (`start.s:556-575`, `bne .` on a malformed header).
  2. Static kernel or static prelinked kernelcache: `slide = k_mh -
     VM_KERNEL_LINK_ADDRESS`; rebasing only via `__thread_starts` (`:276-295`).
  Nothing on arm64 loads a separate boot collection. So **kexts reach an arm64 kernel
  only inside form 1 or a prelinked form 2**.
- **Bootstrap mapping.** `create_bootstrap_mapping` uses L2 block entries
  (`start.s:427-459`) from the image header (`:599-603`): VA and PA must be congruent
  modulo the 32 MiB 16K-granule L2 block, anchored at the **image start** (the kernel
  header in form 2, the collection header in form 1). VERIFIED.
- **Device tree in boot order** (VERIFIED by reading):
  1. `/chosen` exists (`arm_init.c:399-400`); `dram-base`, `dram-size` u64
     (`:556-572`).
  2. `/chosen debug-enabled` (optional u32): `debug_enabled` defaults FALSE
     (`pexpert/arm/pe_init.c:55`), set only from this property (`:482-497`);
     `PE_i_can_has_debugger` returns debug flags only when set (`:625-637`), and
     `osfmk/kern/debug.c:474` gates on it. Without it `debug=` is ignored.
  3. `/cpus/cpuN`: `state "running"` (`machine_routines.c:1082-1086`), `reg` = MPIDR
     affinity (`:1219`), optional properties (`:1216-1295`); boot CPU `cpu_id` equals
     `TPIDR_EL0` (`:1347-1351`); `timebase-frequency` (`pe_identify_machine.c:57-135`).
  4. `/arm-io` `device_type`, `ranges` (second cell = SoC base)
     (`pe_identify_machine.c:163-178`); SoC base 0 disables serial
     (`pe_serial.c:903-907`) and frequencies (`pe_identify_machine.c:45`).
  5. `/arm-io/gic` `reg` = four u64 relative to SoC base, else panic (`pe_fiq.c:81-120`).
  6. `defaults` node (panic `pe_serial.c:831-833`), `serial-device` phandle to a node
     with `AAPL,phandle`, `compatible` first string `arm,pl011` (`strcmp`), `reg`
     (`pe_serial.c:711-731,799-811`).
  7. `/chosen random-seed` (`pexpert/gen/pe_gen.c:177-188`).
  8. Optional: `/chosen/memory-map`, `/product`, `pram` (`pe_init.c:157-533`).
- **IOKit interrupt translation.** IOKit turns `interrupts`/`interrupt-parent` into
  `IOInterruptSpecifiers` only when the parent node has `interrupt-controller`,
  `#interrupt-cells` and `AAPL,phandle`
  (`iokit/Kernel/IODeviceTreeSupport.cpp:159-180,573,659-664,810`). VERIFIED.
- **Serial / timer.** PL011 under `PL011_UART` (`pe_serial.c:31-33`); `pe_init_fiq`
  enables PPI 27 as group 0 (`pe_fiq.c:144-148`). No GICv3 `IOInterruptController`
  exists in the tree. VERIFIED.

### 2.7 Exec of a static T0 on arm64

RELEASE refuses a static `MH_EXECUTE` by header shape
(`bsd/kern/mach_loader.c:1326-1344`). Enforcement defaults to 0 without
`CONFIG_ENFORCE_SIGNED_CODE` (`kern_cs.c:94-100`; `mach_loader.c:1935-1937`). No
code-signing monitor (2.1 Monitor). T0 meets the arm64 4 GB hard-pagezero rule
(`mach_loader.c:1087-1093`; `Tests/boot/t0/run.sh:120-121`). VERIFIED. No AMFI policy
means MACF has nothing to refuse (INFERENCE).

### 2.8 QEMU `virt` facts (QEMU 8.2.2, observed)

`-machine virt,gic-version=3,virtualization={off,on} -cpu max`, DTB dumped and decoded.
VERIFIED: RAM at 0x40000000; PL011 0x09000000/0x1000 (`"arm,pl011","arm,primecell"`);
GICv3 GICD 0x08000000/0x10000, GICR 0x080a0000/0xf60000; timer PPIs INTID 29, 30, 27
(virtual), 26; PMU PPI 7 (INTID 23); `/chosen rng-seed`; `/psci method "hvc"` with
`virtualization=off`. SoC base 0x08000000 gives GIC offsets 0/0xa0000 and PL011
0x1000000.

Since `Docs/design/platform-nvram.md` the window starts at the second flash unit
(0x04000000, size 0x3c000000) when the board has it, for the NVRAM banks; every offset
below is then 0x04000000 larger. Without the flash it is as written here.

### 2.9 From IOKit to `bsd_init`: the CPU and interrupt contract

This is the path the first version left "unknown". It is fixed by source. VERIFIED:

1. `osfmk/kern/startup.c:904-922`: after `PE_lockdown_iokit()` the bootstrap thread
   calls `kperf_init_early()` (`:915`) then `bsd_init()` (`:922`).
   `kperf_init_early` (`osfmk/kperf/kperf.c:83`), `mcache_init`
   (`bsd/kern/mcache.c:191`, from `bsd_init.c:714`) and `uipc_mbuf_mcache.c:1128` call
   `ml_wait_max_cpus()`, which sleeps until `MAX_CPUS_SET`
   (`osfmk/arm/machine_routines_common.c:1383-1393`).
2. With `USE_APPLEARMSMP` the only arm64 caller of `ml_set_max_cpus` is
   `cpu_boot_thread` (`iokit/Kernel/arm/AppleARMSMP.cpp:167`). (`IOCPU.cpp:632` calls it
   from `IOCPUInterruptController::initCPUInterruptController`, which no VIRTBOARD driver
   instantiates.) `cpu_boot_thread` first waits for an `IOPlatformExpert` (`:155-157`),
   then creates `PassthruInterruptController` and blocks in `waitForChildController`
   (`:159-163`; semaphore, `PassthruInterruptController.cpp:100-107`). **So without a
   GIC driver registered as the Passthru child the kernel hangs silently after
   `PE_lockdown_iokit`.** `IOPMGR` is waited for after (`:169-172`).
3. `register_aic_handlers` (`:111-151`) waits for an `IOPlatformDevice` with
   `device_type "cpu"` and matching `reg` (`:89-110`), panics if it has no
   `IOInterruptSpecifiers` (`:120-122`); with **exactly 3** specifiers it registers 0
   and 2 as IPI sources and, on a `!HAS_IPI` board, sets `aic_ipis = true`
   (`:126-138`); specifier 1 is the PMI if a handler exists (`:141-147`).
4. Without `HAS_IPI`, `ml_cpu_signal`, `ml_cpu_signal_deferred` and
   `ml_cpu_signal_retract` panic "Platform does not support ACC Fast IPI"
   (`osfmk/arm64/machine_routines.c:253-330`); `cpu_signal_internal` routes deferred and
   cancel to `PE_cpu_signal_deferred`/`PE_cpu_signal_cancel`
   (`osfmk/arm/cpu_common.c:505-518,580-590`); `PE_cpu_signal` uses
   `gAIC->sendIPI(cpu_id, false)` only when `aic_ipis` (`AppleARMSMP.cpp:328-335`).
5. `processor_boot(master)` -> `cpu_start` -> `cpu_machine_init` ->
   `PE_cpu_machine_init` sends the boot CPU a self-IPI (`AppleARMSMP.cpp:300`,
   `cpu_common.c:758`, `kern/processor.c:1332-1343`). So the first boot with an
   `IOPMGR` panics unless the CPU nub has 3 specifiers and the GIC driver implements
   `IOInterruptController::sendIPI(unsigned cpu_id, bool deferred)` and
   `cancelDeferredIPI(unsigned cpu_id)` (`iokit/IOKit/IOInterruptController.h:107-108`;
   exported, `config/IOKit.exports:1141,1147`).
6. CPU start: `IOPMGR::enableCPUCore` (`iokit/IOKit/IOPMGR.h:40-134`, exported
   `IOKit.exports:1411-1415,1871`); `PE_cpu_start_from_kext` panics "unimplemented"
   (`AppleARMSMP.cpp:264`); the entry PA given is `ml_vtophys(LowResetVectorBase)`
   (`AppleARMSMP.cpp:277-280`), whose vector at offset 0 branches to `reset_vector`
   (`start.s:103-113`), `reset_vector_vaddr` set at `arm_init.c:191,367`.

Driver set for T0, all mandatory: `VirtualBoardPlatform` (step 2's `IOPlatformExpert` and the
nubs of step 3), `GICv3` (step 2's child, steps 3-5), `VirtualBoardPMGR` (step 6; needed
because `processor_boot` and later CPU events go through it, INFERENCE for `-smp 1`
beyond the IPI; S8 observes).

---

## 3. Decisions in brief (ADR drafts in section 8)

D-1 VIRTBOARD is an xnu machine configuration made Apple's way; its MASTER differences are
`SOC_CONFIG_virtboard` branches inside `MASTER.arm64.MacOSX`, not a copied file. D-2 plain
`arm64`. D-3 the KDK is replaced by a GRAPHYX KernelSupport directory passed as
`KDKROOT`. D-4 no `rorgn_*`. D-5 EL1, `virtualization=off`, PSCI over HVC, Apple
hypercalls only under `VMAPPLE`. D-6 the arm64 T0 kernel is DEVELOPMENT, and DEVELOPMENT
is in the compile floor from the first step. D-7 BTI is part of the arm64 kernel ABI:
xnu, every kext, and every library linked into either. D-8 zero-slide placement anchored
on the image start (collection header for a fileset). D-9 drivers `VirtualBoardPlatform`,
`GICv3`, `VirtualBoardPMGR`, all three on the T0 path. D-10 deferred IPIs are sent as
immediate SGIs. D-11 DEVELOPMENT boot images set `/chosen debug-enabled`; RELEASE ones
never. D-12 arm64 kexts are delivered in an `MH_FILESET` boot collection that the loader
maps whole. D-13 VIRTBOARD is a TCG-only board.

## 4. Components

### 4.1 Patch series `Manifests/xnu/patches/arm64-virtboard/` (APSL-2.0, `fate: permanent`)

patchseries files (exact hunks, no fuzz, new files via `/dev/null`; `repo-rules.md` 2.7);
entry `arm64-virtboard` appended to `series` after `ptrauth-qualifier-without-options`.

1. `0001-makedefs-virtboard-machine.patch` (`makedefs/MakeInc.def`): `:32` add `VIRTBOARD`;
   after `:95` `MACHINE_FLAGS_ARM64_VIRTBOARD = -DARM64_BOARD_CONFIG_VIRTBOARD -march=<S0>
   -mbranch-protection=bti`; after `:1124` `LDFLAGS_KERNEL_ONLY_SUBARCH_arm64 =
   $(LDFLAGS_KERNEL_ONLY_SUBARCH_arm64e)` (the collection builder needs split-seg info;
   INFERENCE, checked at S5).
2. `0002-pexpert-virtboard-board.patch`: new `pexpert/pexpert/arm64/VIRTBOARD.h` = `VMAPPLE.h`
   minus `HAS_PARAVIRTUALIZED_CTRR`, `VMAPPLE`, `CPU_HAS_APPLE_PAC`,
   `HAS_PARAVIRTUALIZED_PAC`, `HAS_ARM_FEAT_SME`, `HAS_ARM_FEAT_SME2`, plus `VIRTBOARD 1`,
   `NO_CPU_OVRD 1`; every remaining feature macro kept only if S0 shows the feature in
   `-cpu max`'s ID registers. `HAS_IPI` stays undefined (GIC SGIs are the IPIs, 2.9).
   `board_config.h`: an `ARM64_BOARD_CONFIG_VIRTBOARD` block after `:319`, values as
   VMAPPLE, no `XNU_MONITOR`.
3. `0003-config-virtboard-master.patch`: in `config/MASTER.arm64.MacOSX`, `#elif
   SOC_CONFIG_virtboard` / `ARM_EXTRAS_BASE = [ config_pmap_ppl nos_arm_asm nos_arm_pmap ]`
   before the `#else` at `:21`; `CPU_COUNTERS_BASE` empty for virtboard (`:61` becomes `#if
   SOC_IS_VIRTUALIZED || SOC_CONFIG_virtboard`); `PARAVIRT_BASE` already empty for a
   non-`vm` SoC. The T0 root option the x86_64 lane chooses (`boot-path.md` X9/X10) is
   added the same way. `config/MASTER`: `options NOS_ARM_RORGN # <nos_arm_rorgn>` beside
   `:331-332`; `osfmk/conf/files.arm64:38-41` gain `nos_arm_rorgn`. Gated by E1.
4. `0004-arm64-hypercalls-only-on-vmapple.patch` (`arm64_hypercall.c:35`):
   `APPLEVIRTUALPLATFORM` -> `VMAPPLE`.
5. `0005-pmap-data-prototype.patch` (`osfmk/arm/pmap/pmap_data.h`): prototype for
   `pmap_mark_page_for_cache_flush(pmap_paddr_t)` (defined `pmap_data.c:4181`).
6. `0006-pmap-drop-uat-include.patch` (`osfmk/arm/pmap/pmap.c:88`): remove
   `#include <arm64/ppl/uat.h>`, which nothing in the public pmap uses (grep `uat_`:
   none, VERIFIED). Replaces the first version's empty `uat.h`.

Not patched: the force-load line (D-3), `start.s` (`tunables.s` comes from
KernelSupport), any `rorgn` code (D-4).

### 4.2 KernelSupport: `Manifests/xnu/KernelSupport/VIRTBOARD/` (BSD-2-Clause)

Home per ADR-71 (source of ours that belongs to an upstream component); subdirectories of
`Manifests/xnu` need no layout line (`repo-rules.md` 2.5). Rationale against the
`Kernel/libcc_kext` precedent (`layout.txt:41-44`) is in D-3.

```
Manifests/xnu/KernelSupport/VIRTBOARD/
  README.md          contract of every file and symbol; states that each file named after an
                     Apple path is written from public call sites only, never from a KDK
  include/arm64/tunables/tunables.s
  include/arm64/ppl/sart.h
  src/sart.c
  build.sh           stages the KDK directory; builds libVIRTBOARD.os.<CONFIG>.a per config
  flags.mk           the compile flags of the archive (see below)
```

- `tunables.s`: `.macro APPLY_TUNABLES midr, tmp1, tmp2` empty for
  `ARM64_BOARD_CONFIG_VIRTBOARD` (a generic ARMv8 board has no implementation tunables;
  README says so), `#error` for any other board. Contract `start.s:784-787` (`x12` =
  `MIDR_EL1`). The macro also carries no BTI issue (it is inline).
- `sart.h`: `void sart_bootstrap(void);` (sole use `pmap.c:2337`).
- `sart.c`: `sart_bootstrap()` searches the ADT for a SART node; VIRTBOARD has none; finding
  one panics `"sart: SART hardware is not supported on VIRTBOARD"`. Compiled with
  `-mbranch-protection=bti`.
- Anything else S5's link leaves undefined is added here, contract first.
- **Re-decision point.** If S5 shows `sart_bootstrap` is the only symbol, the archive is
  kept anyway, because the force-load line demands a file per config
  (`MakeInc.def:1153-1156`) and the alternative is patching the link line (rejected in
  D-3); the decision is recorded again after S5.
- **Flags.** `flags.mk` lists the flags the archive is compiled with:
  `-arch arm64 -mkernel -nostdinc -mbranch-protection=bti -DKERNEL -DKERNEL_PRIVATE
  -DXNU_KERNEL_PRIVATE -DMACH_KERNEL_PRIVATE -DARM64_BOARD_CONFIG_VIRTBOARD
  -D$(CONFIG)` and `-I` the run's `EXPORT_HDRS/{osfmk,bsd,pexpert,libkern,iokit}` plus
  `KernelSupport/include`. `sart.c` uses only the SecureDT and panic interfaces, so this
  explicit list is sufficient; `build.sh` also compares it, as a check, with the flags of
  `osfmk/arm64/cpu.o` taken from the same run's `VERBOSE=YES` log **after** the compile
  phase, and fails on a missing `-D`/`-mbranch-protection` (INFERENCE that the check is
  enough; S5).
- **Order.** `Kernel/make.sh` arm64: (1) `make exporthdrs`; (2) `build.sh stage`
  (headers into `<run>/kdk/System/Library/KernelSupport/`); (3) `build.sh lib CONFIG`
  for each of `RELEASE` and `DEVELOPMENT`; (4) the main make. Step (3) needs only
  exported headers, so nothing is circular.
- **Stamp.** The xnu copy stamp keys only the tree id and the series patches
  (`Tools/forge/src/patch.rs:53-63`, VERIFIED), so `build.sh` keeps its own stamp
  (`<run>/kdk/.stamp` = hash of every file under `KernelSupport/VIRTBOARD/` and of the
  `EXPORT_HDRS` tree id) and rebuilds when it changes.
- Licence: BSD-2-Clause, compiled against APSL headers, as `Kernel/libcc_kext` is.

### 4.3 Loader (`Boot/loader`, part)

New `fdt.c`/`fdt.h` (FDT reader) and `adt-arm64.c` (Apple tree through `dt_*`,
`Boot/loader/dtree.h:64-99`). Input: FDT from the UEFI configuration table
(`EFI_DTB_TABLE_GUID`; INFERENCE that AAVMF publishes it, S3 prints it).

| ADT | Value | From |
|---|---|---|
| `/` `compatible`, `model` | `"graphyx,virtboard"`; FDT `model` | constant; FDT |
| `/chosen` `dram-base`, `dram-size` | u64 RAM range containing the image | `/memory` |
| `/chosen` `random-seed` | 64 bytes, `EFI_RNG_PROTOCOL` mixed with FDT `rng-seed`; refuse with neither | |
| `/chosen` `debug-enabled` | u32 1 only when the boot image is DEVELOPMENT and boot-args contain `debug=` (D-11); absent otherwise | image manifest |
| `/chosen/memory-map` | `RAMDisk`, `DeviceTree` ranges | loader |
| `/cpus/cpuN` (`design-smp-arm64.md` 3 and 5) | `device_type "cpu"`, `state "running"` or `"waiting"`, `reg` = MPIDR affinity, `cpu-id` N, `timebase-frequency` = `CNTFRQ_EL0`, `AAPL,phandle`, `interrupt-parent` = gic phandle, `interrupts` = **three** cells, 1024 + 32N + `<SGI 0> <PPI 23 (PMU)> <SGI 1>` (IPI, PMI, deferred IPI; 2.9 step 3) | FDT `/cpus`, FDT PMU node |
| `/arm-io` | `device_type "virtboard-io"`, `ranges` = {0, 0x08000000, 0x38000000} | FDT `reg`s |
| `/arm-io/gic` | `compatible "arm,gic-v3"`, `reg` four u64, `interrupt-controller` (empty), `#interrupt-cells` = 1 (cell = GIC INTID; a private one has a number for each processor, ADR-574), `AAPL,phandle` | FDT `arm,gic-v3` |
| `/arm-io/uart0` | `compatible "arm,pl011"`, `reg`, `AAPL,phandle`, `interrupts` = <SPI 1 = INTID 33>, `interrupt-parent` | FDT pl011 |
| `/arm-io/psci` | `compatible "arm,psci-1.0"`, `method` | FDT `/psci` |
| `/defaults` | `serial-device` = uart0 phandle | |
| `/product` | `product-name "VIRTBOARD"` | constant |

The one-cell INTID encoding is ours: `GICv3` is the only consumer of the specifiers
(INFERENCE that IOKit passes the cells through opaque; S8 checks the specifier bytes).

**Image forms.** The loader accepts (a) a plain kernel Mach-O (S4-S7 bring-up) and (b) an
`MH_FILESET` boot collection (S8 on). For (b) the existing fileset walk
(`Boot/loader/macho.c:242-318`) is extended to map **every** `LC_SEGMENT_64` of the
collection (kernel and kext members alike), not only the `com.apple.kernel` member.

**Placement (D-8).** Let `A` be the image anchor: the kernel's mach header in (a), the
collection's mach header in (b); its VA must be `L = VM_KERNEL_LINK_ADDRESS =
0xfffffe0007004000` (2.6). Choose RAM `P` with `P mod 32 MiB = L mod 32 MiB`, load every
segment at `P + (vmaddr - L)`, `physBase = P - 0x4000`, `virtBase = L - 0x4000`, slide 0.
`topOfKernelData` = end of the last kept object (image, device tree, ramdisk,
boot_args). `memSize` as today (`main.c:1049-1053`). Copy after `ExitBootServices` when
firmware owns the window (`loader.md` 2.2).

### 4.4 Build integration

- `Kernel/make.sh:21` arm64: `ARCH_CONFIGS=ARM64 MACHINE_CONFIGS=VIRTBOARD
  ARCH_STRING_FOR_CURRENT_MACHINE_CONFIG=arm64 KDKROOT=$run/$target/kdk
  KERNEL_CONFIGS="RELEASE DEVELOPMENT"`, with the 4.2 order before the main make.
- **BTI everywhere (D-7).** `-mbranch-protection=bti` is added to: the VIRTBOARD machine
  flags (xnu); the arm64 kext build of `Kernel/Extensions/*`; `Kernel/libcc_kext`
  (compiler-rt kext builtins) arm64 flags; `Manifests/libfirehose_kernel` arm64 flags;
  `KernelSupport/VIRTBOARD/flags.mk`. A shared check `Tools/ci/check-bti.sh <obj|archive|
  macho>` (our code, BSD-2-Clause) disassembles with `llvm-objdump` and fails when an
  exported function, a vtable-referenced function or an address-taken function does not
  start with `bti c`/`bti jc`/`pacibsp`. Run on every archive and kext in CI.
- `Manifests/xnu/manifest.toml`: no new component; KernelSupport has its own stamp
  (4.2).
- Boot image: (a) `kernel.development.virtboard` placed by `Boot/image.sh` for S6-S7; (b) the
  boot collection from the collection lane for S8 on. Requirements on that lane: an
  `MH_FILESET` whose header VA is `L`, first member `com.apple.kernel` with `__TEXT`
  first, kext members built with BTI.
- Docs/layout: `Docs/DESIGN.md` 3.2 `Manifests/<component>/` line gains
  "`xnu/KernelSupport/<BOARD>/`, our KDK board support"; each kext gets `comp
  Kernel/Extensions/<Name>`, a DESIGN 3.2 mention and `Manifests/<Name>/manifest.toml`;
  `Tools/ci/check-bti.sh` needs no layout line (`Tools/ci` is declared). DECISIONS gets
  section 8; ADR-11's "`rorgn_*` provided by our code" is superseded by D-4.

### 4.5 QEMU invocation

`Boot/run-arm64.sh:86-87`: `-machine virt,gic-version=3,virtualization=off,secure=off
-accel tcg -cpu max -smp 1 -m 2048` with AAVMF pflash, `-serial file:<log> -no-reboot`;
the script refuses `-accel kvm|hvf` for an VIRTBOARD kernel (D-13). `cortex-a57` lacks
TGran16 (INFERENCE; S0 measures). `secure=off` so group 0 reaches non-secure EL1 as FIQ
(INFERENCE; S6). `Docs/spec/QEMU-MINIMAL-PLATFORM.md:48` updated with it.

### 4.6 arm64 platform drivers (contracts here, code in the kext design)

Under `Kernel/Extensions/`, BSD-2-Clause, `org.graphyx.driver.VirtualBoard*`, built with BTI:

- `VirtualBoardPlatform` (`IODTPlatformExpert` subclass, matches root `"graphyx,virtboard"`):
  publishes `/arm-io` children **and `/cpus` children** as `IOPlatformDevice` nubs
  (2.9 step 3); time of day 0 until a PL031 driver exists (INFERENCE that BSD accepts
  it). Milestone: `IOPlatformExpert` match.
- `GICv3` (`IOInterruptController`): matches `/arm-io/gic`; registers itself as the
  child of the passthrough controller (`PassthruInterruptController` `setChildController`
  path, `AppleARMSMP.cpp:159-163`); owns SGIs, PPIs except 27, SPIs; GICR wake and
  ICC group 1 enable for its interrupts (group 0/PPI 27 stays with `pe_fiq.c`);
  `sendIPI(cpu, deferred)` writes `ICC_SGI1R_EL1` for SGI 0 (immediate) or SGI 1
  (deferred, D-10) targeted by the CPU's MPIDR affinity; `cancelDeferredIPI` is a
  no-op by D-10. Milestone: `cpu_boot_thread` passes `ml_set_max_cpus`.
- `VirtualBoardPMGR` (`IOPMGR`): `enableCPUCore(cpu, entry_pa)` = PSCI `CPU_ON(mpidr,
  entry_pa, 0)` over `/arm-io/psci method`; `disableCPUCore` = PSCI `CPU_OFF`; idle
  `wfi`. Milestone: `processor_boot` of the master completes and the self-IPI arrives.

## 5. Data structures and interfaces

- `struct fdt { const uint8_t *blob; uint32_t size, off_struct, off_strings,
  size_strings; }`; `fdt_open` (magic 0xd00dfeed, version >= 17, bounds),
  `fdt_find_compatible`, `fdt_prop`, `fdt_reg` (parent cell counts), every walk
  bounded, misaligned tokens refused.
- `struct arm64_platform { uint64_t ram_base, ram_size, soc_base, soc_size, gicd,
  gicd_size, gicr, gicr_size, uart, uart_size; uint32_t mpidr, cntfrq, uart_intid,
  pmu_intid; char psci_method[4]; uint8_t fdt_seed[64]; uint32_t fdt_seed_len; }`;
  `arm64_platform_from_fdt()` then `adt_arm64_build(struct device_tree *, const struct
  arm64_platform *, const uint8_t seed[64], bool debug_enabled)`.
- `int arm64_place(const struct kernel_image *, const struct firmware_memory_map *,
  uint64_t ram_base, uint64_t ram_size, struct arm64_place *out)`: anchor (kernel or
  collection header), `P`, `physBase`, `virtBase`, or a refusal code.
- `struct kernel_image` gains `uint32_t nsegs; struct seg segs[]` covering all
  fileset members.
- CPU nub interrupt specifier: one u32 cell = 1024 + 32 * `cpu-id` + GIC INTID (0-15 SGI, 16-31 PPI; ADR-574).
- `GICv3` IPI encoding: SGI 0 = immediate IPI, SGI 1 = deferred IPI.

## 6. Test plan

Each step ends with a serial line or command result a script matches; each negative
test proves a check refuses. "gdb-bt" = the harness's timeout handler: after N seconds
without the milestone it attaches gdb to `-s` and records `bt` of all vCPUs.

| Step | Milestone | Negative test |
|---|---|---|
| S0 | test kernel prints `TESTKERNEL a64-features midr=.. mmfr0=.. tgran16=1 pfr0=.. pfr1=.. isar1=.. bti=1 pan=.. ssbs=.. tlbirange=.. sme=.. pauth=.. cntfrq=..`; script compares each feature `VIRTBOARD.h` claims and prints `a64-features ok` | `cortex-a57`: `tgran16=0` and `VIRTBOARD.h` mismatch refused |
| S1 | `Kernel/make.sh arm64` builds RELEASE **and** DEVELOPMENT: `N units, 0 failed` each, the 17 `nos_` units and `platform_tests.o` present; `check-bti.sh` passes on every `.o` | set `nos_arm_rorgn` -> failure naming `amcc_rorgn_common.c`; KernelSupport `tunables.s` with `-DARM64_BOARD_CONFIG_VMAPPLE` -> its `#error`; one object without BTI flag -> `check-bti` fails |
| S2 | E1: doconf output for VMAPPLE identical before/after 0003; virtboard output contains `nos_arm_asm`, lacks `config_cpu_counters`, `config_pv_ticket` | |
| S3 | host test `Tests/boot/fdt-adt.sh` on the dumped DTBs prints the ADT and checks every 2.6 property, the 3-cell cpu0 `interrupts`, gic `interrupt-controller`/`#interrupt-cells`/`AAPL,phandle` | truncated DTB, bad magic, no `/memory`, no GIC, no PL011, no PMU: named errors |
| S4 | arm64 test kernel prints `TESTKERNEL adt soc-base=0x8000000 gic=.. uart=.. cntfrq=.. seed=64` and `placement anchor=kernel slide=0` | image whose `P` leaves RAM: `LOADER ERR placement` |
| S5 | VIRTBOARD links (both configs); undefined: none; `nm` shows `sart_bootstrap`; `__thread_starts` presence recorded; `check-bti` on the kernel | link without `KDKROOT` fails on force-load; changed `sart.c` rebuilds the archive (stamp) |
| S6 | DEVELOPMENT kernel (plain image), boot-args `serial=3 debug=0x14e -v`: `Darwin Kernel Version 25... DEVELOPMENT_ARM64_VIRTBOARD` | ADT without `/defaults`: gdb `panic` breakpoint shows the `'defaults'` message; without `debug-enabled`, `debug=0x14e` has no effect (no `kprintf` lines) |
| S7 | `Unable to find driver for this platform` (no kexts) | RELEASE kernel later fails `load_init_program` with the static T0 (D-6 reason) |
| S8a | loader maps a boot collection: `placement anchor=collection slide=0`, `OSKext` lines for the 3 kexts with `-v` | collection header not at `L`: `assert(kc_mh->filetype == MH_FILESET)` or `bne .` seen in gdb-bt |
| S8b | `VirtualBoardPlatform` + `GICv3`: kext log `GICv3: child of passthru`, then gdb or kprintf shows `ml_set_max_cpus(1)` | collection without `GICv3`: no serial after `PE_lockdown_iokit`; gdb-bt shows `kperf_init_early -> ml_wait_max_cpus` |
| S8c | + `VirtualBoardPMGR`: master `processor_boot` completes; `GICv3: sgi0 cpu0` once | cpu0 nub with 2 specifiers: panic `Platform does not support ACC Fast IPI` |
| S9 | `BSD root: md0`, `load_init_program: attempting to load /sbin/launchd` | `rd=` absent: root wait |
| S10 | `t0: begin`, `t0: exit 42`, `initproc failed to start -- ... exit status 42` | T0 built arm64e: exec refused |

CI: S1-S3 in the build job; S0, S4 in the boot-smoke job; S6-S10 as
`Tests/boot/arm64/test.toml` (`kind = "qemu"`, TCG) once green.

## 7. Implementation plan, ordered

Sizes: **h** hours, **d** days, **U** unknown until tried.

1. **S0 CPU probe** (h). `Boot/testkernel` arm64 prints the ID fields. Fixes `VIRTBOARD.h`
   and `-march`.
2. **S1 config + KernelSupport + compile floor** (2-3 d). Patches 0001-0006,
   `tunables.s`, `sart.h`, `sart.c`, `flags.mk`, `build.sh` with stamp, `Kernel/make.sh`
   arm64 line with both configs, `check-bti.sh`. Gate: both configs 0 failed, BTI check
   clean.
3. **S2 doconf diff** (h). E1. If the VMAPPLE output changes, fall back to the copied
   `MASTER.arm64.virtboard.MacOSX` (D-1 alternative) and record why.
4. **S3 FDT reader and ADT builder** (2-3 d), host-tested, no QEMU.
5. **S4 loader integration and placement, plain kernel** (1-2 d); `run-arm64.sh`
   changes.
6. **S5 link** (U; depends on the link lane). Undefined list; each symbol a contract.
   Re-decide the archive (4.2) here.
7. **S6 first boot to serial, DEVELOPMENT** (U, days). gdbstub and `-d int`. Suspects:
   BTI exception (EC 0x0d) in xnu or a linked library, placement (R5), `TPIDR_EL0`
   cpu-id assert, ADT shape, exceptions into `b .` vectors.
8. **S7 platform stop without kexts** (h).
9. **S8a fileset loading** (1-2 d loader; needs one collection from the collection lane,
   even a kernel-only fileset).
10. **S8b `VirtualBoardPlatform` + `GICv3`** (U, days to weeks, with the kext lane).
11. **S8c `VirtualBoardPMGR`** (d).
12. **S9 ramdisk** (1 d; shared with x86 X10).
13. **S10 T0** (h).

First three for an implementer: S0, S1, S2.

## 8. ADR drafts

**D-1 VIRTBOARD is a machine configuration in xnu's own system.** VIRTBOARD = `VIRTBOARD.h` +
`board_config.h` block + `MACHINE_FLAGS_ARM64_VIRTBOARD` + `SOC_CONFIG_virtboard` branches in
`MASTER.arm64.MacOSX` (doconf already passes `-DSOC_CONFIG_<soc>`, `doconf:212`, and the
file already branches on SoC). Rejected: a 132-line `MASTER.arm64.virtboard.MacOSX` copy
(drifts at every xnu bump; kept only as fallback if E1 fails); a forge-side flag table
(S07 patch 4); reusing the VMAPPLE name; naming the SoC `vm*` to get
`SOC_IS_VIRTUALIZED` (would turn on `config_pv_ticket`, Apple's paravirtual locks).

**D-2 Plain arm64 kernel.** `ARCH_STRING_FOR_CURRENT_MACHINE_CONFIG=arm64` from
`Kernel/make.sh`. Rejected: arm64e with standard PAuth keys (no public non-paravirtual
key path, `pac_asm.h:99-140`; would be our own PAC key architecture; forces arm64e kexts).

**D-3 KDK replaced by a GRAPHYX KernelSupport directory passed as KDKROOT.** Source in
`Manifests/xnu/KernelSupport/VIRTBOARD/`, staged where `MakeInc.def:1153-1156,1232-1235`
look. Rejected: `Kernel/port/arm64-virt/` (ADR-30 removed it); a `comp Kernel/libVIRTBOARD`:
unlike `Kernel/libcc_kext` and `Kernel/libfirehose_kernel`, which are general kernel
link inputs used by every architecture and by kexts, this library and its headers exist
only to fill xnu's KDK interface for one board and are consumed only through `KDKROOT`
by the xnu component, which ADR-71 places under `Manifests/xnu/`; patching out the
force-load (hides an interface we can fill); adding our C into xnu via patchseries (would be
APSL under ADR-37).

**D-4 No `rorgn_*` implementation.** Supersedes ADR-11's sentence. No
`KERNEL_INTEGRITY_*`, every caller compiles out (2.4); `files.arm64:38-41` gain
`nos_arm_rorgn`. Rejected: dead functions (stubs); emulating PV-CTRR (needs a
hypervisor).

**D-5 EL1, PSCI over HVC, Apple hypercalls only under VMAPPLE.** Rejected:
`virtualization=on` with an EL2 resident answering Apple hypercalls; SMC conduit
(conflicts with the hard-coded `hvc` sleep path `machine_routines_asm.s:1552-1574`).

**D-6 DEVELOPMENT for the arm64 T0 gate, compiled from the first step.** RELEASE refuses
static arm64 (`mach_loader.c:1326-1344`). Both configs are in the compile floor (S1)
because DEVELOPMENT adds units (`files.arm64:111-112`) and asserts that RELEASE never
compiled. Rejected: patching RELEASE; signed T0 (refusal precedes signatures); dynamic T0
(needs dyld). Re-decide when dyld exists.

**D-7 BTI is part of the arm64 kernel ABI.** Every object that can be the target of an
indirect branch in kernel space (xnu, kexts, `libcc_kext`, `libfirehose_kernel`,
KernelSupport) is compiled with `-mbranch-protection=bti` and checked by
`check-bti.sh`. Reason: kernel and boot-KC kext text are guarded
(`arm_vm_init.c:1079-1086,1408`), and stage-1 clang `-mkernel` emits no pads. Rejected:
`BTI_BUILD=0`/dropping `BTI_ENFORCED` (removes a hardening and needs a header patch);
flag only on xnu (kexts fault); a clang patch making `-mkernel` imply BTI (toolchain
divergence; may be reconsidered if upstream LLVM does it); mapping kext text unguarded
via the auxiliary KC (changes the collection model).

**D-8 Zero-slide placement anchored on the image start.** Anchor = kernel header (plain
image) or collection header (fileset), at VA `L`, 32 MiB congruent PA. Rejected for now:
KASLR, until S5 shows how the arm64 kernel records rebases.

**D-9 Three drivers, all on the T0 path.** `VirtualBoardPlatform`, `GICv3`, `VirtualBoardPMGR`
(2.9). Rejected: S07's `VirtualBoardCPU` (`IOCPU` is not the arm64 model with
`USE_APPLEARMSMP`); defining `HAS_IPI` (would route IPIs to Apple's ACC fast-IPI
registers, which QEMU lacks); a shared platform expert with x86_64.

**D-10 Deferred IPIs are sent as immediate SGIs.** `sendIPI(cpu, true)` sends SGI 1 at
once; `cancelDeferredIPI` does nothing. A deferred IPI is a latency hint that lets the
target be woken later or not at all if cancelled; delivering it early is within the
contract because the receiver handles any IPI by checking its `cpu_signal` bits
(`cpu_common.c:505-518,580-590`; INFERENCE on the "early is allowed" reading, checked by
S8c and the SMP tests later). Rejected: emulating the delay with a per-CPU timer (a
second timer source beside PPI 27, complexity with no observable benefit under TCG and
`-smp 1`); reusing SGI 0 for both (the handler registration of specifier 2 expects a
distinct source, `AppleARMSMP.cpp:126-131`). Revisit with SMP performance work.

**D-11 `/chosen debug-enabled` only on DEVELOPMENT boot images.** Without it `debug=`
is ignored (`pe_init.c:55,482-497,625-637`). It is a security knob (enables the
debugger), so the loader sets it only when the image manifest says DEVELOPMENT and the
boot-args request `debug=`. Rejected: always set (opens the debugger on release images);
never set (no kprintf/kdp for bring-up); patching `debug_enabled`'s default (edits a
security default in xnu).

**D-12 arm64 kexts arrive in an `MH_FILESET` boot collection mapped whole by the
loader.** Only form 1 or a prelinked static kernelcache work on arm64
(`arm_init.c:236-290`). Rejected: a static prelinked kernelcache with
`__thread_starts` (a second collection format beside the fileset x86_64 uses); loading
kexts from disk later (they are needed before `bsd_init`, 2.9).

**D-13 VIRTBOARD is a TCG-only board.** `APPLE_ARM64_ARCH_FAMILY` makes cache cleans
`dsb`-only (`caches_asm.s:217-272`), correct only on fully coherent emulation. Rejected:
supporting KVM/HVF now (needs a non-Apple cache-maintenance path, i.e. a board header
without `APPLE_ARM64_ARCH_FAMILY` and the work that implies). `run-arm64.sh` refuses
hardware acceleration for VIRTBOARD.

## 9. Risks and unknowns, each with its experiment

- **R1 The archive covers more than the `nos_` files.** S5 undefined list.
- **R2 BTI faults in some object.** `check-bti.sh` on every object (S1, S5, each kext);
  S6/S8 would show `ESR_EL1` EC 0x0d in gdb-bt.
- **R3 Unresolved `SOC_CONFIG_virtboard` blocks change other boards' configuration.** E1:
  run doconf for VMAPPLE (and one Apple SoC) before and after 0003, diff the generated
  files; fallback is the copied MASTER.
- **R4 Rebase information for a static plain-arm64 kernel.** S5 `llvm-objdump --macho
  --rebase`/section list. Zero slide makes boot independent of it.
- **R5 Placement alignment beyond the 32 MiB rule.** S6 with gdb at `arm_vm_init`;
  vary `P` by 16 KiB and 2 MiB and record which boot.
- **R6 IOKit specifier encoding.** S8b: dump the cpu0 nub's `IOInterruptSpecifiers`
  bytes (kext log) and compare with the ADT cells.
- **R7 GIC group 0 delivered as FIQ under `secure=off`.** S6: gdb breakpoint on
  `rtclock_intr`.
- **R8 Firmware memory in the placement window.** S4 prints the EFI map and `P`.
- **R9 The collection lane's arm64 fileset shape** (header at `L`, kernel `__TEXT`
  first). S8a with a kernel-only fileset first; `start.s:568 bne .` is the symptom.
- **R10 Deferred-IPI semantics (D-10).** S8c counts SGI 1 deliveries; later SMP test with
  `-smp 2`.
- **R11 DEVELOPMENT-only units under VIRTBOARD** (`platform_tests*`, asserts). S1.
- **R12 Properties read without a check** (`/arm-io device_type`). S3 asserts presence.
- **R13 `VirtualBoardPMGR` beyond the self-IPI at `-smp 1`.** S8c: gdb-bt if boot stops
  after `processor_boot`.

## 10. Limits of this document

No xnu build, link or boot was run; S1 numbers are predictions. `-cpu max` features are
not yet measured (S0). The kexts' internals belong to the kext design; this document
fixes only what xnu requires of them.

## Changes after review

Accepted (verified in source):
- D1: GIC driver is mandatory before `bsd_init`; new section 2.9, steps S8b with
  negative test and gdb-bt; old 4.6 "unknown", R10 and A8 order removed.
- D2: 3-specifier CPU nub, gic `interrupt-controller`/`#interrupt-cells`/`AAPL,phandle`,
  `sendIPI`/`cancelDeferredIPI`, `/cpus` nubs; new D-10 (deferred IPI); S8c.
- D3: arm64 kext delivery is fileset-only here (D-12); loader maps every member;
  placement anchored on the collection header (D-8); new step S8a before the drivers.
- D4: BTI made an ABI rule for kexts, `libcc_kext`, `libfirehose_kernel`, KernelSupport,
  with `check-bti.sh` (D-7).
- D5: R3 and the SCTLR readback deleted; 2.5 explains why the check is a no-op; S0
  retargeted to feature-versus-ID-register checks.
- D6: A1+A2 merged into S1; DEVELOPMENT in the compile floor and booted from S6.
- D7: `build.sh` uses an explicit `flags.mk` per config after `exporthdrs`, checked
  against the real compile log after the compile phase; own stamp; the false
  `patch.rs` claim removed.
- D8: `/chosen debug-enabled` added with D-11 and a negative test.
- D9: 2.5 table completed from a full grep.
- D10: `XNU_MONITOR`, `pmap_data.c:4181`, doconf awk corrected.
- D11: empty `uat.h` replaced by patchseries 0006; MASTER copy replaced by
  `SOC_CONFIG_virtboard` branches (gated by E1, copy kept as fallback); archive re-decision
  after S5 recorded; D-3 now argues against the `Kernel/libcc_kext` precedent.
- D12: TCG-only recorded as D-13; `-cpu max` SME/PAuth recorded in S0.

Refuted or qualified:
- D11 (one-function archive): kept even if it holds one symbol, because the force-load
  line requires a per-config file and the only alternative is patching the link line;
  re-decided after S5 rather than dropped.
- D11 (MASTER `#elif`): accepted, but the reviewer's claim that it "gives the same
  result" is unproven for other boards: unifdef leaves an unknown `SOC_CONFIG_virtboard`
  unresolved (experiment `scratchpad/uf`), so E1 must show that VMAPPLE's generated
  configuration is unchanged.
- D1 detail: `IOCPU.cpp:632` also calls `ml_set_max_cpus`, but only from
  `IOCPUInterruptController`, which no VIRTBOARD driver uses; the conclusion stands.
