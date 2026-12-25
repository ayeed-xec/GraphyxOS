<!-- SPDX-License-Identifier: BSD-2-Clause -->
<!-- Copyright (c) 2026 The GRAPHYX Authors -->

# W2d boot path: from "a linked xnu Mach-O exists" to "T0 exits 42 under QEMU"

Survey date: 2026-12-17. Repository `the repository root`, branch `wave-2d-boot`.
xnu is `Kernel/xnu` (xnu-12377.121.6). This survey was read-only: nothing in the
repository was edited, built or deleted. Two scratch T0 binaries were linked outside
the repository (section 3.4) and QEMU's version was queried; no kernel was booted.

Conventions:

- **[V]** = verified, I read the code or ran the quoted command in this task.
- **[I]** = inference from verified facts, not demonstrated by a run.
- **[U]** = not determined; needs a check before it is relied on.
- Paths without a prefix are relative to `the repository root`; `xnu/` means
  `Kernel/xnu/`.

Nothing below was verified by booting. Every "the kernel will stop at X" statement is
an inference from the code path, however direct, until a serial log shows it.

---

## 0. Short answer

A linked x86_64 xnu handed to today's loader does not reach its banner. Reading the
code, the first three stops happen before any console output, in this order:

1. `panic("Unsupported CPU")` or a divide by zero in `tsc_init` under `-cpu max`
   (`Boot/run.sh:76`) [I].
2. `panic("no random seed")` in `early_random()` because the loader's device tree has
   no `/chosen/random-seed` [V on both sides].
3. Runtime-services regions mapped over the kernel's own static map in `efi_init`
   because the loader never writes `VirtualStart` [V on both sides, effect I].

After those, a kernel with zero kexts panics in `IOPanicPlatform` ("Unable to find
driver for this platform") [V], and even without that panic the boot thread would
sleep forever in `ml_wait_max_cpus()` [V]. Root mount then needs mockfs, which is not
in any `MASTER.<arch>` configuration [V], and T0 as built today by ld64.lld is not a
static executable (it carries `LC_LOAD_DYLINKER` and `LC_MAIN`), so `exec` would
refuse it [V].

arm64: the `VMAPPLE` kernel that `Kernel/make.sh` builds cannot run on QEMU `virt`.
Its first PAC hypercall is `hvc #0; cbnz x0, .` [V] and nothing answers it. The design
already decided this (ADR-11: a new `VIRTBOARD` board), but none of it exists in the
patch series yet [V].

---

## 1. x86_64 entry contract versus `Boot/loader`

### 1.1 What xnu requires (verified)

| # | Contract item | xnu source |
|---|---|---|
| E1 | BSP enters in 32-bit protected mode, paging off, flat segments, `eax` = physical address of `boot_args` | `xnu/osfmk/x86_64/start.s:125-232` |
| E2 | Kernel is at the physical address its link address implies: `KERNEL_MIN_ADDRESS 0xffffff8000000000`, `__HIB` at `0xffffff8000100000`, text at `0xffffff8000200000`; start.s uses absolute `BootPML4`/`BootPDPT` | `xnu/makedefs/MakeInc.def:933-973`, `xnu/osfmk/x86_64/start.s:125-232` |
| E3 | `boot_args` Version 2, Revision 0 or 1 (`kBootArgsRevision1` "added KC_hdrs_addr"), 4096 bytes | `xnu/pexpert/pexpert/i386/boot.h:125-128,150-221` |
| E4 | `efiMode == 64`, otherwise `panic("Unsupported 32-bit EFI system table!")`; Version must be 2, otherwise `panic("Incompatible boot args version ...")` | `xnu/osfmk/i386/AT386/model_dep.c:417-478` |
| E5 | `kaddr`/`ksize`: `physfree = kaddr + ksize`; the static kernel map covers "everything up to physfree" | `xnu/osfmk/i386/i386_init.c:723-724,399-401` |
| E6 | `kslide`: if nonzero it must equal the slide derived from `kaddr`, otherwise `panic("Kernel base inconsistent with slide - rebased?")`; zero means "static and ignored" | `xnu/osfmk/i386/i386_vm_init.c:272-294` |
| E7 | `KC_hdrs_vaddr` (Revision >= 1): if nonzero the kernel calls `i386_slide_and_rebase_image`, which for `MH_FILESET` runs `kernel_collection_slide` over the collection's chained fixups. The comment says the booter "has already loaded the kernel and all LC_SEGMENT_64s that correspond to the kexts present in the primary KC, into slid addresses" | `xnu/osfmk/i386/i386_init.c:621-674,743-752` |
| E8 | `deviceTreeP`/`deviceTreeLength`: Apple flattened device tree (not FDT); `PE_init_platform` calls `SecureDTInit` | `xnu/pexpert/i386/pe_init.c:212-270`, format in `xnu/pexpert/gen/device_tree.c` |
| E9 | `/chosen` `random-seed`: `PE_get_random_seed` panics with "no random seed" if missing or empty, and zeroes the property in place (the tree must be writable). Called from `early_random()` inside `Idle_PTs_init()`, before any console | `xnu/pexpert/gen/pe_gen.c:142-215` (panic at 188), `xnu/osfmk/i386/i386_init.c:422,772` |
| E10 | `/efi/platform`: `FSBFrequency`, `InitialTSC`, `ARTFrequency` (8 bytes each) read by `EFI_get_frequency`; `system-id` read by IOPlatformExpert | `xnu/osfmk/i386/tsc.c:97-133`, `xnu/iokit/Kernel/IOPlatformExpert.cpp:2258-2260` |
| E11 | CPU must be GenuineIntel with a known family, otherwise `panic("Unsupported CPU")` | `xnu/osfmk/i386/cpuid.c:958-965` |
| E12 | TSC calibration has four paths: hypervisor leaf 0x40000010 (needs both TSC and bus frequency), Skylake-class CPUID 0x15 with `ARTFrequency`, default `MSR_PLATFORM_INFO` + `FSBFrequency`, Penryn `IA32_PERF_STS` + `FSBFrequency`; `panic("tsc_init: EFI not supported!")` when the bus frequency is zero | `xnu/osfmk/i386/tsc.c:139-300` (panic at 261), `xnu/osfmk/i386/cpuid.c:1465-1469` |
| E13 | EFI memory map: `MemoryMap`, `MemoryMapSize`, `MemoryMapDescriptorSize`, `MemoryMapDescriptorVersion`; `panic("Invalid memory map descriptor size")`; LoaderCode/LoaderData/BootServices*/Conventional become usable, RuntimeServices*/ACPI*/PalCode are reserved | `xnu/osfmk/i386/i386_vm_init.c:448-454,503-555` |
| E14 | `PhysicalMemorySize`: `mem_actual`; panic if larger than `K64_MAXMEM` | `xnu/osfmk/i386/i386_vm_init.c:708-721`, `xnu/osfmk/i386/i386_init.c:300-301` |
| E15 | Runtime services: for every descriptor with `EFI_MEMORY_RUNTIME`, `vm_addr = VirtualStart; if (vm_addr < VM_MIN_KERNEL_ADDRESS) vm_addr |= VM_MIN_KERNEL_ADDRESS; pmap_map_bd(...)`. `bootloader_valid_page` uses `efiRuntimeServicesPageStart/Count`. `efiSystemTable` signature and CRC are checked (kprintf only on failure) | `xnu/osfmk/i386/AT386/model_dep.c:354-490` |
| E16 | `/chosen/memory-map`: `RAMDisk` (2 x `uintptr_t`), `DeviceTree` (2 x `uint32_t`), `Driver-*`, `Kernel-__HEADER/__SYMTAB/__KLD/__KLDDATA/__LINKEDIT`, `BootCLUT` and friends (optional) | `xnu/iokit/bsddev/IOKitBSDInit.cpp:777-795`, `xnu/iokit/Kernel/IODeviceTreeSupport.cpp:189-193,318-345`, `xnu/libsa/bootstrap.cpp:367-470`, `xnu/libkern/c++/OSKext.cpp:1162-1163,1229-1243`, `xnu/pexpert/i386/pe_init.c:112-200` |
| E17 | `Video`/`VideoV1`: read in `PE_init_platform`; optional for a serial-only boot | `xnu/pexpert/i386/pe_init.c:212-270` |
| E18 | Command line: `PE_boot_args()` returns `boot_args->CommandLine` through `PE_state.bootArgs` | `xnu/pexpert/i386/pe_bootargs.c` |
| E19 | Serial: `pal_serial_init()` runs in `vstart` before `PE_init_platform`. `serial_init` probes an MMIO UART (0xFE036000 / 0xFE034000 scratch-register test) first, then legacy COM1 0x3f8, then PCIe MMIO 0xFE410000. `serial=` boot-arg with `SERIALMODE_OUTPUT` switches the console to serial | `xnu/osfmk/i386/i386_init.c:726,925-947`, `xnu/pexpert/i386/pe_serial.c:120-133,228-296` |
| E20 | LAPIC base from the APIC MSR; x2APIC is enabled automatically under a VMM; panics if the xAPIC base is 0 or the version is below 0x14 | `xnu/osfmk/i386/lapic_native.c:380,395-430` |

### 1.2 What the loader does today (verified)

- Hand-off trampoline is correct for E1: `Boot/loader/handoff.S` (86 lines) leaves long
  mode, disables paging and PAE, loads flat selectors, puts `boot_args` in `eax` and
  jumps.
- `Boot/include/boot_args.h` (129 lines) matches the xnu layout on both architectures;
  `BOOT_ARGS_REVISION 1`.
- `build_boot_args` (`Boot/loader/main.c:227-316`) sets Version 2, Revision 1,
  `efiMode` 64, `CommandLine`, `kaddr`, `ksize` (covering a 17-page arena,
  `LOADER_ARENA_PAGES`), `efiSystemTable`, `kslide = 0`, `bootMemStart/Size`,
  `pciConfigSpace*` from ACPI MCFG, and after `ExitBootServices` the memory-map fields
  and `PhysicalMemorySize` (`main.c:486-498`).
- `build_device_tree` (`main.c:189-219`) builds exactly three nodes: `/`
  (`compatible = "graphyx,vm"`), `/chosen` (`boot-args`, `firmware-vendor`),
  `/cpus/cpu@0` (`reg`, `device-type = "cpu"`).
- The emitter `Boot/loader/dtree.c` (209 lines) produces the correct Apple format.
- `macho_phys` (`Boot/loader/macho.c:38-59`) places segments at VA minus
  `0xffffff8000000000`; `alloc_copy` (`main.c:106-135`) asks firmware for exactly
  that address with `EFI_ALLOCATE_ADDRESS`.
- Fileset handling (`macho.c:242-318`) parses only the `com.apple.kernel` member and
  counts the others; there is no relocation or fixup code anywhere in the loader.
- Default command line: `bootline w1-harness debug=0x14e` (`main.c:137`).
- Kernel file names tried: `\system\kernel`, `\system\kernel.elf`, `\kernel.elf`,
  `\kernel` (`main.c:391-392`). No ramdisk file is read.

### 1.3 Gaps, point by point

| Gap | Contract | Loader location | Consequence | Kind |
|---|---|---|---|---|
| G1 | E9 | `main.c:189-219` builds no `random-seed` | `panic("no random seed")` before any console output | V both sides |
| G2 | E10/E12 | `main.c:189-219` builds no `/efi/platform`; `FSBFrequency` in boot_args is never set | Penryn path: `panic("tsc_init: EFI not supported!")`. Other paths: see G3 | V both sides |
| G3 | E11/E12 | `Boot/run.sh:76` uses `-cpu max` | `-cpu max` under TCG is not a GenuineIntel model xnu knows: "Unsupported CPU" | I |
| G4 | E15 | `Boot/loader/memmap.c` never writes `VirtualStart`; `main.c:227-316` never sets `efiRuntimeServicesPageStart/PageCount/VirtualPageStart` | `efi_init` maps each runtime region at `0 | 0xffffff8000000000 | phys`-style addresses, that is, on top of the low part of the kernel's static mapping; `bootloader_valid_page` has an empty range | V both sides; effect I |
| G5 | E16 | no `/chosen/memory-map` node at all (`main.c:189-219`) | no RAMDisk root, no `DeviceTree` entry, no `Driver-*`; `readBooterExtensions` logs "Can't read booter memory map." (non-fatal) | V |
| G6 | E7 | `KC_hdrs_vaddr` never set although Revision 1 is declared (`main.c:227-316`); `macho.c:242-318` maps only the kernel member | a real kernel collection cannot be booted: kext segments are not in memory and nothing applies fixups | V |
| G7 | E2 | `alloc_copy` (`main.c:106-135`) needs the fixed range starting at PA 0x100000 for the whole kernel (xnu is tens of MB) | OVMF may already own pages in that range; allocation would fail | I, check by dumping the EFI memory map from the loader |
| G8 | E5 | arena is 17 pages (`LOADER_ARENA_PAGES`) | too small once the tree carries a memory map, a seed and runtime remap bookkeeping; a ramdisk must also sit inside `[kaddr, kaddr+ksize)` (section 3.2) | V sizes; I need |
| G9 | E19 | default command line has no `serial=`, `-v` (`main.c:137`) | no console switch to COM1; early kprintf needs `debug=0x8` class bits | V |
| G10 | E8 | `device-type` (hyphen) in `/cpus/cpu@0` (`main.c:189-219`); xnu and IOKit use `device_type` | harmless on x86 today, wrong name for any consumer | V |
| G11 | - | `Boot/loader/dtree.c` comment cites `pexpert/wide/device_tree.c`, which does not exist (the file is `pexpert/gen/device_tree.c`) | documentation error | V |
| G12 | - | no ramdisk loading; `Boot/image.sh` writes only the kernel and an optional config | section 3.2 | V |
| G13 | E17 | Video is filled (STATUS BUG-05) | none for serial boot | V from `Docs/STATUS.md:226-266` |

Notes on individual gaps.

**G3, the CPU model.** [I] Which calibration path QEMU TCG can satisfy without a
kernel patch:

- VMM leaf 0x40000010: QEMU exposes it only with `vmware-cpuid-freq=on` and an
  invariant TSC, which is a KVM configuration. S04 of the archived design asks for
  `-cpu Skylake-Client,+invtsc,vmware-cpuid-freq=on`
  (`Docs/design/archive/SYSTEM-DESIGN.md:1151-1364`). Whether TCG populates the leaf
  is [U]; the CI runners have no KVM according to
  `Docs/spec/QEMU-MINIMAL-PLATFORM.md`.
- Skylake path: `tscFreq = refFreq * N / M` from CPUID 0x15; if TCG returns zeros the
  division faults. [I]
- Default (Nehalem and later) path: `MSR_PLATFORM_INFO` bits 15:8 give
  `tscGranularity`; TCG returns 0, later `busFCvtt2n / tscGranularity` divides by
  zero. [I]
- Penryn path: `tscGranularity = bitfield(IA32_PERF_STS, 44, 40)` and
  `busFreq = FSBFrequency`. If TCG returns a nonzero ratio in `IA32_PERF_STS` this is
  the only path that works with pristine xnu, given a loader-measured
  `FSBFrequency = TSC Hz / ratio`. The value TCG returns is [U] (I recall a fixed
  ratio from QEMU's source but did not read it here).

The design of record takes a different, cleaner route: ADR-20
(`Docs/DECISIONS.md:221-227`) and S06 (`SYSTEM-DESIGN.md:1578-1761`) plan a patchseries
series `x86-cpu-vendor` that reads `/efi/platform` `TSCFrequency` supplied by the
loader and accepts non-Intel vendors. That patch is not in
`Manifests/xnu/patches/series` today [V]. Recommendation: do the patch, because it
removes the dependency on any particular emulated MSR behaviour and is required for
AMD hosts anyway; keep an Intel CPU model in `Boot/run.sh` so the unpatched CPUID
family table still matches.

**G4, SetVirtualAddressMap.** `Docs/STATUS.md:226-266` records it as "tried and does
not work": OVMF returned `EFI_INVALID_PARAMETER` for
`size=0x17a0 descriptor=0x30 version=0x1`, AAVMF faulted, and `GetMemoryMap` after
exit gave `#UD`. [V that this is recorded.] [I] Two things in that record point at
usage rather than firmware: the UEFI prototype is
`SetVirtualAddressMap(MemoryMapSize, DescriptorSize, DescriptorVersion, VirtualMap)`
(size first, map pointer last), and it must be called after `ExitBootServices` with
the same map that `ExitBootServices` accepted, with `VirtualStart` filled for every
`EFI_MEMORY_RUNTIME` descriptor; calling `GetMemoryMap` after a successful exit is
not allowed. `Boot/loader/efi.h:134` declares `runtime_services` as `void *`, so
there is no typed prototype to check the call against. xnu does not require the call
to have happened to boot (it only maps the regions; calls go through
`xnu/osfmk/i386/pal_routines.c:171,219`, used by kexts), but it does require
`VirtualStart` to be sane, which is the part that breaks today.

**G7, kernel placement.** If the fixed range is not free there are two honest
options: (a) copy the image to its final physical address after `ExitBootServices`
from a staging allocation (the loader then owns all memory; the trampoline and the
staging copy must not overlap the destination), or (b) implement the slide: load at
`0x100000 + n * 2 MiB`, apply the `-pie` kernel's relocations in the loader and pass
a nonzero `kslide`. S04 sets `kslide = 0` as policy, so (a) fits the design. This
needs measurement first.

**E19 detail worth knowing.** `serial_init` runs at `i386_init.c:726`, before
`PE_init_platform` stores `PE_state.bootArgs` (`i386_init.c:769`), so
`PE_parse_boot_argn("mmio_uart", ...)` at `pe_serial.c:272` cannot see the command
line at that point [V order; I effect]. The MMIO probe therefore runs against
0xFE036000/0xFE034000 on q35 regardless of `mmio_uart=0`. On QEMU q35 those addresses
are unmapped memory inside the PCI hole; a scratch-register read-back should fail and
fall through to COM1. Treat as a risk to confirm on the first boot attempt.

---

## 2. After early init, with no closed-source kexts

### 2.1 What is already inside the open kernel (verified)

- Local APIC and its timer: `xnu/osfmk/i386/lapic_native.c`, `xnu/osfmk/i386/mp.c:210-247`
  (`smp_init`). No kext needed.
- rtclock/TSC timebase: `xnu/osfmk/i386/tsc.c`, `rtclock_early_init` from
  `i386_init`. No kext needed.
- COM1 polled console: `xnu/pexpert/i386/pe_serial.c`; `serial=3` handling in
  `xnu/osfmk/i386/i386_init.c:925-947`. No kext needed. (This matches the claim in
  `Docs/spec/QEMU-MINIMAL-PLATFORM.md` that T0 needs no console driver.)
- `xnu/pexpert/i386/pe_identify_machine.c` reads nothing from the tree or boot_args;
  it only sets defaults.
- A single slot for non-LAPIC interrupts: `PE_install_interrupt_handler`
  (`xnu/pexpert/i386/pe_interrupt.c:74-90`). On Apple systems AppleAPIC (closed in
  recent releases; older APSL versions exist) fills it.

### 2.2 Where a zero-kext kernel stops (verified code path, inferred outcome)

Order of events from `xnu/osfmk/kern/startup.c`: `PE_init_iokit` (801-802),
`OSKextRemoveKextBootstrap` (880-881), `machine_lockdown` (891), `PE_lockdown_iokit`
(904-905), `bsd_init()` (922).

1. `PE_init_iokit` (`xnu/pexpert/i386/pe_init.c:112-200`) calls `InitIOKit` and then
   `StartIOKitMatching` straight away.
2. The built-in personalities are only `IOPanicPlatform` and `IOExclaveProxy`
   (`xnu/iokit/KernelConfigTables.cpp:35-47`). `IOPanicPlatform` matches
   `IOPlatformExpertDevice` with probe score 0 and its start is
   `panic("Unable to find driver for this platform: \"%s\".", ...)`
   (`xnu/iokit/Kernel/IOPlatformExpert.cpp:2355-2368`).
3. Independently, `PE_lockdown_iokit` (`pe_init.c:202-207`) calls
   `ml_wait_max_cpus()`, an uninterruptible sleep until `MAX_CPUS_SET`
   (`xnu/osfmk/i386/machine_routines.c:856-863`). The only in-tree x86 caller of
   `ml_set_max_cpus` is `IOCPUInterruptController::initCPUInterruptController`
   (`xnu/iokit/Kernel/IOCPU.cpp:632`), which a platform kext must invoke. On Apple
   hardware that is AppleACPIPlatform/AppleACPICPU (closed).
4. `IOKitInitializeTime` (`xnu/iokit/Kernel/IOStartIOKit.cpp:73-88`), called from
   `bsd_init` (`xnu/bsd/kern/bsd_init.c:697-698`), waits up to 30 s for the resource
   `IORTC` and, on x86, another 30 s for `IONVRAM`. `Boot/run.sh` has `TIMEOUT=90`, so
   60 s of dead waiting is most of the budget.
5. `IOFindBSDRoot` waits up to 30 s for the `IOBSD` resource
   (`xnu/iokit/bsddev/IOKitBSDInit.cpp:706-716`); that resource is published by the
   kernel itself (`IOKitBSDInit.cpp:119`), so it is not a gap.

So the answer to "does a kernel with zero kexts boot": it reaches the banner and
IOKit start and then panics by design. The panic string in step 2 is a useful,
intended milestone: it proves early init, VM, the scheduler and IOKit matching work.

### 2.3 What the design says fills each role

- `Kernel/Extensions/README.md`: README only, "Nothing here yet" [V].
- `Docs/DESIGN.md` section 3.2 puts our IOKit drivers in `Kernel/Extensions/` and our
  sources that belong to an upstream component in `Manifests/<component>/` [V].
- S06 (`Docs/design/archive/SYSTEM-DESIGN.md:1578-1761`) names the x86 set:
  ACPIPlatform, ACPICPU, AppleAPIC (re-vendored APSL), ACPIPCIBridge, ACPIRTC,
  EFINVRAM, and a "Minimal W1 slice": the `x86-cpu-vendor` patch, loader
  `TSCFrequency`, ACPIPlatform parsing MADT/FADT/MCFG only (no AML), ACPICPU for
  the boot CPU, COM1 serial, ramdisk root. ACPICA (BSD-3 licensed option) is the AML
  answer later. [V that the document says this.]

### 2.4 Minimal native set to reach BSD init on x86_64

[I, derived from 2.2]

1. **Platform expert kext** (`Kernel/Extensions/ACPIPlatform/`): an
   `IODTPlatformExpert` (or `IOPlatformExpert`) subclass whose personality matches
   `IOPlatformExpertDevice` with a probe score above 0, so `IOPanicPlatform` loses.
   It reads the ACPI tables the loader already locates (MADT for the CPU list and
   LAPIC ids, FADT, MCFG) and publishes the nubs.
2. **Boot CPU driver** (same kext or `Kernel/Extensions/ACPICPU/`): an `IOCPU`
   subclass that calls `ml_processor_register` (exported:
   `xnu/config/Unsupported.exports:154`) and an `IOCPUInterruptController` whose
   `initCPUInterruptController(1)` leads to `ml_set_max_cpus`. Single CPU first; SMP
   start is a later step.
3. **RTC and NVRAM providers** that publish the `IORTC` and `IONVRAM` resources from
   real devices (CMOS RTC at ports 0x70/0x71; EFI variable store or a volatile
   store that is honest about being volatile), to remove the 2 x 30 s waits. These
   are real, small drivers, not placeholders.
4. I/O APIC, PCI, storage and the rest are T1 and not needed for T0 with a ramdisk
   root.

x86_64 has no board-library hook (`CURRENT_MACHINE_CONFIG` is `NONE`,
`xnu/makedefs/MakeInc.def:1148-1155`), so these cannot be linked into the kernel;
they must arrive as kexts, which makes section 4 a prerequisite.

---

## 3. Root filesystem and first process

### 3.1 mockfs

- [V] `options MOCKFS # <mockfs>` exists in `xnu/config/MASTER:114` and the sources in
  `xnu/bsd/conf/files:155-157`, but `mockfs` appears in no `MASTER.<arch>` option
  list (`MASTER.x86_64:27` `FILESYS_BASE`, `MASTER.arm64:27`; a grep of `config/*`
  for `mockfs` matched only `config/MASTER`). It is therefore not compiled into the
  kernel `Kernel/make.sh` builds.
- [V] When compiled in, mockfs is the last entry of the VFS table with
  `vfc_mountroot = mockfs_mountroot` (`xnu/bsd/vfs/vfs_conf.c:196-213`).
- [V] It presents the root device as a tree with three nodes: the root directory,
  `dev` (a mount point for devfs) and an executable; lookups map `sbin` to the root,
  `dev` to the dev node and `launchd` to the file node
  (`xnu/bsd/miscfs/mockfs/mockfs.h:39-55`, `mockfs_vnops.c:116-125`). The file's size
  is the device size (`mockfs_fsnode.c:81`). `mockfs_mountroot` does not validate the
  image and uses `DKIOCGETMEMDEVINFO` (`mockfs_vfsops.c:65-140`), so the root device
  must be a memory device and its raw content must be the Mach-O.
- [I] Enabling it needs a patchseries that adds `mockfs` to the option lists in
  `config/MASTER.x86_64` and `config/MASTER.arm64` (and `MASTER.arm64.MacOSX` if the
  list is overridden there). It is a configuration patch, in
  `Manifests/xnu/patches/`. Because the memory device is page-granular, the file
  size mockfs reports is the ramdisk size rounded to pages; trailing zero padding
  after the Mach-O is harmless to the loader in `mach_loader.c` [I].

### 3.2 Ramdisk root

- [V] `rd=md0` / `rootdev=` are parsed in `xnu/iokit/bsddev/IOKitBSDInit.cpp:730-733`.
- [V] `/chosen/memory-map` property `RAMDisk` is read as `uintptr_t ramdParms[2]`
  (16 bytes on x86_64) and registered with
  `mdevadd(-1, ml_static_ptovirt(ramdParms[0]) >> 12, size >> 12, 0)`
  (`IOKitBSDInit.cpp:777-795`). The device is a virtual memory device: the kernel
  reads the image through the static kernel mapping.
- [I] Therefore the ramdisk's physical range must be inside what the kernel maps
  statically, in practice inside `[kaddr, kaddr + ksize)` (E5). The loader must load
  the file directly above the kernel (page aligned, whole pages) and extend `ksize`.
- [V] `rd=mdX` then resolves through `mdevlookup` and logs
  `BSD root: md0, major %d, minor %d` (`IOKitBSDInit.cpp:801-830`).
- [V] `vmd0=`/`pmd0=` boot-args exist only under `CONFIG_MEMDEV_INSECURE`
  (`xnu/bsd/dev/memdev.c`), so the memory-map entry is the right route.
- [V] The planned file name is `\system\ramdisk.dmg` (`Docs/STATUS.md:1741-1742`,
  WP1.10). Nothing reads it today (G12).

### 3.3 bsd_init and exec constraints

- [V] Root mount loop: `setconf` -> `IOFindBSDRoot`, then `vfs_mountroot`; on failure
  it prints "cannot mount root, errno = %d" and loops forever
  (`xnu/bsd/kern/bsd_init.c:884-914`); `panic("bsd_init: cannot find root vnode")`
  at 922-923; devfs is mounted on `/dev` at 996-1003; `load_init_program` at 1108.
- [V] `load_init_program` prints `load_init_program: attempting to load %s` and tries
  `/sbin/launchd` (`xnu/bsd/kern/kern_exec.c:8069-8126`); argv is `[path]` plus an
  optional `-s`, envp is `USER_ADDR_NULL` (7944-8020). T0 will therefore print
  `argv[0]=/sbin/launchd` and no environment lines.
- [V] The kernel opens no descriptors for init: there is no `/dev/console` open in
  `kern_exec.c`. `Tests/boot/t0/t0.c` writes to fd 1 without opening anything, so
  its `write` calls would fail with EBADF and nothing would appear on serial.
  T0 must `open("/dev/console", O_RDWR)` three times (or open once and `dup`) first.
  devfs is mounted on the mockfs `dev` node before init runs, so the path exists.
- [V] Static executables: `xnu/bsd/kern/mach_loader.c:1325-1346` allows a
  non-`MH_DYLDLINK` executable when `cputype == CPU_TYPE_X86_64`
  ("x86_64 static binaries allowed"); for other architectures it returns
  `LOAD_FAILURE` unless the kernel is `DEVELOPMENT` or `DEBUG`.
- [V] `LC_MAIN` forces dyld: "kernel does *not* use entryoff from LC_MAIN. Dyld uses
  it." and `needs_dynlinker = TRUE` (`mach_loader.c:3047-3048`); without a dyld
  load command the load fails (1935-1942). A static T0 needs `LC_UNIXTHREAD`.
- [V] Hard page zero: `vm_map_has_hard_pagezero(map, 0x1000)` or `LOAD_BADMACHO`
  (`mach_loader.c:1058-1094`, `xnu/osfmk/vm/vm_map.c:19645-19660`); arm64 64-bit
  processes need a 4 GiB `__PAGEZERO`.
- [V] Code signing on x86_64 with no AMFI kext: without
  `CONFIG_ENFORCE_SIGNED_CODE` process enforcement defaults to 0
  (`xnu/bsd/kern/kern_cs.c:94-100,165-188`); `MASTER.x86_64:69` does not enable it.
  `mach_loader.c:1935-1942` fails only when `cs_process_global_enforcement()` is set.
  So an unsigned static x86_64 T0 is accepted with default boot-args. MAC hooks with
  no registered policy return success [I, standard MACF behaviour; not traced call
  by call].
- [V] arm64 is stricter: `MASTER.arm64:19` has `config_enforce_signed_code`, the
  RELEASE BSD options at `MASTER.arm64:24` include `secure_kernel` (which removes the
  `cs_enforcement_disable` boot-arg, `kern_cs.c`), and static executables are refused
  outside DEVELOPMENT/DEBUG. See section 5.

### 3.4 T0 as built today is not static (verified by a link)

Command, run in this task, output outside the repository:

```
clang --target=x86_64-unknown-macos26.5 -fuse-ld=lld -static -nostdlib \
  -fno-stack-protector -std=gnu11 -Wl,-e,_start \
  -o /tmp/claude-0/s/158806692692/scratchpad/t0chk/t0-x86_64 \
  Tests/boot/t0/start.S Tests/boot/t0/t0.c
```

Exit status 0, with `ld64.lld: warning: Option '-static' is not yet implemented.`
(The same without `-fuse-ld=lld` fails: clang invokes `/usr/bin/ld`.) The same
command with `--target=arm64-unknown-macos26.5` also exits 0. On both outputs the
header flags are `NOUNDEFS DYLDLINK TWOLEVEL PIE` and the load commands include
`LC_LOAD_DYLINKER`, `LC_MAIN` and `LC_DYLD_CHAINED_FIXUPS`, with a 4 GiB
`__PAGEZERO`.

Consequences:

- [V] `Tests/boot/t0/run.sh` (80 lines) checks "no `LC_LOAD_DYLIB`" and
  "`LC_MAIN` or `LC_UNIXTHREAD` present", so it passes this binary, which the kernel
  would reject (it would look for `/usr/lib/dyld`). The harness judges the wrong
  property.
- [V] ADR-34 (`Docs/DECISIONS.md:396+`) already records that ld64.lld implements
  neither `-static` nor `LC_UNIXTHREAD`, and `Boot/mkkernel/mkkernel.c` converts
  `LC_MAIN` to `LC_UNIXTHREAD` for the test kernels. T0 needs the equivalent for a
  user executable: clear `MH_DYLDLINK`/`MH_PIE`, drop `LC_LOAD_DYLINKER` and the
  chained-fixup command (T0 must then contain no pointers needing fixups), emit
  `LC_UNIXTHREAD` with the entry point. The proper home is the linker work under
  ADR-04, with a `mkkernel`-style tool as the interim, tested step.
- [V] The comment in `Tests/boot/t0/run.sh` mentions `run.sh --boot`; no argument
  parsing or boot mode exists.

### 3.5 How exit 42 is observed

- [V] Exit of the init process always panics (`xnu/bsd/kern/kern_exit.c:1841-1846`).
  The string is built at 1994-2024: the prefix is "initproc exited" when the
  `initproc_spawned` sysctl was set, otherwise "initproc failed to start", and with
  no exit reason the format is
  `"%s -- no exit reason available -- (signal %d, exit status %d %s)"`.
- [I] Expected last lines on serial for a correct T0:
  `t0: begin`, `argv[0]=/sbin/launchd`, `t0: exit 42`, then
  `panic(...): initproc failed to start -- no exit reason available -- (signal 0, exit status 42 )`.
  The harness should match `exit status 42` in the panic line as the pass criterion
  and treat any other panic as failure. `Tests/boot/t0/test.toml` currently expects
  only the artifact line "t0: 16 checks passed, 0 failed".

---

## 4. Kexts

- [V] `KLDBootstrap::readStartupExtensions` (`xnu/libsa/bootstrap.cpp:183-222`): if
  the kernel cache format is fileset it reads the fileset; else if
  `__PRELINK_INFO,__info` is non-empty it reads prelinked extensions; else it reads
  booter extensions (`Driver-*` entries under `/chosen/memory-map`, 367-470).
- [V] The x86_64 kernel link always creates empty `__PRELINK_TEXT`/`__PRELINK_INFO`
  sections (`xnu/makedefs/MakeInc.def:899-912`), so a bare kernel takes the booter
  path, finds no memory map and logs an error, which is not fatal.
- [V] Booter (`Driver-*`) kexts need runtime linking, which needs `CONFIG_KXLD`
  (`xnu/config/MASTER:541`); no `MASTER.<arch>` enables it, so
  `xnu/libkern/c++/OSKext.cpp:1492` takes the `!CONFIG_KXLD` paths. kxld sources are
  in the tree (`xnu/libkern/kxld`), so enabling it is a possible configuration
  patch, but it is not how this release is meant to boot and its state with this
  toolchain is [U].
- [V] Missing "kernel component" pseudo-kexts only log errors
  (`bootstrap.cpp:100-117,572-600`).
- [V] Non-fileset x86 is `KCFormatDynamic`, arm64 is static/KCGEN
  (`xnu/pexpert/gen/kcformat.c:188-210`).
- [V] For a fileset the kernel walks the collection's `LC_DYLD_CHAINED_FIXUPS`
  itself: `kernel_collection_slide` computes `slide = mh - __TEXT.vmaddr`, returns 0
  if the collection has no chained fixups, otherwise walks every segment's page
  starts and calls `walk_chain` (`xnu/osfmk/mach/dyld_kernel_fixups.h:211-325`).
  It does not skip any member in that loop. Multi-start pages are not implemented
  (returns 1 at the `DYLD_CHAINED_PTR_START_MULTI` branch).
- [U] Whether the x86 path expects the kernel member's own pointers to be already
  rebased by the booter while the same walk covers them (the comment at
  `i386_init.c:746-750` says the booter slid the kernel proper) was not resolved.
  With `kslide = 0` and a collection built with fully resolved pointers and no
  chained-fixups command, the walk returns 0 immediately and the question does not
  arise. That is the smallest correct first target.
- [V] `Tools/forge/src/kernelcache.rs` is a container writer: it packs the kernel and
  kexts into an `MH_FILESET` and rewrites file offsets; it does no symbol
  resolution, emits no `__PRELINK_INFO` and no fixups. `Docs/STATUS.md:1870-1901`
  (WP1.10) says the loader validates kext members but does not map them.

What a real kernel collection needs [I]:

1. `forge kernelcache` becomes a prelinker: assign each kext a VA range after the
   kernel, resolve each kext's undefined symbols against the kernel's exports and
   the KPI lists in `xnu/config/*.exports`, apply the kext's relocations, patch
   C++ vtables where the kext subclasses kernel classes (the kxld vtable-patching
   rules), and write `__PRELINK_INFO` with the kexts' Info.plists
   (`_PrelinkExecutableLoadAddr` and the related keys that
   `OSKext::initWithPrelinkedInfoDict` reads).
2. The loader maps every member's segments, not only `com.apple.kernel`
   (`Boot/loader/macho.c:242-318`), covers them with `ksize`, and sets
   `KC_hdrs_vaddr` to the collection header.
3. Alternative considered: enable `CONFIG_KXLD` and pass kexts as `Driver-*`
   entries. Fewer tool changes, but it revives a path Apple no longer ships on this
   release. I would not choose it without a compile check; record the decision as
   an ADR either way.

---

## 5. arm64 / VMAPPLE

### 5.1 Contract (verified)

- `boot_args` (`xnu/pexpert/pexpert/arm64/boot.h:50-64`): Revision, Version 2,
  `virtBase`, `physBase`, `memSize`, `topOfKernelData`, `Video`, `machineType`,
  `deviceTreeP`, `deviceTreeLength`, `CommandLine`, `bootFlags`, `memSizeActual`.
- Entry `_start` -> `start_first_cpu` (`xnu/osfmk/arm64/start.s:231-233,468`), `x0` =
  `boot_args`, reads `virtBase`/`physBase`/`memSize`/`bootFlags`. No `CurrentEL` or
  EL2 handling appears in `start.s`: the kernel expects EL1.
- Link address `ARM64_LINK_ADDR = 0xfffffe0007004000`
  (`xnu/makedefs/MakeInc.def:446`).
- `arm_slide_rebase_and_sign_image` (`xnu/osfmk/arm/arm_init.c:230-305`): static
  kernel, `slide = k_mh - VM_KERNEL_LINK_ADDRESS`, then `rebase_threaded_starts`
  when `__TEXT,__thread_starts` is non-empty; fileset uses
  `kernel_collection_slide`.
- Device tree is Apple's format (same emitter as x86). Properties the early code
  requires: `/chosen` (panic without it, `arm_init.c:400,557`), `/chosen`
  `dram-base` and `dram-size` (`arm_init.c:561,565`; which configuration reaches
  these lines is [U]), `random-seed` (`pe_gen.c:188`), `/cpus/cpuN` with `state`,
  `timebase-frequency` and related (`xnu/pexpert/arm/pe_identify_machine.c:57-135`),
  `/arm-io` `ranges` (170-176), `/arm-io/gic` with a 32-byte `reg`
  (`xnu/pexpert/arm/pe_fiq.c:81-117`, panics otherwise), `/defaults` `serial-device`
  phandle to a PL011 node with `AAPL,phandle`, `compatible`, `reg`
  (`xnu/pexpert/arm/pe_serial.c:719-720,832-940`, panics if absent).
- `VMAPPLE` configuration (`xnu/pexpert/pexpert/arm64/VMAPPLE.h`):
  `CPU_HAS_APPLE_PAC`, `HAS_PARAVIRTUALIZED_PAC`, `HAS_PARAVIRTUALIZED_CTRR`,
  `HAS_GIC_V3`, `PL011_UART`, `__ARM_16K_PG__`, SME/SME2. Machine flags
  `-march=armv8.5a+sme2` (`MakeInc.def:95`).
- PAC setup is a hypercall that must succeed:
  `mov x0, #VMAPPLE_PAC_SET_INITIAL_STATE; hvc #0; cbnz x0, .`
  (`xnu/osfmk/arm64/pac_asm.h:100-162`, ids in `xnu/osfmk/arm64/hv_hvc.h:53-60`);
  key switches on context switch do the same (`cswitch.s:227-296`,
  `machine_routines_asm.s:110-134`).
- `AppleARMSMP` is built in (`xnu/iokit/Kernel/arm/AppleARMSMP.cpp:167,199`), so CPU
  registration needs no kext on arm64, but a platform expert still does.
- Board library hook: `-force_load $(KDKROOT)/System/Library/KernelSupport/lib<MACHINE_CONFIG>.os.<KERNEL_CONFIG>.a`
  (`MakeInc.def:1148-1155`). For VMAPPLE that archive is Apple's closed library;
  the kernel link needs something at that path.
- SPTM enablement list does not include vmapple (`MakeInc.def:34,1164-1186`);
  `MASTER.arm64.MacOSX:13-24` selects `config_pmap_ppl` unless SPTM.

### 5.2 Which QEMU can host it

- [V] Installed here: QEMU 8.2.2 (`qemu-system-aarch64 --version`); its
  `-machine help` lists `virt*` and `sbsa-ref`, no Apple machine.
- [I] Upstream QEMU gained a `vmapple` machine in a later release; it depends on
  Apple's Hypervisor.framework and macOS-host-only device models, so it is not an
  option on the Linux CI hosts. I did not verify the exact version.
- [V] ADR-11 (`Docs/DECISIONS.md:102-113`) already rejects booting VMAPPLE unchanged
  ("it calls Apple's hypervisor, which QEMU on Linux does not provide") and chooses
  a new board `VIRTBOARD` with `-cpu max`.
- [V] `Boot/run-arm64.sh:86-87` uses `-machine "$MACHINE" -cpu cortex-a57`.
  [I] Cortex-A57 does not advertise the 16K translation granule that
  `__ARM_16K_PG__` needs; ADR-11's `-cpu max` does. The run script and
  `Docs/spec/QEMU-MINIMAL-PLATFORM.md:30` disagree with ADR-11 on this.

### 5.3 What the loader does for arm64

- [V] `Boot/loader/handoff-arm64.S` (98 lines) drops EL2 to EL1 with
  `HCR_EL2 = RW`, caches and MMU off, and branches with `x0 = boot_args`. It does
  not stay resident at EL2, so there is no monitor to answer `hvc`.
- [V] `macho_phys` maps VA minus `0xfffffe0000000000` (`Boot/loader/macho.c:38-59`,
  `Boot/loader/kernelimg.h:19-20`). The arm64 test kernel is linked at
  `0xfffffe0040200000` to land at PA 0x40200000 (`Boot/build.sh:170-174`). xnu's
  link address would land at PA 0x07004000, which is not RAM on `virt` (RAM starts
  at 0x40000000). The loader must place the kernel anywhere suitable in RAM and
  compute `virtBase`/`physBase` so that `virtBase - physBase` matches, which is what
  the arm64 contract allows and iBoot does.
- [V] The arm64 tree is the same three-node tree as x86; none of the properties in
  5.1 are present. S07 specifies an FDT-to-Apple-DT conversion in the loader
  (`SYSTEM-DESIGN.md:1761-1967`); not implemented.
- [V] `Docs/STATUS.md:267-304` (BUG-06): boot_args and the EL2->EL1 hand-off are
  closed for the test kernel; an arm64 Mach-O xnu has not been booted.

### 5.4 Realistic plan

[I] Follow ADR-11/S07, in this order:

1. patchseries series `arm64-virtboard` in `Manifests/xnu/patches/`: add `VIRTBOARD` to
   `SUPPORTED_ARM64_MACHINE_CONFIGS` and a `pexpert/pexpert/arm64/VIRTBOARD.h` derived
   from `VMAPPLE.h` without `CPU_HAS_APPLE_PAC`, `HAS_PARAVIRTUALIZED_PAC`,
   `HAS_PARAVIRTUALIZED_CTRR`, SME; build as `arm64`, not `arm64e`; machine flags
   without `+sme2`. `Manifests/xnu/patches/series` already carries
   `arm64-without-implicit-sme`.
2. Our board library, built to the name the link expects
   (`libVIRTBOARD.os.<CONFIG>.a`), providing the functions Apple's closed archive
   supplies (S07 lists the `rorgn_*` set and puts the sources in
   `Kernel/port/arm64-virt/`; under the current layout rule in `Docs/DESIGN.md` 3.2
   that is `Manifests/xnu/` sources or a directory beside `Kernel/libcc_kext`; the
   layout document should say which). The exact undefined-symbol list comes from
   the first VIRTBOARD link attempt.
3. `Kernel/make.sh`: `MACHINE_CONFIGS=VIRTBOARD`, and a kernel configuration that can
   exec T0. RELEASE on arm64 refuses static executables and enforces signed code
   (section 3.3). Either build `DEVELOPMENT` for the T0 gate or give T0 a real
   dyld-less path that RELEASE accepts; the first is the honest short route and
   should be recorded as a decision.
4. Loader: free physical placement with `virtBase`/`physBase`; FDT-to-ADT
   conversion producing the nodes in 5.1 from QEMU's FDT (RAM, GICv3 distributor
   and redistributor, PL011, timer frequency from `CNTFRQ_EL0`, PSCI method);
   `random-seed`; `memory-map` with `RAMDisk`.
5. `Boot/run-arm64.sh`: `-machine virt,gic-version=3 -cpu max`.
6. Platform kext `Kernel/Extensions/VirtualBoardPlatform/` (platform expert matching the
   tree's `compatible`), then GIC and RTC drivers as S07 names them. arm64 has no
   `IOPanicPlatform`-free shortcut either: the personality table is shared
   (`KernelConfigTables.cpp:35-47`).

---

## 6. Ordered work list

Each step is small, has one observable result on COM1/PL011, and names where the
code belongs. "New" = new native code of ours; "Patch" = patchseries on pristine xnu;
"Cfg" = script or configuration.

### 6.1 x86_64

| # | Step | Where | Kind | Serial milestone |
|---|---|---|---|---|
| X1 | Loader prints the EFI memory map before exit (debug option) to settle G7; decide staging copy versus fixed allocation | `Boot/loader/memmap.c`, `main.c` | New | map dump showing whether 0x100000..end-of-kernel is free under OVMF |
| X2 | Device tree: `/chosen/random-seed` (64 bytes from `EFI_RNG_PROTOCOL`, with RDRAND/RDSEED mixed in; refuse to boot rather than pass a constant), `/chosen/memory-map` with `DeviceTree`, `/efi/platform` with `FSBFrequency`, `TSCFrequency`, `InitialTSC`; fix `device_type`; grow the arena | `Boot/loader/main.c`, new `Boot/loader/rng.c`, `Boot/loader/tsc.c` (calibrate against ACPI PM timer or HPET); extend `Boot/testkernel` to print the new properties | New | test kernel reports the new fields; `Tests/boot` checks added |
| X3 | Runtime services: reserve a VA window, write `VirtualStart` per runtime descriptor, set `efiRuntimeServicesPageStart/Count/VirtualPageStart`, typed `SetVirtualAddressMap` call after exit with correct argument order | `Boot/loader/memmap.c`, `Boot/loader/efi.h:134`, `main.c:486-498` | New | test kernel prints remapped runtime ranges; closes the open part of BUG-05/BUG-25 |
| X4 | CPU and timebase: patchseries `x86-cpu-vendor` (accept the CPU, take TSC frequency from `/efi/platform` `TSCFrequency`); Intel model in the run script | `Manifests/xnu/patches/` + `series`; `Boot/run.sh:76`; update `Docs/spec/QEMU-MINIMAL-PLATFORM.md` | Patch, Cfg | with `debug=0x8`-class bits: kprintf TSC/bus frequency lines |
| X5 | Boot bare xnu with `serial=3 -v debug=0x14e keepsyms=1`; add an xnu boot mode to the run script that matches kernel strings instead of the test-kernel protocol | `Boot/run.sh`, `Boot/image.sh`, new `Tests/boot/xnu-banner` | Cfg | `Darwin Kernel Version ... xnu-12377.121.6` |
| X6 | Record the expected zero-kext stop as a test | `Tests/boot/xnu-banner` | Cfg | `Unable to find driver for this platform` panic |
| X7 | Real kernel collection: prelink in `forge kernelcache` (symbol resolution against kernel exports, relocations, vtable patching, `__PRELINK_INFO`); loader maps all members and sets `KC_hdrs_vaddr` | `Tools/forge/src/kernelcache.rs`, `Boot/loader/macho.c:242-318`, `main.c:227-316` | New | OSKext load lines with `-v`; a trivial test kext's start message |
| X8 | Platform kexts: platform expert (MADT/FADT/MCFG, no AML), boot-CPU `IOCPU` + interrupt controller, CMOS RTC, NVRAM provider | `Kernel/Extensions/ACPIPlatform/` and siblings | New | no platform panic; boot proceeds past `PE_lockdown_iokit` into `bsd_init` without the 2 x 30 s waits |
| X9 | mockfs: configuration patchseries adding `mockfs` to the arch option lists | `Manifests/xnu/patches/` | Patch | (with X10) root mount attempt |
| X10 | Ramdisk: loader reads `\system\ramdisk.dmg` above the kernel inside `ksize`, writes `RAMDisk` (2 x u64); image script adds the file; command line adds `rd=md0` | `Boot/loader/main.c`, `Boot/image.sh` | New, Cfg | `BSD root: md0, major N, minor 0`, then `load_init_program: attempting to load /sbin/launchd` |
| X11 | T0 made truly static: `LC_UNIXTHREAD`, no `MH_DYLDLINK`, no dyld commands, valid `__PAGEZERO`; T0 opens `/dev/console` before writing; harness rejects `LC_LOAD_DYLINKER`/`LC_MAIN`; real `--boot` mode | `Tests/boot/t0/{t0.c,start.S,run.sh,test.toml}`; post-link tool beside `Boot/mkkernel` or the ADR-04 linker work | New | `t0: begin`, `argv[0]=/sbin/launchd`, `t0: exit 42` |
| X12 | Gate: match the init-exit panic line | `Tests/boot/t0/run.sh` | Cfg | `initproc failed to start -- no exit reason available -- (signal 0, exit status 42 )` |

X1 to X3 can be done and tested today with the existing test kernel, before any
xnu link exists. X9 to X11 are independent of X7/X8 in authorship but can only be
observed after them. X11's first half (the static-link and harness fix) is
verifiable now without booting.

### 6.2 arm64

| # | Step | Where | Kind | Serial milestone |
|---|---|---|---|---|
| A1 | `VIRTBOARD` board patch series (no PAC hypercalls, arm64 ABI, classic pmap, no SME) | `Manifests/xnu/patches/` | Patch | kernel links for VIRTBOARD up to the board-library undefined list |
| A2 | Board library for the force-load hook | location to fix in `Docs/DESIGN.md` 3.2 (S07 says `Kernel/port/arm64-virt/`) | New | VIRTBOARD kernel links |
| A3 | Loader: free physical placement with `virtBase`/`physBase`; FDT-to-ADT conversion; `random-seed`; `memory-map` | `Boot/loader/macho.c:38-59`, `main.c`, new `Boot/loader/fdt.c` | New | arm64 test kernel prints the converted tree; then xnu banner on PL011 |
| A4 | Run script: `virt,gic-version=3 -cpu max` | `Boot/run-arm64.sh:86-87` | Cfg | same banner under the 16K granule |
| A5 | `VirtualBoardPlatform` kext (plus GIC/RTC as needed), in the collection from X7 | `Kernel/Extensions/` | New | past platform match into `bsd_init` |
| A6 | Kernel configuration able to exec T0 (DEVELOPMENT, or a decided alternative), mockfs, ramdisk | `Kernel/make.sh`, patches | Cfg, Patch | `BSD root: md0`, T0 lines, `exit status 42` panic |

### 6.3 Decisions the work list needs recorded (ADR candidates)

1. TSC source: `x86-cpu-vendor` patch (design) versus unpatched Penryn path.
2. Kernel placement under OVMF: staging copy after exit versus slide.
3. Kext delivery: prelinked collection built by `forge kernelcache` versus
   `CONFIG_KXLD` + `Driver-*`.
4. arm64 kernel configuration for the T0 gate (RELEASE cannot exec a static T0).
5. Home of the arm64 board library in the section 3.2 layout.
6. CI CPU models: `Boot/run.sh:76` (`-cpu max`) and `Boot/run-arm64.sh:87`
   (`cortex-a57`) both disagree with the ADRs.

---

## 7. Limits of this survey

- No boot was run; every stop point is from reading code.
- S09 and S10 of `Docs/design/archive/SYSTEM-DESIGN.md` were not read in detail.
- QEMU TCG behaviour for `IA32_PERF_STS`, `MSR_PLATFORM_INFO`, CPUID 0x15 and leaf
  0x40000010 is from memory, not from QEMU's source: [U].
- The exact interaction between booter-side rebasing and
  `kernel_collection_slide` on x86 is [U] (section 4).
- Which arm64 configuration reaches the `dram-base`/`dram-size` panics is [U].
- The MACF behaviour with no policy loaded was not traced hook by hook.
- Line numbers marked as ranges were read; a few single-line numbers inside long
  functions (`tsc.c` paths, `pe_serial.c` probe order) are from the ranges quoted
  and should be re-checked when cited in a patch description.
