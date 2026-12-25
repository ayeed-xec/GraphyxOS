<!-- SPDX-License-Identifier: BSD-2-Clause -->
<!-- Copyright (c) 2026 The GRAPHYX Authors -->

<!-- SPDX-License-Identifier: BSD-2-Clause -->
# Critique: design-arm64-board.md (VIRTBOARD board for QEMU `virt`)

Status: adversarial review, 2026-12-17. Design only: nothing in the repository was edited,
xnu was not built. Line numbers are into `Kernel/xnu` (xnu-12377.121.6) unless a path says
otherwise. VERIFIED = read in source or reproduced; INFERENCE = reasoned. The one
experiment run is under `/tmp/claude-0/s/158806692692/scratchpad/crit/` (BTI landing pads,
stage-1 clang 21.1.6).

Verdict in one paragraph: the board half (machine config in xnu's own system, plain
`arm64`, no `rorgn_*`, EL1 with PSCI over HVC, Apple hypercalls only under `VMAPPLE`, ADT
from the QEMU FDT, DEVELOPMENT kernel for the static T0) is sound and most of its source
references hold. The design is too small on the path from IOKit to `bsd_init`: it treats
the GIC driver, the CPU driver and kext delivery as "unknown until tried", but the source
says the GIC child controller is mandatory before `bsd_init`, IPIs have a fixed 3-specifier
contract, kexts on arm64 can only arrive inside a fileset or a prelinked kernelcache (which
changes the loader's placement rule), and every kext must carry BTI landing pads. One risk
(R3) is a misreading of `start.s`.

## 1. Defects, most severe first

### D1 (high). The GIC kext is on the T0 critical path; `bsd_init` blocks without it

- `osfmk/kern/startup.c:904-922`: after `PE_lockdown_iokit()` the bootstrap thread calls
  `kperf_init_early()` and then `bsd_init()`. `osfmk/kperf/kperf.c:83`
  (`kperf_init_early`) and `bsd/kern/mcache.c:191` (`mcache_init`, called from
  `bsd/kern/bsd_init.c:714`) and `bsd/kern/uipc_mbuf_mcache.c:1128` all call
  `ml_wait_max_cpus()`, which sleeps until `max_cpus_initialized == MAX_CPUS_SET`
  (`osfmk/arm/machine_routines_common.c:1383-1393`). VERIFIED.
- On arm64 the only caller of `ml_set_max_cpus` with `USE_APPLEARMSMP` is
  `cpu_boot_thread` (`iokit/Kernel/arm/AppleARMSMP.cpp:167`), which first waits for an
  `IOPlatformExpert` (`:155-157`) and then for a child interrupt controller to register
  with `PassthruInterruptController` (`:159-163`; `waitForChildController` blocks on a
  semaphore, `iokit/Kernel/PassthruInterruptController.cpp:100-107`). VERIFIED.
- So with only `VirtualBoardPlatform`, the kernel hangs silently in `kperf_init_early`, with no
  panic and no serial line. `VirtualBoardPMGR` is not needed for this wait (the `IOPMGR` wait
  comes after `ml_set_max_cpus`, `:169-172`). VERIFIED.
- The design says the opposite: "Whether all three are needed before T0 with `-smp 1` is
  unknown" (4.6), R10, and A8 "`VirtualBoardPlatform` first, observe". **Change:** state the
  contract as VERIFIED. Put `GICv3`, registered as the Passthru child, on the T0
  critical path. Change A8's milestone to "`cpu_boot_thread` passes `ml_set_max_cpus`"
  (a kprintf in the kext, or gdb on `ml_set_max_cpus`). Add the expected negative: without
  `GICv3`, no serial output after `PE_lockdown_iokit`, and gdb shows
  `kperf_init_early -> ml_wait_max_cpus`. The harness needs a timeout plus a gdb
  backtrace for that.

### D2 (high). IPI and CPU-nub contract missing; a wrong ADT panics as soon as a PMGR exists

- `VMAPPLE.h` (and so `VIRTBOARD.h`) does not define `HAS_IPI`. Without it,
  `ml_cpu_signal`, `ml_cpu_signal_deferred` and `ml_cpu_signal_retract` are `__dead2`
  panics ("Platform does not support ACC Fast IPI",
  `osfmk/arm64/machine_routines.c:253-330`). `PE_cpu_signal` uses the interrupt
  controller only when `aic_ipis` is true (`AppleARMSMP.cpp:328-335`). `aic_ipis` is
  false by default (`:63`). It is set only when the CPU's `IOPlatformDevice` nub has
  **exactly 3** `IOInterruptSpecifiers`. Specifiers 0 and 2 are registered as IPI
  sources, and 1 is the PMI if there is a handler (`:115-150`). VERIFIED.
- `processor_boot(master)` -> `cpu_start` -> `cpu_machine_init` -> `PE_cpu_machine_init`
  sends the boot CPU its first IPI (`AppleARMSMP.cpp:300`,
  `osfmk/arm/cpu_common.c:758`, `osfmk/kern/processor.c:1332-1343`). So the first boot
  with an `IOPMGR` present panics unless the CPU nub already has 3 specifiers and the GIC
  driver implements `IOInterruptController::sendIPI(cpu_id, deferred)` and
  `cancelDeferredIPI` (`iokit/IOKit/IOInterruptController.h:107-108`; exported,
  `config/IOKit.exports:1141,1147`). VERIFIED.
- `register_aic_handlers` waits for an `IOPlatformDevice` with `device_type` `cpu` and a
  matching `reg` (`AppleARMSMP.cpp:89-121`). So `VirtualBoardPlatform` must publish `/cpus`
  children as nubs, not only `/arm-io` children (design 4.6). IOKit turns
  `interrupts`/`interrupt-parent` into specifiers only when the parent has
  `interrupt-controller`, `#interrupt-cells` and `AAPL,phandle`
  (`iokit/Kernel/IODeviceTreeSupport.cpp:159-180,573,659-664,810`). VERIFIED.
- **Change:** add to the ADT table: `/cpus/cpu0 interrupts` = three GIC SGI/PPI
  specifiers (IPI, PMI, deferred IPI), and on `/arm-io/gic` the properties
  `interrupt-controller`, `#interrupt-cells` and `AAPL,phandle`. Add `sendIPI` and
  `cancelDeferredIPI` to the `GICv3` contract. ICC_SGI1R_EL1 has no deferred SGI, so
  emulating the deferred IPI with a timer needs a short ADR, not a silent immediate SGI.
  Make `/cpus` nub publication part of `VirtualBoardPlatform`.

### D3 (high). No arm64 kext delivery path; the placement rule is wrong for a fileset

- arm64 xnu receives kexts only in two ways. The first is an `MH_FILESET` primary
  collection that contains the kernel; the code then requires the collection header at
  `VM_KERNEL_LINK_ADDRESS + slide` (`osfmk/arm/arm_init.c:236-275`) and `start.s`
  computes the mapping base from the first segment when `MH_DYLIB_IN_CACHE` is set
  (`osfmk/arm64/start.s:556-575`, `bne .` on a malformed header). The second is a static
  prelinked kernelcache with `__thread_starts` (`arm_init.c:276-290`). Nothing loads a
  separate boot collection on arm64. VERIFIED. The loader maps only the
  `com.apple.kernel` member of a fileset (`boot-path.md` G6, `Boot/loader/macho.c:242-318`).
- The design's placement (4.3, D-8) aligns the **kernel's** mach header with
  `L = 0xfffffe0007004000`. With a fileset, the **collection** header sits at L and the
  kernel header is elsewhere, so the congruence rule, `virtBase` and `topOfKernelData`
  must be computed from the collection. The bootstrap mapping needs VA and PA congruent
  modulo the 32 MiB L2 block (`start.s:427-459` block entries; `:599-603` maps from the
  header). The 32 MiB rule is right, but anchor it to the image start.
- 4.4 says "the kexts go into the boot collection built by the collection lane", and A8
  assumes they arrive. **Change:** add a loader step, "A4b: map every fileset member,
  place the collection header at L, slide 0", with its own milestone (a test kext's start
  line, or `OSKext` lines with `-v`). Make D-8 cover the collection, and order it before
  A8. Otherwise A8 cannot be verified.

### D4 (high). BTI covers xnu only; kexts and linked libraries would fault

- Boot-collection kext text is mapped guarded: `__PLK_TEXT_EXEC` gets
  `ARM64_PAGE_GUARDED` (`osfmk/arm64/arm_vm_init.c:1408`). `ml_static_protect` rewrites
  only AP and NX and keeps the GP bit (`osfmk/arm64/machine_routines.c:1953-2030`). Only
  the auxiliary KC is unguarded (`arm_vm_init.c:1249-1256`). VERIFIED.
- Reproduced: stage-1 clang with `-mkernel -O2` emits no `bti`/`hint #34` for `arm64` or
  `arm64e`, and adding `-mbranch-protection=bti` does (`scratchpad/crit/b.c`). VERIFIED.
- So every kext C++ method reached through a vtable, every kmod start routine, and any
  address-taken function in `libfirehose_kernel`, `libcc_kext` or the KernelSupport
  archive takes a Branch Target exception on `-cpu max`. D-7 puts the flag only in
  `MACHINE_FLAGS_ARM64_VIRTBOARD`. **Change:** make BTI a property of the arm64 kernel ABI.
  Kext builds (`Kernel/Extensions/*`), `libcc_kext`, `libfirehose_kernel` and
  `build.sh` must pass `-mbranch-protection=bti`, with an object check (`hint #34` at
  every exported or vtable symbol) in A2 and in each kext's test.

### D5 (medium-high). R3 misreads `start.s:755-759`; there is no SCTLR readback

- `start.s:750-759`: `MOV64 x0, SCTLR_EL1_DEFAULT; MSR_SCTLR_EL1_X0; isb;` then, under
  `#if !VMAPPLE`, `MOV64 x1, SCTLR_EL1_DEFAULT; cmp x0, x1; bne .`. `MSR_SCTLR_EL1_X0`
  is a plain `msr SCTLR_EL1, x0` without KTRR (`start.s:76-89`), so x0 still holds the
  constant and the compare is always equal. No code reads SCTLR_EL1 back against the
  default (the only `rsr64("SCTLR_EL1")` is `osfmk/arm/commpage/commpage.c:465`).
  VERIFIED.
- The hang R3 predicts cannot happen. A feature macro that `-cpu max` lacks makes its
  SCTLR bit silently RES0 or ignored. It does not hang. Under `APPLEVIRTUALPLATFORM`,
  EPAN is already optional (`osfmk/arm64/proc_reg.h:707-709`). **Change:** drop R3, the
  A0 `sctlr-readback` field and "SCTLR readback hang" as the first A6 suspect. A0 should
  check each feature `VIRTBOARD.h` claims against the ID registers (TGran16, PAN/PAN3,
  BTI, SSBS, TLBI range) and refuse a mismatch. The real silent early failures are
  exceptions into the `b .` vectors (`start.s:113-123,246-279`) and the fileset `bne .`
  (`:568`).

### D6 (medium). Plan steps that cannot pass in the stated order

- A1's gate ("17 `nos_` units present, 0 failed") cannot pass before A2. `pmap.c:87`
  needs `arm64/ppl/sart.h` and `start.s:36` needs `tunables.s`, and both come from A2's
  KernelSupport staging, so A1 is not verifiable on its own. Merge A1 and A2, or gate A1
  on "the 4 known failures and nothing else".
- A6's milestone already expects `DEVELOPMENT_ARM64_VIRTBOARD` and `debug=` boot-args, but
  the switch to DEVELOPMENT is A7, after A6. DEVELOPMENT also compiles units RELEASE
  never compiled: `config_xnupost` brings `osfmk/arm64/platform_tests.c` and
  `platform_tests_asm.s` (`osfmk/conf/files.arm64:111-112`), and `mach_assert` turns on
  asserts. No arm64 DEVELOPMENT compile has been run, so "A7 (h)" is unsupported.
  **Change:** build RELEASE and DEVELOPMENT in A1, and boot DEVELOPMENT from A6 on.
- A8 depends on D1, D2 and D3, which have no steps of their own.

### D7 (medium). `build.sh` flag capture is circular, and the stamp claim is wrong

- 4.2: `build.sh` compiles `src/*.c` with flags "captured once from `VERBOSE=YES` output
  of the same run". 4.4 runs `build.sh` *before* the main make, when no osfmk unit has
  been compiled yet. The archive is also per `CURRENT_KERNEL_CONFIG`
  (`makedefs/MakeInc.def:1155`), and DEVELOPMENT and RELEASE define different macros.
  **Change:** give the flags a defined source (for example a `make -n` dry run of one
  osfmk object per config, kept as an input file), or build the archive after the
  compile phase and before the link.
- 4.4: "the patch directory and KernelSupport sources are hashed into the xnu copy stamp
  (`patch.rs:53-63`)". The stamp keys only the tree id and the series patches
  (`Tools/forge/src/patch.rs:53-63`). KernelSupport is not hashed. VERIFIED. **Change:**
  `build.sh` must rebuild the staged KDK whenever its inputs change (its own stamp).

### D8 (medium). Missing ADT property: `/chosen debug-enabled`

- `debug_enabled` defaults to FALSE (`pexpert/arm/pe_init.c:55`) and is set only from
  `/chosen debug-enabled` (`:482-497`). `PE_i_can_has_debugger` returns debug flags only
  when it is set (`:625-637`), and `osfmk/kern/debug.c:474` gates on it. A6 relies on
  `debug=0x14e`. **Change:** add the property for DEVELOPMENT boot images, decide it
  explicitly in an ADR (it is a security knob), and test it: without it, `debug=` has no
  effect.

### D9 (medium). Section 2.5 "Every site was read" is not true

Sites missing from the table (all `#if APPLEVIRTUALPLATFORM`, VERIFIED by grep):
`osfmk/arm/arm_init.c:191,367` (`reset_vector_vaddr`, the PA `VirtualBoardPMGR` receives
through `AppleARMSMP.cpp:277-280`), `osfmk/arm64/proc_reg.h:707-709` (EPAN optional,
relevant to D5), `bsd/kern/mach_loader.c:119` (`ALLOW_FORCING_ARM64_32`) with
`osfmk/kern/host.c:401`, `osfmk/arm/cpu_common.c:695` (no power-down poll),
`osfmk/arm/rtclock.c:91`, `osfmk/kern/debug.c:1352`,
`osfmk/arm/memory_types.h:44` / `proc_reg.h:1802` / `loose_ends.c:380` (VM_WIMG_RT as
write-combine), `osfmk/arm64/machine_routines.c:3224,3253` and `pac_asm.h:236-241`
(MTE only), and `osfmk/arm/machine_routines_apple.c:46`. Most are benign. The
`reset_vector_vaddr` contract belongs in the `VirtualBoardPMGR` interface (entry PA =
`ml_vtophys(LowResetVectorBase)`, the vector at offset 0 branches to `reset_vector`,
`start.s:103-113`).

### D10 (low-medium). Smaller misreadings

- 2.7: "`NO_MONITOR` keeps `XNU_MONITOR` undefined". `XNU_MONITOR` is defined per board
  inside `board_config.h` blocks (`:63-65`, `:126-128`, `:146-148`). `NO_MONITOR` is
  read only at `osfmk/arm64/cpu.c:1228`. The conclusion holds because the VIRTBOARD block
  does not define it. Say that instead. VERIFIED.
- 2.2: `pmap_mark_page_for_cache_flush` is at `pmap_data.c:4181` (4180 is its return
  type), and nothing in the public tree calls it. The prototype patch is still right.
  VERIFIED.
- 2.1: doconf's `vm` test is `awk '{print substr($0,0,2)}'` (`SETUP/config/doconf:111`),
  which is implementation-defined (BWK awk and mawk give `vm`; gawk gives `v`).
  `Kernel/make.sh:36-41` pins bsdutils awk, so the build is safe. It is one more reason
  not to depend on the rule.

### D11 (low). Stubs in disguise and lighter alternatives

- `include/arm64/ppl/uat.h` with only an include guard exists so that `pmap.c:88`
  compiles. Nothing uses UAT. That is a placeholder for an Apple file, not a contract.
  Prefer a one-line patchseries that drops the include, or record the exception in D-3.
  `tunables.s` with an empty macro is defensible (a generic ARMv8 board has no
  implementation tunables) only if its README says why.
- If A5 shows the archive covers only the `nos_` sources, `libVIRTBOARD.os.<CONFIG>.a`
  holds one function (`sart_bootstrap`, which panics on hardware that cannot exist). The
  KDK-directory interface is still the cleanest way to supply `tunables.s`. Re-decide
  the archive machinery (D7) after A5 rather than building it first.
- `MASTER.arm64.virtboard.MacOSX` as a 132-line copy of `MASTER.arm64.MacOSX` drifts at
  every xnu bump. doconf already runs `unifdef -DSOC_CONFIG_${SOC_CONFIG}`
  (`SETUP/config/doconf:212`), so a few lines (`#elif SOC_CONFIG_virtboard`, with
  `ARM_EXTRAS_BASE` carrying `nos_arm_asm nos_arm_pmap`, an empty `CPU_COUNTERS_BASE`
  and an empty `PARAVIRT_BASE`) in the existing file give the same result. D-1 should
  weigh this alternative.
- The precedent for kernel link inputs of ours is `comp Kernel/libcc_kext` and
  `Kernel/libfirehose_kernel` (`Tools/ci/layout.txt:41-44`). D-3's rejection of a
  `Kernel/` home as "layout churn" should cite why the board library differs.
  `Manifests/xnu/KernelSupport/` is allowed by ADR-71, so this is a judgment call, not a
  rule violation.

### D12 (low). Assumptions the design does not state

- `APPLE_ARM64_ARCH_FAMILY` (`apple_arm64_common.h:59`) turns `CleanPoC_Dcache`,
  `CleanPoU_DcacheRegion` and the others into `dsb` only ("Fully Coherent",
  `osfmk/arm64/caches_asm.s:217-225,257-272`), and `cpu_idle` skips
  `platform_cache_idle_enter` (`cpu.c:588-590`). That is correct under TCG, but it would
  corrupt memory under KVM or HVF on real hardware. Record VIRTBOARD as a TCG-only board,
  or add a risk.
- `-cpu max` on QEMU 8.2 implements SME, PAuth and FPAC. With SME macros off and PAC
  keys disabled this is harmless, but A0 should record it.

## 2. Contracts walked that the design handles correctly (VERIFIED)

Checked against source (31 references): `MakeInc.def:32,34,59-67,95,353,368-374,379,381,446,916-917,1034-1038,1122-1124,1141,1155,1175,1232-1234`;
`board_config.h:307-319` and the `NO_CPU_OVRD` rows `:201,217,273,295`;
`VMAPPLE.h:32-62`; `apple_arm64_common.h:62-78,112`; `arm_vm_init.c:1079-1086,1826-1827,1941`;
`proc_reg.h:739-744`; `pac_asm.h:99-140` (keys only under `HAS_PARAVIRTUALIZED_PAC`);
`osfmk/conf/files.arm64:10-15,38-41,45-83`; `config/MASTER:329-332`;
`MASTER.arm64:19,24` (the correction to `boot-path.md` is right);
`SETUP/config/doconf:105-116,186-191`; `pmap.c:87-88,2337`; `start.s:36,784-787`;
`machine_routines_asm.s:1552-1574,1643-1680`; `arm64_hypercall.c:35,193-198,293-313`
(all callers of `hvg_hc_kick_cpu`/`wait_for_kick` are in `lock_ticket_pv.c`, behind
`config_pv_ticket`); `bsd/kern/hvg_sysctl.c:184` with `bsd/conf/files:506`;
`arm_init.c:280-295,399-400,556-572`; `machine_routines.c:1082-1086,1219,1347-1351`;
`pe_identify_machine.c:45,163-178`; `pe_serial.c:31-33,711-731,799-811,831-833,903-907`
(the `compatible` match is `strcmp`, so `"arm,pl011"` must be the first string; the
design's single string is fine); `pe_fiq.c:81-148`; `pexpert/gen/pe_gen.c:177-188`;
`mach_loader.c:1326-1344,1935-1937`; `kern_cs.c:94-100`; `kern_machdep.c:86-95`;
`osfmk/arm64/cpu.c:729-735`; `osfmk/arm/cpuid.c:92-96`; `AppleARMSMP.cpp:155-172,264`;
`IOPMGR.h:40-134` (and the class is exported, `config/IOKit.exports:1411-1415,1871`);
`rorgn_*` callers all guarded (also `kern/zalloc.c:6627-6662`, `platform_tests.c:1465`).
The `Boot/loader` references (`macho.c:38-59`, `kernelimg.h:19-20`,
`main.c:982-986,1049-1053`, `dtree.h:64-99`, `handoff-arm64.S` MMU-off EL1 entry),
`Boot/run-arm64.sh:86-87` and `QEMU-MINIMAL-PLATFORM.md:48` hold.

Decisions that hold up: D-2 (plain arm64; `HAS_APPLE_PAC` needs `__arm64e__`; the
grading gives `V8`=10 and `ALL`=9 with no arm64e row); D-4 (no `rorgn_*`); D-5 (patch 0004
is necessary: QEMU without EL2 answers only PSCI function ids on HVC, so the
`VMAPPLE_PAC_NOP` probe in `hvg_sysctl_init` would take an exception on every boot,
INFERENCE from QEMU behaviour); D-6 (RELEASE refuses a static arm64 `MH_EXECUTE` before
any signature check). T0 also meets the arm64 4 GB hard-pagezero rule
(`mach_loader.c:1087-1093`; `Tests/boot/t0/run.sh:120-121`), a contract the design does
not mention but T0 satisfies. The GIC `reg`, `ranges` and PL011 shapes match what pexpert
reads. The 32 MiB congruence rule matches `create_bootstrap_mapping`'s L2 block entries
(anchor it per D3).

## 3. Licence

No GPL code is proposed. QEMU device-tree dumps are data. Writing our own FDT reader is
fine (libfdt is GPL-2.0-or-later OR BSD-2-Clause and could also be vendored under its BSD
option). `VIRTBOARD.h` as an APSL-2.0 derivative of `VMAPPLE.h` is correct under ADR-37. The
clean-room risk is the KernelSupport files named after Apple's unpublished paths
(`arm64/ppl/sart.h`, `arm64/tunables/tunables.s`): their contents must come only from
the call sites in the public tree, never from a KDK. The design says so for `sart.h`, and
the README should say it for every file. AAVMF (BSD-2-Clause-Patent) is a runtime input
only.

## 4. Required changes, condensed

1. Make `GICv3` (Passthru child) mandatory before `bsd_init` and add its milestone
   (D1).
2. Specify the CPU nub contract: 3 interrupt specifiers, `sendIPI`/`cancelDeferredIPI`,
   `/cpus` nubs, and the GIC node's `interrupt-controller`, `#interrupt-cells` and
   `AAPL,phandle` (D2).
3. Add arm64 fileset loading and collection-anchored placement as a step before A8
   (D3).
4. Make BTI part of the arm64 kernel ABI: kexts, `libcc_kext`, `libfirehose_kernel` and
   KernelSupport, with object checks (D4).
5. Delete R3 and the SCTLR readback, and retarget A0 (D5).
6. Reorder: A1+A2 together; DEVELOPMENT in the compile floor and from A6 on (D6).
7. Fix the flag source and per-config archive of `build.sh`, and give it a stamp (D7).
8. Add `/chosen debug-enabled` with an ADR (D8). Complete the 2.5 table (D9). Fix the
   small misreadings (D10).
9. Weigh the lighter alternatives (empty `uat.h`, a one-function archive, the MASTER
   copy) and state the TCG-only cache assumption (D11, D12).
