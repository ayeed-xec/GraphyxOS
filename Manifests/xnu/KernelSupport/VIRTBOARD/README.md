<!-- SPDX-License-Identifier: BSD-2-Clause -->
<!-- Copyright (c) 2026 The GRAPHYX Authors -->

# KernelSupport/VIRTBOARD: the board support xnu's link expects from a KDK

xnu's makefiles take two things for an arm64 board from Apple's Kernel Debug
Kit, under `KDKROOT` (`Kernel/xnu/makedefs/MakeInc.def`): headers on every
unit's include path (`$(KDKROOT)/System/Library/KernelSupport`) and a board
archive the kernel link force-loads,
`$(KDKROOT)/System/Library/KernelSupport/lib<MACHINE>.os.<CONFIG>.a`. Apple's
archive is closed and is never used here. This directory is GRAPHYX's
replacement for the VIRTBOARD board (ADR-11), staged by `build.sh` into each
`Kernel/make.sh arm64` run (`<run>/arm64-graphyx/kdk`).

Every file is written from xnu's public call sites only; nothing comes from a
Kernel Debug Kit, from Apple's board archives or from any closed source.

| File | Contract (call site) | VIRTBOARD behaviour |
|---|---|---|
| `include/arm64/tunables/tunables.s` | `APPLY_TUNABLES midr, tmp1, tmp2`, `osfmk/arm64/start.s` (`x12` = `MIDR_EL1`) | empty: a generic ARMv8 CPU under QEMU has no implementation tunables; any other board stops on `#error` |
| `include/arm64/ppl/sart.h` | `sart_bootstrap()`, `osfmk/arm/pmap/pmap.c` (`pmap_bootstrap`) | declaration |
| `src/machine.c` | `pmap_pending_preemption()` (`osfmk/arm/pmap/pmap.h`, SCHED_HYGIENE_DEBUG kernels), `ml_device_is_prod_fused()`, `ml_enable_monitor()` (`osfmk/arm/machine_routines.h`), `pmap_cs_configuration()`, `pmap_has_iofilter_protected_write()` (`osfmk/vm/pmap.h`, exported by `config/Private.exports`) | an urgent AST is pending on this CPU (the inline's test); production-fused; nothing to start (no monitor); 0 and false, as the monitor-less x86_64 pmap answers |
| `src/caches.s` | `CleanPoC_DcacheRegion_Force_nopreempt[_nohid]` (`osfmk/arm/pmap/pmap.h`, `osfmk/arm64/caches_asm.s`) | `DC CVAC` over every line of the range at `CTR_EL0.DminLine`, between two `DSB SY` |
| `src/sart.c` | `sart_bootstrap()` | QEMU virt has no SART; a device tree with a `device_type "sart"` node panics instead of leaving a DMA filter unprogrammed |

What the closed archive holds for Apple boards beyond this is either compiled
from xnu's published sources for VIRTBOARD (the classic pmap and the arm64
assembly, selected by `nos_arm_pmap`/`nos_arm_asm` in the `arm64-virtboard`
patch series) or Apple SoC hardware VIRTBOARD does not have (DART, SART, UAT
and NVMe IOMMU descriptors, `IOUnifiedAddressTranslator`, the `amcc_rorgn`
kernel integrity regions), whose KPIs the series leaves unexported on VIRTBOARD.

The archive is compiled plain arm64 with `-mkernel` and BTI landing pads
(`-mbranch-protection=bti`): VIRTBOARD maps kernel text guarded, and `-mkernel`
alone emits no `bti`. It is built against the headers xnu's `exporthdrs` pass
wrote, as a `XNU_KERNEL_PRIVATE` unit without `MACH_KERNEL_PRIVATE` (the
configuration headers that view needs do not exist until the main pass).

Licence: BSD-2-Clause, compiled against xnu's APSL headers, as
`Kernel/libcc_kext` is.
