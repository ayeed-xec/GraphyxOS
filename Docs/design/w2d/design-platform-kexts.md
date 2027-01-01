<!-- SPDX-License-Identifier: BSD-2-Clause -->
<!-- Copyright (c) 2026 The GRAPHYX Authors -->

# W2d design: the platform kexts (x86_64 `ACPIPlatform`, arm64 `VirtualBoardPlatform`)

Design date 2026-12-17. Repository `the repository root`, branch `wave-2d-boot`, xnu
`Kernel/xnu` (xnu-12377.121.6, pristine). Design only: nothing in the repository was
edited or built. One compile experiment ran in the session scratchpad
(`/tmp/claude-0/s/158806692692/scratchpad/pk/pk.cpp`, section 2.10).

Conventions:

- **VERIFIED** = read in source at the file:line given, or shown by the quoted experiment.
- **INFERENCE** = follows from verified facts, not demonstrated by a run.
- Paths without a prefix are relative to `Kernel/xnu/`. Repository paths start with a
  top-level directory (`Boot/`, `Kernel/`, `Tools/`, `Docs/`, `Tests/`, `Manifests/`).
- `Boot/loader/main.c` is being edited by the loader lane while this was written; its line
  numbers are as read on 2026-12-17 and may move.
- Inputs: `/home/user/w2d-notes/{boot-path,link-path,repo-rules,compile-arm64,loader,
  design-kernel-collection,design-arm64-board}.md`; `Docs/DESIGN.md` 3.2;
  `Tools/ci/layout.txt`; archived S06 (`Docs/design/archive/SYSTEM-DESIGN.md:1578-1761`).

---

## 0. Summary

A kernel with no kexts stops in `IOPanicPlatform` and, even without that panic, sleeps
forever in `ml_wait_max_cpus()`. What a Mac gets from closed Apple kexts at this point is
a platform expert, a CPU driver and an interrupt path into IOKit, an RTC and NVRAM. This
design supplies them as two kexts of ours, BSD-2-Clause, subclassing the open xnu classes
(`IODTPlatformExpert`, `IOCPU`, `IOCPUInterruptController`, `IORTC`, `IOInterruptController`,
`IOPMGR`), delivered in the prelinked boot collection that the kernel-collection lane builds.

- **x86_64, `Kernel/Extensions/ACPIPlatform/`** (bundle `org.graphyx.driver.ACPIPlatform`):
  `ACPIPlatformExpert` reads RSDP, XSDT, MADT and FADT (no AML); creates one CPU nub per
  enabled MADT processor and an RTC nub; creates `ACPICPUInterruptController`, which
  sets the CPU count with `ml_set_max_cpus`; `ACPICPU` registers each CPU in xnu's
  two-phase `ml_processor_register` protocol; `ACPIRTC` reads the CMOS clock and publishes
  `IORTC`. No CPU power-management kext: xnu's own `hlt` idle path is used.
- **arm64, `Kernel/Extensions/VirtualBoardPlatform/`** (bundle `org.graphyx.driver.VirtualBoardPlatform`):
  `VirtualBoardPlatformExpert`, `GICv3` (the child of xnu's passthrough interrupt controller,
  sends IPIs), `VirtualBoardPMGR` (`IOPMGR` over PSCI), `PL031RTC`. All four are on the boot
  path: `AppleARMSMP`'s `cpu_boot_thread` waits without timeout for the platform expert,
  a child interrupt controller and an `IOPMGR`, and the boot CPU's first IPI panics unless
  it goes through the interrupt controller's `sendIPI`.
- **NVRAM** is not on the T0 path. On x86_64 that costs one bounded 30 s wait in
  `IOKitInitializeTime`; the EFI-variable NVRAM driver is the first step after T0.
  Done since: `Docs/design/platform-nvram.md` (ADR-770 to ADR-773); the wait is gone.

Each step has one serial milestone, from "no `Unable to find driver for this platform`"
to "`Still waiting for root device`" (or `BSD root: md0` when the ramdisk lane is done).

---

## 1. Scope and non-goals

In scope:

1. The contract xnu imposes on platform kexts on x86_64 and on arm64 (VIRTBOARD), up to
   `bsd_init` reaching the root-device search, established from source.
2. The kexts that satisfy it, their classes, matching, data structures and behaviour.
3. Where they live (DESIGN 3.2 layout), how they are compiled, against which headers, by
   which script, and how they reach the boot collection.
4. Tests with one serial milestone per step, and negative tests.
5. The interface this design needs from the loader lane, the kernel-collection lane and the
   VIRTBOARD board lane, stated as requirements on them.

Non-goals (each named so nothing here pretends to cover it):

- AML (ACPICA), ACPI namespace nubs, `IOACPIFamily`, `IOACPIPlatformDevice::evaluateObject`
  (archived S06 W3 items). Without AML there is no `_S5`, so ACPI soft-off is not offered.
- I/O APIC, MSI/MSI-X, PCI host bridge, HPET nubs, SMBIOS identity, battery/AC nubs.
- CPU power management (`pmKextRegister`), sleep/wake (S3), hibernation.
- NVRAM before T0 (designed in 6.6, scheduled after T0, step P10).
- SMP bring-up of application processors on x86_64 (the design registers every MADT CPU
  correctly; starting APs is step P11 and is tested with `-smp 4`).
- The kernel collection builder and the loader's collection mapping (kernel-collection
  design), VIRTBOARD configuration and board library (arm64-board design), mockfs, ramdisk,
  static T0 (boot-path X9-X11).

---

## 2. The contract xnu imposes

### 2.1 Delivery and identity

| # | Contract | Where | Kind |
|---|---|---|---|
| D1 | The built-in personality table holds only `IOPanicPlatform` (provider `IOPlatformExpertDevice`, `IOProbeScore 0`) and `IOExclaveProxy`. | `iokit/KernelConfigTables.cpp:35-47` | VERIFIED |
| D2 | `IOPanicPlatform::start` panics `Unable to find driver for this platform: "%s".` A platform expert must match `IOPlatformExpertDevice` with a probe score above 0 and start successfully; if our `start` fails, `IOPanicPlatform` is the remaining candidate and the same panic follows. | `iokit/Kernel/IOPlatformExpert.cpp:2356-2368` (panic 2364) | VERIFIED (code); fallback order INFERENCE |
| D3 | No kext linker in this kernel: `CONFIG_KXLD` is in no `MASTER.<arch>`; kexts arrive only prelinked in the `MH_FILESET` boot collection. | `config/MASTER:541`, `libkern/c++/OSKext.cpp:1492` (boot-path section 4, design-kernel-collection 2.1-2.3) | VERIFIED by those surveys (not re-read in this task) |
| D4 | A kext may declare `com.apple.kpi.private`; the "only Apple kexts" check (bundle prefix `com.apple.` plus copyright string) is compiled only under `CONFIG_KXLD`, so an `org.graphyx.*` bundle is accepted. | `libkern/c++/OSKext.cpp:208,211,9728-9730,9815-9851` | VERIFIED |
| D5 | Kexts link against `com.apple.kpi.*` only; a dependency on `com.apple.kernel` is refused. Compatible versions: `com.apple.kpi.iokit` 7.0, `libkern` 8.0.0d0, `mach` 8.0.0d0, `private` 8.0.0b1, `unsupported` 8.0.0b1. | `OSKext.cpp:9720-9741`; `config/System.kext/PlugIns/{IOKit,Libkern,Mach,Private,Unsupported}.kext/Info.plist` | VERIFIED |

### 2.2 x86_64: the sequence from IOKit start to the root search

| # | What happens | Where | Kind |
|---|---|---|---|
| S1 | `kernel_bootstrap_thread` calls `PE_init_iokit`. On x86 it calls `InitIOKit(deviceTreeHead)` and `StartIOKitMatching()` at once ("commpage initialization requires IOKit enumeration of CPUs"). | `osfmk/kern/startup.c:801-802`; `pexpert/i386/pe_init.c:113-200` | VERIFIED |
| S2 | Before that, in `i386_init`, the kernel counts enabled MADT processors itself: `max_cpus_from_firmware = acpi_count_enabled_logical_processors()`, which finds the RSDP through the EFI configuration table (`efi_get_rsdp_physaddr`). If the count is 0, `cpu_data_startup_init` panics `percpu: max_cpus_from_firmware not yet initialized`. | `osfmk/i386/i386_init.c:960`; `osfmk/i386/acpi.c:626-760`; `osfmk/i386/AT386/model_dep.c:1834-1906`; `osfmk/i386/mp_desc.c:539-561` (panic 548) | VERIFIED |
| S3 | The root nub `IOPlatformExpertDevice` is built from the device-tree root; `compareName` uses `IODTCompareNubName` (`name`, `compatible`, `device_type`). | `IOPlatformExpert.cpp:2077-2100` | VERIFIED |
| S4 | `IODTPlatformExpert::probe` rejects the provider unless it matches the personality's `IONameMatch`. `deleteList()` and `excludeList()` are pure virtual: a subclass must define them. | `IOPlatformExpert.cpp:1615-1628`; `iokit/IOKit/IOPlatformExpert.h:356-357` | VERIFIED |
| S5 | `IOPlatformExpert::start`: sets `clock-frequency`, creates `gIOInterruptControllers`, `setPlatform(this)` (attaches `IOResources`), `PMInstantiatePowerDomains()` (creates and starts `IOPMrootDomain`), then `configure(provider)`. | `IOPlatformExpert.cpp:129-194` (175, 178); `iokit/Kernel/IOService.cpp:1595-1640`; `IOPlatformExpert.cpp:538-544` | VERIFIED |
| S6 | `IODTPlatformExpert::configure` → `processTopLevel`: detaches the `deleteList` entries, `publishNVRAM()`, then `assert(gIOOptionsEntry != NULL)`; publishes `/cpus/*` and then the top level minus `excludeList` as `IOPlatformDevice` nubs. `publishNVRAM` creates `IODTNVRAM` only if a `/options` node exists. `assert` is live only with `mach_assert` (DEVELOPMENT and DEBUG configs). | `IOPlatformExpert.cpp:1631-1640,1722-1750` (1737-1738), `1477-1486`, `2193-2215`; `config/MASTER.x86_64:21-22`, `MASTER.arm64:21-22` | VERIFIED |
| S7 | CPU registration is two-phase: `ml_processor_register(cpu_id, lapic_id, &processor, boot_cpu, start=FALSE)` for every CPU, then `start=TRUE` for every CPU. The first `start=TRUE` call runs `cpu_topology_sort` (must run on CPU 0; logical numbers in local-APIC-ID order, boot CPU stays 0); a `start=TRUE` for an unregistered APIC ID panics; `cpu_id` is stored as `cpu_data->cpu_id`; the call for the last CPU number asserts `MAX_CPUS_SET` and calls `ml_cpu_init_completed`. | `osfmk/i386/machine_routines.c:542-678`; `osfmk/i386/cpu_topology.c:73-120` | VERIFIED |
| S8 | `cpu_topology_start_cpu(n)` calls `processor_boot` only if `n < machine_info.max_cpus`; `machine_info.max_cpus` is set by `ml_set_max_cpus`. So `ml_set_max_cpus` must run **before** the first `start=TRUE`, or no CPU is booted. | `cpu_topology.c:240-254`; `machine_routines.c:834-853` | VERIFIED |
| S9 | `ml_set_max_cpus(n)` is called in-tree on x86 only by `IOCPUInterruptController::initCPUInterruptController(sources)` with `n = sources`. | `iokit/Kernel/IOCPU.cpp:599-635` (632) | VERIFIED |
| S10 | `PE_lockdown_iokit` → `ml_wait_max_cpus()`: `lck_mtx_sleep(..., THREAD_UNINT)` until `MAX_CPUS_SET`. No timeout. | `pexpert/i386/pe_init.c:202-207`; `machine_routines.c:856-866` | VERIFIED |
| S11 | For the boot CPU, `processor_boot` → `cpu_start(0)` → `cpu_machine_init` → `PE_cpu_machine_init(cdp->cpu_id, ...)`, which panics `invalid target CPU` unless `cpu_id` is an `IOCPU`, then calls `IOCPU::initCPU(boot)`. Application processors are started by xnu itself (`intel_startCPU`), not through `IOCPU::startCPU`. | `osfmk/i386/cpu.c:118-145,182-196`; `IOCPU.cpp:146-158` | VERIFIED |
| S12 | `IOCPU::start` returns `false` unless `USE_APPLEARMSMP` is 0 (true on x86_64); it adds the CPU to `gIOCPUs` and sets bus, clock and timebase properties on its nub. | `IOCPU.cpp:372-428` | VERIFIED |
| S13 | `IOCPUInterruptController::registerCPUInterruptController` marks itself `IOPlatformInterruptController = true`, `registerService()`, and registers with the platform under that name. `enableCPUInterrupt(cpu)` installs its `handleInterrupt` through `ml_install_interrupt_handler` → `PE_install_interrupt_handler`, and when every CPU has done so calls `IOService::cpusRunning()` (which ends unlimited config-thread creation, `IOService.cpp:6149-6152,6176-6179`). | `IOCPU.cpp:637-697`; `machine_routines.c:500-515` | VERIFIED |
| S14 | `IOCPUInterruptController::registerInterrupt` blocks `THREAD_UNINT` until every CPU has called `enableCPUInterrupt`. | `IOCPU.cpp:699-749` | VERIFIED |
| S15 | `bsd_init` → `IOKitInitializeTime()`: waits up to 30 s for resource `IORTC` and, on x86, up to 30 s for `IONVRAM`, then `clock_initialize_calendar()` → `PEGetUTCTimeOfDay` → `gIOPlatform->getUTCTimeOfDay`, whose default returns `getGMTTimeOfDay()` = 0. | `bsd/kern/bsd_init.c:697-698`; `iokit/Kernel/IOStartIOKit.cpp:73-88`; `IOPlatformExpert.cpp:394-398,494-498,1407-1417`; `osfmk/kern/clock.c:1052` | VERIFIED |
| S16 | `IOFindBSDRoot` waits up to 30 s for the kernel's own `IOBSD` resource, then loops on the root device; with no device it prints `Still waiting for root device`. | `iokit/bsddev/IOKitBSDInit.cpp:706-716,900-916` | VERIFIED |
| S17 | `IOSecureBSDRoot` (wait up to 30 s for `IOPlatformExpert`) is compiled only with `CONFIG_SECURE_BSD_ROOT`, which `MASTER.x86_64` does not enable and `MASTER.arm64.MacOSX` does. Any `IOPlatformExpert` subclass satisfies it; the `SecureRootName` call then returns `kIOReturnUnsupported`, which is the "not implemented" answer. | `IOKitBSDInit.cpp:1043-1066`; `bsd/kern/bsd_init.c:916`; `config/MASTER.x86_64:69`; `config/MASTER.arm64.MacOSX:99`; `IOPlatformExpert.cpp:1544-1585` | VERIFIED |

### 2.3 Every wait on the path, and who ends it

| Wait | Bound | Ended by | Kind |
|---|---|---|---|
| `ml_wait_max_cpus` (S10) | none, `THREAD_UNINT` | `ACPICPUInterruptController::initCPUInterruptController(ncpus)` from `ACPIPlatformExpert::start` | VERIFIED |
| `lookUpInterruptController(name)` (`IOPlatformExpert.cpp:446-464`, `IOLockSleep ... THREAD_UNINT` 458-459) | none | `registerCPUInterruptController` before any nub that names `IOPlatformInterruptController` registers an interrupt | VERIFIED |
| `setCPUInterruptProperties` → `waitForService(IOInterruptController with IOPlatformInterruptController=true)` (`IOPlatformExpert.cpp:468-480`, 475) | none | x86: not called on our path (no device interrupt controller before I/O APIC work). arm64: `PassthruInterruptController::init` registers that service (`PassthruInterruptController.cpp:42-56`) | VERIFIED |
| `callPlatformFunction(name, waitForFunction=true)` → `waitForService(resourceMatching(name))` (`IOPlatformExpert.cpp:1567`) | none | we never call it with `true`; `IOSecureBSDRoot` calls it with `false` | VERIFIED |
| `IOCPUInterruptController::registerInterrupt` (S14) | none | every CPU's `initCPU` → `enableCPUInterrupt` | VERIFIED |
| `IOKitInitializeTime` `IORTC` (S15) | 30 s | `ACPIRTC` / `PL031RTC` `publishResource("IORTC", this)` | VERIFIED |
| `IOKitInitializeTime` `IONVRAM` (x86 only) | 30 s | `registerNVRAMController` → `publishResource("IONVRAM")` (`IOPlatformExpert.cpp:1491-1541`, 1540); not provided before T0 (6.6) | VERIFIED |
| `IOFindBSDRoot` `IOBSD` (S16) | 30 s | kernel itself (`IOKitBSDInit.cpp:119`, boot-path 2.2) | VERIFIED by survey |
| `IOSecureBSDRoot` (S17) | 30 s, arm64 only | any `IOPlatformExpert` subclass | VERIFIED |
| arm64 `cpu_boot_thread`: platform expert, child controller, `IOPMGR`, each CPU nub (2.9) | none | `VirtualBoardPlatformExpert`, `GICv3`, `VirtualBoardPMGR`, loader CPU nodes | VERIFIED |

### 2.4 x86_64 interrupt delivery

- `interrupt()` gives a vector to `lapic_interrupt` first; anything not handled there goes
  to `PE_incoming_interrupt(vector)` for CMCI and `PE_incoming_interrupt((cnum << 8) |
  vector)` otherwise (`osfmk/i386/trap.c:403-417`). VERIFIED.
- `PE_incoming_interrupt` calls the single installed handler without a NULL check
  (`pexpert/i386/pe_interrupt.c:52-71`); `PE_install_interrupt_handler` ignores `source`
  and fills that one slot (`pe_interrupt.c:74-90`). VERIFIED.
- `IOCPUInterruptController::handleInterrupt(refCon, nub, source)` indexes
  `vectors[source]` with no bound check (`IOCPU.cpp:790-806`), and `numSources` is the CPU
  count (S9). With `source = (cnum << 8) | vector` that is an out-of-bounds read for every
  external vector. **So the x86_64 CPU interrupt controller must override
  `handleInterrupt`** and decode the CPU number and vector. VERIFIED (both halves);
  that Apple's closed controller does the same is not relevant here.
- `lapic_interrupt` returns 0 without an EOI for vectors below its base (0xD0)
  (`osfmk/i386/lapic_native.c:889-901`, `lapic.h:215`); a handled external vector needs
  `lapic_end_of_interrupt()` (exported, `config/Private.x86_64.exports:32`). VERIFIED.
- A kext cannot call `PE_install_interrupt_handler` (no export, critic's check 6) and does
  not need to: the kernel's `IOCPUInterruptController::enableCPUInterrupt` calls it
  through `ml_install_interrupt_handler` (S13). VERIFIED.

### 2.5 x86_64 power management without a PM kext

`pmDispatch` is set only by `pmKextRegister` (`osfmk/i386/pmCPU.c:964-1010`, exported
`config/Unsupported.x86_64.exports:20`); `pmInitDone` is set only by `pmInitComplete`
(`pmCPU.c:302-311`), which is handed to the PM kext as a callback. With no PM kext both
stay unset, and every path has a fallback (VERIFIED):

- `machine_idle`: `pal_hlt()` then `pal_cli()` ("If no power management, re-enable
  interrupts and halt", `pmCPU.c:162-176`).
- `pmCPUHalt`: `wbinvd`, `pal_stop_cpu` (`pmCPU.c:237-290`).
- `pmCPUGetDeadline`/`pmCPUSetDeadline`/`pmCPUDeadline` pass the deadline through
  (`pmCPU.c:386-430`); `machine_choose_processor` returns the preferred processor
  (`pmCPU.c:706-716`).

Decision: no CPU PM kext (ADR-P4). Idle is `hlt`, which QEMU TCG implements.

### 2.6 CPU count agreement (x86_64)

The kernel counts enabled MADT processor entries of type 0 only
(`acpi.c:710-760`, `APIC_PROCESSOR`), sizes per-CPU memory from that count
(`mp_desc.c:539-561`) and caps `ml_early_cpu_max_number` by it
(`machine_routines.c:822-831`). Our platform expert must therefore register the same set
and pass the same count to `initCPUInterruptController`. VERIFIED (kernel side).
Consequence: x2APIC-only MADT entries (type 9) are not counted by the kernel; the platform
expert registers type-9 entries only if the kernel's count covers them, otherwise it logs
and skips them (INFERENCE that QEMU q35 emits type 0 for APIC IDs < 255; experiment E7).

### 2.7 What a kext can link (x86_64 and arm64)

| Symbol or class | Export list | KPI bundle | Kind |
|---|---|---|---|
| `IOPlatformExpert`, `IODTPlatformExpert`, `IOCPU`, `IOCPUInterruptController` (all members, vtables) | `config/Private.exports:4-19` | `com.apple.kpi.private` | VERIFIED |
| `IOPlatformExpertDevice` metaclass | `config/Private.exports:99-101` | private | VERIFIED |
| `IORTC` | `config/Unsupported.exports:29-60`; `Unsupported.x86_64.exports:31-32` | `com.apple.kpi.unsupported` | VERIFIED |
| `_ml_processor_register` | `config/Unsupported.exports:154` | unsupported | VERIFIED |
| `_ml_get_apicid`, `_PE_state`, `_gPEEFISystemTable`, `_gPEEFIRuntimeServices` | `config/Unsupported.x86_64.exports:3-4,13,29` | unsupported | VERIFIED |
| `_lapic_end_of_interrupt`, `_pal_efi_call_in_64bit_mode` | `config/Private.x86_64.exports:32,50` | private | VERIFIED |
| `IOMemoryDescriptor::withPhysicalAddress(u64,u64,u32)` | `config/IOKit.x86_64.exports:122`, `IOKit.arm64.exports:119` | `com.apple.kpi.iokit` | VERIFIED |
| `IOService::publishResource` | `config/IOKit.exports:1501-1502` | iokit | VERIFIED |
| `IOInterruptController::sendIPI`, `IOPMGR` | `config/IOKit.exports:1147,1411-1414` | iokit | VERIFIED |
| `PE_install_interrupt_handler`, `ml_set_max_cpus`, `acpi_find_table`, `efi_get_rsdp_physaddr` | none | not linkable | VERIFIED (grep of `config/*.exports`) |
| `inb`/`outb` | inline in `EXTERNAL_HEADERS/architecture/i386/pio.h` | header only | VERIFIED (file exists; kext header path in 7.2) |

### 2.8 Time and NVRAM

- `IORTC` (abstract) requires `getGMTTimeOfDay`, `setGMTTimeOfDay`, `setAlarmEnable`;
  `getUTCTimeOfDay` defaults to `getGMTTimeOfDay` with 0 ns
  (`iokit/IOKit/rtc/IORTCController.h:49-80`, `iokit/Kernel/IORTC.cpp:33-62`). VERIFIED.
- Nothing in xnu connects `IORTC` to the platform expert: `IOPlatformExpert::getGMTTimeOfDay`
  returns 0. The platform expert must override `getUTCTimeOfDay`/`setUTCTimeOfDay` and
  forward to the RTC it finds in the `IORTC` resource. VERIFIED (`IOPlatformExpert.cpp:394-404,494-504`).
- x86: `registerNVRAMController` publishes `IONVRAM` and, on x86, the platform UUID
  (`publishPlatformUUIDAndSerial`, `IOPlatformExpert.cpp:1453-1475,1491-1541`); x86 NVRAM
  in Apple's design is an `IODTNVRAM` subclass that takes over (`x86Device`,
  `iokit/Kernel/IONVRAM.cpp:1413-1455`); `IONVRAMController` is compiled only on arm64
  (`iokit/conf/files.arm64:1`). `IOBSDGetPlatformUUID` callers pass a timeout
  (`IOKitBSDInit.cpp:1104-1121`, `bsd/kern/sys_generic.c:2232`), so no UUID before NVRAM is
  not a hang. VERIFIED.

### 2.9 arm64 (VIRTBOARD, `USE_APPLEARMSMP`)

| # | What happens | Where | Kind |
|---|---|---|---|
| M1 | IOKit matching starts only after lockdown (`PE_lockdown_iokit` → `StartIOKitMatching`). | `pexpert/arm/pe_init.c:409-425` | VERIFIED |
| M2 | `cpu_boot_thread` waits (no bound) for an `IOPlatformExpert`, creates `PassthruInterruptController`, waits (semaphore, no bound) for a child controller to `registerInterrupt` on it, then `ml_set_max_cpus(max_cpu_id + 1)`, then waits (no bound) for an `IOPMGR`. | `iokit/Kernel/arm/AppleARMSMP.cpp:152-170`; `PassthruInterruptController.cpp:82-107` | VERIFIED |
| M3 | Per CPU: `gPMGR->initCPUIdle`, `ml_processor_register`, then `register_aic_handlers`: waits (no bound) for an `IOPlatformDevice` with `device_type = "cpu"` and `reg` = the CPU's physical id; panics if it has no `IOInterruptSpecifiers`; with exactly 3 specifiers registers IPI handlers on specifiers 0 and 2 and sets `aic_ipis = true` (no `HAS_IPI`); with `pmi_handler` and more than one specifier registers the PMI on 1. | `AppleARMSMP.cpp:85-150` | VERIFIED |
| M4 | `PE_cpu_machine_init` sends the CPU a first IPI through `PE_cpu_signal`; with `aic_ipis` false that is `ml_cpu_signal`, which panics `Platform does not support ACC Fast IPI` without `HAS_IPI`. With `aic_ipis` true it is `gAIC->sendIPI(cpu_id, deferred)` where `gAIC` is the child's `target`. The boot CPU then waits for the IPI to arrive. | `AppleARMSMP.cpp:288-329`; `osfmk/arm64/machine_routines.c:257-264`; `PassthruInterruptController.cpp:99-107` | VERIFIED |
| M5 | External interrupts reach the child through `PE_handle_ext_interrupt` → `gCPUIC->externalInterrupt()`. | `AppleARMSMP.cpp:400-404` | VERIFIED |
| M6 | The pattern for a primary controller: `getPlatform()->setCPUInterruptProperties(provider)`, `provider->registerInterrupt(0, this, handler, 0)`, `provider->enableInterrupt(0)`. | `iokit/Examples/drvGenericInterruptController/GenericInterruptController.cpp:86-94` | VERIFIED |
| M7 | `IOPMGR` pure virtuals: `disableCPUCore`, `enableCPUCluster`, `disableCPUCluster`, `initCPUIdle`, `enterCPUIdle`, `exitCPUIdle`, `updateCPUIdle`; `enableCPUCore(cpu, entry_pa)` is virtual. | `iokit/IOKit/IOPMGR.h:57-134` | VERIFIED |
| M8 | `IOKitInitializeTime` waits only for `IORTC` on arm64 (S15). | `IOStartIOKit.cpp:79-85` | VERIFIED |

Consequence (resolves the open question in design-arm64-board 4.6, "whether all three are
needed before T0 with `-smp 1` is unknown"): the platform expert, the GIC child controller
and the `IOPMGR` are all required even with one CPU, and every CPU node needs three
interrupt specifiers whose controller is the GIC driver. VERIFIED chain M2-M4.

### 2.10 Header root for kexts (experiment)

`pk.cpp` (an `IODTPlatformExpert`, an `IOCPUInterruptController` and an `IORTC` subclass
using `inb`/`outb`) compiled with stage-1 clang `--target=x86_64-apple-macos26.5 -mkernel
-fapple-kext -nostdinc -DKERNEL` against `.scratch/xnu-make/w2d-cx-04-probe/x86_64-graphyx/xnu/obj/EXPORT_HDRS/*`
plus `Kernel/xnu/EXTERNAL_HEADERS`:

- without `-DKERNEL_PRIVATE`: `IOKit/IOCPU.h:68: unknown type name 'ipi_handler_t'`
  (the typedef is under `KERNEL_PRIVATE`, `osfmk/i386/machine_routines.h:220-226`);
- with `-DKERNEL_PRIVATE -DDRIVER_PRIVATE`: `osfmk/kern/task.h:1572: unknown type name
  'task_suspend_stats_t'` (the export tree is xnu's internal one).

VERIFIED (exit status 1 both times). And `IOCPU.h`, `IOPMGR.h` are installed only into
`Kernel.framework/PrivateHeaders` (`iokit/IOKit/Makefile:30-40`; directories
`makedefs/MakeInc.def:1416-1418`). VERIFIED. So the kexts compile against the
`Kernel.framework` that xnu's `installhdrs` writes, `Headers` and `PrivateHeaders`, with
`-DKERNEL -DKERNEL_PRIVATE` (INFERENCE; experiment E2 confirms it).

---

## 3. What exists today

| Item | State | Kind |
|---|---|---|
| `Kernel/Extensions/` | `dir` in `Tools/ci/layout.txt:44`; only `README.md` ("Nothing here yet"; links a non-existent `../patches/`). | VERIFIED |
| `Boot/loader/main.c:340-353` | x86 tree: root `compatible = "graphyx,vm"`; `/cpus/cpu@0` with `reg 0`, `device_type "cpu"`. | VERIFIED (in flux) |
| `Boot/loader/main.c:451-475` | `/efi/configuration-table/<GUID>` nodes with `guid`, `table` (u64, firmware physical address) and `alias` (`ACPI_20`, `ACPI`, `SMBIOS`, `SMBIOS3`); `/efi/platform`; no `/options`. | VERIFIED (in flux) |
| `Boot/loader/acpi.c` | finds RSDP (v2 then v1 GUID), checks signature and checksums, parses MCFG. | VERIFIED (read 1-130) |
| Kernel-collection design | Builder, loader mapping, test-kext ladder L1-L5; L6 = "platform kexts (boot-path X8)". Kext build helper planned at `Tests/boot/kc/build-kext.sh`. | VERIFIED (document) |
| VIRTBOARD board design | ADT layout (`design-arm64-board.md:396-405`): root `graphyx,virtboard`, `/cpus/cpu0` with `interrupts`/`interrupt-parent`, `/arm-io/gic` (`arm,gic-v3`), `/arm-io/psci`; no RTC node, no `/options`. D-9 names `VirtualBoardPlatform`, `GICv3`, `VirtualBoardPMGR`. | VERIFIED (document) |
| forge `kind = "kext"` | `Tools/forge/src/ninja.rs:8-20,510-526` lays out a bundle and links with `ld64 -kext`; it has no kernel header root and ADR-50 freezes new schema. | VERIFIED |
| Precedent for a kernel-side component forge does not build | `Manifests/libfirehose_kernel/manifest.toml`: `state = "incomplete"`, `sources = []`, a `build.sh` that `Kernel/make.sh` runs against the kernel build's headers. | VERIFIED |

---

## 4. Architecture and component breakdown

```
 Loader (Boot/loader)                     xnu
  DT: root compatible, /efi/config-table   i386_init: MADT count (S2)
      /options, (arm64) /cpus, /arm-io     PE_init_iokit -> matching
                 |                                   |
                 v                                   v
  ACPIPlatformExpert (IODTPlatformExpert)  <- matches IOPlatformExpertDevice "ACPI"
    reads RSDP -> XSDT -> MADT, FADT
    masks 8259 PICs (MADT PCAT_COMPAT)
    new ACPICPUInterruptController
        initCPUInterruptController(n)  ---> ml_set_max_cpus(n)         [ends S10]
        registerCPUInterruptController ---> "IOPlatformInterruptController"
    nubs: cpu@<apic> x n  (ACPI0007)  ---> ACPICPU (IOCPU)
                                              ml_processor_register(..., FALSE)
          rtc (PNP0B00)               ---> ACPIRTC (IORTC) -> publishResource("IORTC")
    when n CPUs registered: start phase   ml_processor_register(..., TRUE) in cpu order
                                              -> processor_boot -> initCPU -> enableCPUInterrupt
    getUTCTimeOfDay -> IORTC
```

| Component | Directory | Classes (all `org.graphyx.driver.*` bundles) |
|---|---|---|
| x86_64 platform kext | `Kernel/Extensions/ACPIPlatform/` (comp) | `ACPIPlatformExpert`, `ACPICPUInterruptController`, `ACPICPU`, `ACPIRTC`; C table reader `acpi_tables.c`; C calendar code `cmos_time.c` |
| arm64 platform kext | `Kernel/Extensions/VirtualBoardPlatform/` (comp) | `VirtualBoardPlatformExpert`, `GICv3`, `VirtualBoardPMGR`, `PL031RTC` |
| Manifests | `Manifests/ACPIPlatform/manifest.toml`, `Manifests/VirtualBoardPlatform/manifest.toml` | `kind = "kext"`, `layer = "kernel"`, `license = "BSD-2-Clause"`, `state = "incomplete"` with the libfirehose comment ("forge carries it but does not build it; `Kernel/make.sh` builds it") |
| Kext build script | `Kernel/kext.sh` (file in the `dir` `Kernel`, beside `make.sh`; no make) | compile, link, bundle, used by `Kernel/make.sh` and by `Tests/boot/kc` |
| Host unit tests | `Tests/host/acpi-tables/` (`part` subtree) | synthesized tables, no binary fixtures |
| Boot tests | `Tests/boot/platform/` (`part`) | `run.sh`, `test.toml` kind `qemu` |
| Documents | `Docs/DECISIONS.md` (ADR-P1..P9), `Docs/STATUS.md` (new GAPs), `Docs/DESIGN.md` 3.2, `Kernel/Extensions/README.md`, each kext's `README.md` | — |

Layout changes (one commit, both files, `layout.txt:23-26` rule):

- `Tools/ci/layout.txt`: add `comp  Kernel/Extensions/ACPIPlatform` and
  `comp  Kernel/Extensions/VirtualBoardPlatform` under `dir Kernel/Extensions`.
- `Docs/DESIGN.md` 3.2, the `Extensions/` line becomes
  `└── Extensions/               our IOKit drivers (platform, storage, net, GPU, input)` with a
  child line `│       ACPIPlatform/  VirtualBoardPlatform/   platform expert, CPU, interrupt, RTC`
  (the gate matches basenames as substrings, `check-layout.sh:241-264`).
- `Tools/ci/gates.sh`: add `Kernel/kext.sh` to the shellcheck glob (repo-rules 2.4).
- `Kernel/Extensions/README.md`: replace "Nothing here yet", fix the stale `../patches/` link.

Each `comp` directory holds our own sources (ADR-71: "our own `src/` and `include/`"):

```
Kernel/Extensions/ACPIPlatform/
  README.md  Info.plist  include/acpi_tables.h  include/cmos_time.h
  src/acpi_tables.c  src/cmos_time.c  src/kmod_info.c
  src/ACPIPlatformExpert.{h,cpp}  src/ACPICPUInterruptController.{h,cpp}
  src/ACPICPU.{h,cpp}  src/ACPIRTC.{h,cpp}
Kernel/Extensions/VirtualBoardPlatform/
  README.md  Info.plist  src/kmod_info.c  src/VirtualBoardPlatformExpert.{h,cpp}
  src/GICv3.{h,cpp}  src/VirtualBoardPMGR.{h,cpp}  src/PL031RTC.{h,cpp}
```

---

## 5. Data structures and interfaces

### 5.1 Personalities (`ACPIPlatform/Info.plist`, XML)

```
CFBundleIdentifier        org.graphyx.driver.ACPIPlatform
CFBundleExecutable        ACPIPlatform
OSBundleRequired          Root
OSBundleLibraries         com.apple.kpi.iokit 8.0.0, com.apple.kpi.libkern 8.0.0,
                          com.apple.kpi.mach 8.0.0, com.apple.kpi.private 8.0.0,
                          com.apple.kpi.unsupported 8.0.0
IOKitPersonalities
  ACPIPlatformExpert  IOClass ACPIPlatformExpert, IOProviderClass IOPlatformExpertDevice,
                      IONameMatch "ACPI", IOProbeScore 10000
  ACPICPU             IOClass ACPICPU, IOProviderClass IOPlatformDevice,
                      IONameMatch "ACPI0007"
  ACPIRTC             IOClass ACPIRTC, IOProviderClass IOPlatformDevice,
                      IONameMatch "PNP0B00"
```

Requested versions 8.0.0 satisfy every compatible version in D5 and are below the kernel
version (INFERENCE from the version rule quoted in design-kernel-collection 2.4).
`ACPI0007` (processor device) and `PNP0B00` (AT RTC) are the ACPI identifiers of those
devices, used as `compatible` strings on nubs we create (INFERENCE that IONameMatch on a
non-device-tree nub goes through `IODTPlatformExpert::compareNubName` and its
`compatible` OSData; experiment E4).

`VirtualBoardPlatform/Info.plist` is the same shape with `VirtualBoardPlatformExpert` (`IONameMatch
"graphyx,virtboard"`, score 10000), `GICv3` (`IOProviderClass IOPlatformDevice`, `IONameMatch
"arm,gic-v3"`), `VirtualBoardPMGR` (matches the `/arm-io/psci` nub, `IONameMatch "arm,psci-1.0"`),
`PL031RTC` (`IONameMatch "arm,pl031"`).

### 5.2 Table reader (pure C, no kernel headers, host-testable)

```c
/* include/acpi_tables.h */
struct acpi_view { const uint8_t *base; uint64_t phys; uint32_t len; };
typedef int (*acpi_map_fn)(void *ctx, uint64_t phys, uint32_t len, struct acpi_view *out);

struct acpi_cpu   { uint32_t apic_id; uint32_t uid; uint8_t x2apic; };
struct acpi_ioapic{ uint8_t id; uint32_t addr; uint32_t gsi_base; };
struct acpi_platform {
    uint32_t lapic_addr;  uint32_t madt_flags;           /* bit 0 PCAT_COMPAT */
    uint32_t ncpus;       struct acpi_cpu cpus[ACPI_MAX_CPUS];
    uint32_t nioapics;    struct acpi_ioapic ioapics[ACPI_MAX_IOAPICS];
    uint16_t boot_arch;   uint8_t century;               /* FADT IAPC_BOOT_ARCH, CENTURY */
    uint32_t fadt_flags;  struct acpi_gas reset_reg; uint8_t reset_value;
};
int acpi_parse(uint64_t rsdp_phys, acpi_map_fn map, void *ctx, struct acpi_platform *out);
```

Rules (INFERENCE from the ACPI 6.x specification; each one has a host test):
RSDP revision >= 2, 20-byte and full checksums, XSDT preferred over RSDT; every table's
checksum checked, length bounded by its map; MADT entries walked by their `length`, a
zero length is an error; type 0 counted only if `flags & 1` (enabled), type 9 recorded with
`x2apic = 1`; FADT fields read only when the table is long enough to hold them (ACPI 1.0
FADTs are 116 bytes). `acpi_parse` returns a negative errno-style code and never a partial
`out`. The kext's `map` callback wraps `IOMemoryDescriptor::withPhysicalAddress(...)->map()`.

### 5.3 `ACPIPlatformExpert` (x86_64)

```c++
class ACPIPlatformExpert : public IODTPlatformExpert {
    OSDeclareDefaultStructors(ACPIPlatformExpert);
    struct acpi_platform        _acpi;
    ACPICPUInterruptController *_cpuIC;
    IOLock                     *_cpuLock;
    OSArray                    *_cpus;          // ACPICPU, index = MADT order
    uint32_t                    _registered;    // CPUs that finished phase 1
    IORTC                      *_rtc;           // from the IORTC resource
public:
    IOService *probe(IOService *provider, SInt32 *score) override;  // super + RSDP present
    bool start(IOService *provider) override;
    bool configure(IOService *provider) override;  // super, then CPU and RTC nubs
    const char *deleteList(void) override;         // "('cpus')"
    const char *excludeList(void) override;        // "('chosen', 'options', 'efi', 'memory-map')"
    void getUTCTimeOfDay(clock_sec_t *, clock_nsec_t *) override;
    void setUTCTimeOfDay(clock_sec_t, clock_nsec_t) override;
    int  haltRestart(unsigned int type) override;  // FADT reset register (P9)
    void cpuRegistered(ACPICPU *cpu);              // phase-1 rendezvous, called by ACPICPU
};
```

Device-tree properties it reads (VERIFIED written by the loader, `main.c:451-475`):
`/efi/configuration-table/8868E871-E4F1-11D3-BC22-0080C73C8881` `table` (u64 RSDP physical
address), falling back to `EB9D2D30-...` (ACPI 1.0). Properties it writes on nubs: CPU nub
`name "cpu"`, `compatible "ACPI0007"`, `device_type "cpu"`, `reg` = APIC ID (u32),
`acpi-uid`, `boot-cpu` (empty data on the BSP); RTC nub `name "rtc"`, `compatible "PNP0B00"`,
`io-base 0x70` (u16), `century-index` (u8, 0 = none).

### 5.4 `ACPICPUInterruptController`, `ACPICPU`, `ACPIRTC`

```c++
class ACPICPUInterruptController : public IOCPUInterruptController {
    uint64_t _stray[256];                   // per vector, external vectors with no handler
public:
    IOReturn handleInterrupt(void *refCon, IOService *nub, int source) override;
};
class ACPICPU : public IOCPU {
    uint32_t _apicID; bool _boot; ACPIPlatformExpert *_pe;
public:
    bool start(IOService *provider) override;          // IOCPU::start, phase 1, rendezvous
    void initCPU(bool boot) override;                  // enableCPUInterrupt(this), state Running
    void quiesceCPU(void) override;                    // panics: sleep unsupported (GAP)
    kern_return_t startCPU(vm_offset_t, vm_offset_t) override; // KERN_NOT_SUPPORTED: xnu starts APs (S11)
    void haltCPU(void) override;                       // panics: sleep unsupported (GAP)
    const OSSymbol *getCPUName(void) override;         // "Primary<n>"
    kern_return_t startPhase2(void);                   // ml_processor_register(..., TRUE)
};
class ACPIRTC : public IORTC {
public:
    bool start(IOService *provider) override;          // probe the clock, publishResource("IORTC", this)
    long getGMTTimeOfDay(void) override;
    void setGMTTimeOfDay(long secs) override;
    void setAlarmEnable(IOOptionBits message) override;
};
```

`cmos_time.c` (pure C): `int cmos_decode(const uint8_t regs[14], uint8_t century, int64_t *secs)`
(status B bit 2 = binary, bit 1 = 24 h, hour bit 7 = PM; century byte or 20xx; validates
ranges) and `cmos_encode(int64_t secs, uint8_t status_b, uint8_t *regs, uint8_t *century)`.

### 5.5 arm64 classes

```c++
class VirtualBoardPlatformExpert : public IODTPlatformExpert { /* deleteList "()",
    excludeList "('chosen', 'options', 'memory-map', 'defaults')", UTC forwarding */ };
class GICv3 : public IOInterruptController {
    // GICD/GICR from the nub's "reg" (IODTResolveAddressing through getNubResources)
    IOReturn registerInterrupt(IOService *, int, void *, IOInterruptHandler, void *) override;
    IOReturn getInterruptType(IOService *, int, int *) override;
    IOReturn enableInterrupt(IOService *, int) override;
    IOReturn disableInterrupt(IOService *, int) override;
    IOReturn handleInterrupt(void *, IOService *, int) override; // ICC_IAR1_EL1 .. ICC_EOIR1_EL1
    void sendIPI(unsigned int cpu_id, bool deferred) override;   // ICC_SGI1R_EL1
    void cancelDeferredIPI(unsigned int cpu_id) override;
};
class VirtualBoardPMGR : public IOPMGR { /* enableCPUCore(cpu, pa) = PSCI CPU_ON;
    disableCPUCore = PSCI CPU_OFF; clusters: one always-on cluster;
    initCPUIdle/enter/exit/update: no deeper idle state than WFI, timeouts unchanged */ };
class PL031RTC : public IORTC { /* RTCDR read, RTCLR write, RTCIMSC alarm mask */ };
```

The interrupt specifier convention of `GICv3` (the cells of a nub's `interrupts`):
one u32 per interrupt, INTID (SGI 0-15, PPI 16-31, SPI 32+). CPU nodes carry exactly three:
`<SGI 0, PPI 23 (PMU), SGI 1>` for IPI, PMI, deferred IPI (M3). INFERENCE for the PMU PPI
number on QEMU `virt` (experiment A-E2).

### 5.6 Interface requirements on other lanes

| To | Requirement | Why |
|---|---|---|
| Loader, x86_64 | Root `compatible` = `"ACPI"` followed by `"graphyx,vm"` when the ACPI 2.0 (or 1.0) RSDP is in the configuration table. | personality match (5.1, ADR-P9) |
| Loader, x86_64 | Stop writing `/cpus/cpu@0` (`main.c:348-353`); the MADT is the CPU list (ADR-P2). Until then `deleteList` removes it. | one source of truth |
| Loader, both | An empty `/options` node. | `processTopLevel` asserts `gIOOptionsEntry` on DEVELOPMENT (S6); arm64 T0 kernel is DEVELOPMENT (board D-6) |
| Loader, x86_64 | The EFI system table and configuration table must be readable where `efi_get_cfgtbl_by_guid` looks (physmap of the low bits of `efiSystemTable` and of `ConfigurationTable`, `model_dep.c:1809-1880`). | S2: otherwise panic before IOKit (risk R1) |
| Loader, arm64 (board 4.3 table) | `/cpus/cpuN`: `interrupts` = 3 cells as in 5.5, `interrupt-parent` = GIC `AAPL,phandle`; `/arm-io/gic`: `interrupt-controller`, `AAPL,phandle`; new `/arm-io/rtc` (`compatible "arm,pl031"`, `reg`, `interrupts`); `/arm-io/psci` `compatible "arm,psci-1.0"`, `method`. | M3, M6, 6.8 |
| Kernel-collection builder | Accept `com.apple.kpi.private` from `org.graphyx.*` bundles (D4); include both kexts when asked; `OSBundleRequired Root`. | D3, D4 |
| Kernel-collection lane | Use `Kernel/kext.sh` instead of a second helper under `Tests/boot/kc/` (7.1). | one compile path |

---

## 6. Behaviour

### 6.1 `ACPIPlatformExpert::probe` and `start`

1. `probe`: `super::probe` (name match), then look up the RSDP property; no RSDP → return
   NULL with `IOLog("ACPIPlatform: no ACPI RSDP in /efi/configuration-table")`. The kernel
   then falls back to `IOPanicPlatform` (D2): a missing ACPI description is a fatal,
   clearly named stop, not a silent boot.
2. `start`: `acpi_parse`; on error log the code and return false (same fallback).
   Log one line: `ACPIPlatform: RSDP 0x%llx rev %u, MADT cpus=%u ioapics=%u, FADT boot_arch=0x%x century=%u`.
3. If MADT `PCAT_COMPAT` is set, mask both 8259s (`outb(0x21, 0xff)`, `outb(0xa1, 0xff)`):
   the local APIC is the interrupt path, and a legacy PIC left unmasked by firmware would
   deliver vectors nobody owns (INFERENCE about OVMF's exit state; R7).
4. Count CPUs. The kernel's own count (`max_cpus_from_firmware`) is not exported, so the
   expert applies the same rule as `acpi.c:710-760` (type-0 entries with the enabled bit)
   and logs `ACPIPlatform: %u CPUs (MADT type 0 enabled)`; type-9 entries are logged and
   skipped (2.6). Both counts come from the same table, so they agree (INFERENCE; B6 checks
   it under `-smp 4`).
5. Create `_cpuIC = new ACPICPUInterruptController` and call
   `initCPUInterruptController(ncpus)` (→ `ml_set_max_cpus`, S9); failure → return false.
6. `super::start(provider)` → `IOPlatformExpert::start` (S5, `setPlatform`) → our
   `configure`: first `_cpuIC->registerCPUInterruptController()` (it needs `getPlatform()`
   and `gIOInterruptControllers`, both set by S5), then `super::configure` →
   `processTopLevel` (deletes `/cpus`, publishes the NVRAM entry if `/options` exists), then
   the CPU nubs (BSP first, then MADT order) and, unless FADT `IAPC_BOOT_ARCH` bit 5 ("CMOS
   RTC not present") is set, the RTC nub; each nub `attach(this)` + `registerService()`.
7. Arm a 10 s `IOTimerEventSource`: if fewer than `ncpus` CPUs have finished phase 1, log
   `ACPIPlatform: waiting for CPU drivers (%u of %u registered)` every 10 s. This turns the
   unbounded `ml_wait_max_cpus` stall of a broken collection into a named log line (the
   wait itself is ended by step 5, not by this timer).

Order note: `ml_set_max_cpus` (step 5) must precede the first phase-2 registration (S8),
and the controller must be registered (step 6, start of `configure`) before any CPU nub
exists, because `ACPICPU` looks it up. `initCPUInterruptController` needs only `IOLockAlloc`
and `zalloc_permanent` (`IOCPU.cpp:605-635`), so it can run before `super::start`;
`registerCPUInterruptController` needs the platform set (`IOCPU.cpp:637-645`), so it runs
after S5. VERIFIED dependencies; the ordering is the design.

### 6.2 `ACPICPU` (two-phase registration)

1. `start`: `IOCPU::start`; read `reg` (APIC ID) and `boot-cpu`; `ml_processor_register(this,
   apic, &machProcessor, boot, FALSE)`; set state `Uninitalized` (sic, xnu's spelling); call
   `_pe->cpuRegistered(this)`.
2. `ACPIPlatformExpert::cpuRegistered`: under `_cpuLock`, count; when the count reaches
   `ncpus`, run phase 2 on the platform expert's thread: sort `_cpus` with the BSP first and
   the rest by ascending APIC ID (xnu's numbering rule, S7), and call
   `startPhase2()` on each in that order. `startPhase2` calls `ml_processor_register(this,
   apic, &machProcessor, boot, TRUE)`; for the BSP this boots processor 0 → `initCPU(true)`
   on the same thread (S11).
3. Phase 2 must start on CPU 0 (`cpu_topology_sort` asserts it, S7). Before APs run only
   the BSP executes, so any IOKit thread is on CPU 0 (INFERENCE: APs start only inside
   phase 2, `cpu.c:118-145`).
4. `initCPU(boot)`: `_cpuIC->enableCPUInterrupt(this)`; `setCPUState(kIOCPUStateRunning)`;
   log `ACPICPU: cpu %u apic %u up`.
5. `quiesceCPU`/`haltCPU` are reached only by system sleep (`IOCPUSleepKernel`,
   `IOCPU.cpp:257-333`); sleep is a non-goal, so they panic with
   `ACPICPU: system sleep is not supported` (a loud refusal, not a silent success; GAP).
   `startCPU` returns `KERN_NOT_SUPPORTED` because x86 xnu never calls it (S11).

### 6.3 `ACPICPUInterruptController::handleInterrupt`

`source` is `(cpu << 8) | vector` or a bare CMCI vector (2.4). Vectors below
`LAPIC_DEFAULT_INTERRUPT_BASE` with a registered device handler (none before the I/O APIC
step) are dispatched; any other vector increments `_stray[vector]`, logs the first
occurrence per vector (`ACPICPU: stray vector 0x%x on cpu %u`), and sends
`lapic_end_of_interrupt()`. Returns `kIOReturnSuccess` only for a dispatched vector,
`kIOReturnInvalid` for a stray (the return value is ignored by `PE_incoming_interrupt`;
the counters are published as a property `IOInterruptStrays`).

### 6.4 `ACPIRTC`

1. `start`: read registers 0x0A (wait while UIP), 0x0B, then the time registers twice
   until two consecutive reads agree (the standard update-safe read); `cmos_decode`; a
   decode error (out-of-range field) fails `start` with a log line, so no wrong time is ever
   published; success → `publishResource("IORTC", this)` and log
   `ACPIRTC: %04d-%02d-%02dT%02d:%02d:%02dZ`.
2. `getGMTTimeOfDay`: the same read under an `IOSimpleLock` with interrupts off.
3. `setGMTTimeOfDay`: set status B `SET`, write `cmos_encode` output, clear `SET`.
4. `setAlarmEnable`: the CMOS alarm interrupt needs IRQ 8 routed through the I/O APIC,
   which does not exist yet; the method clears `AIE` for 0 and, for non-zero, logs once
   `ACPIRTC: alarm interrupts need the I/O APIC (GAP)` and leaves `AIE` clear. The
   method is `void`, so the log line is its only way to refuse; this is recorded as a GAP.
5. The platform expert's `getUTCTimeOfDay` finds the RTC with
   `getResourceService()->copyProperty("IORTC")` (non-blocking) and forwards; with no RTC
   it returns 0, which is also what xnu does (S15).

### 6.5 Restart (`haltRestart`, step P9)

`kPERestartCPU`: if FADT flags bit 10 (`RESET_REG_SUP`) and the reset register is in
system I/O space, write `reset_value` to it (q35: 0xCF9, INFERENCE); otherwise return -1.
`kPEHaltCPU`: needs `_S5` from AML: return -1 (unsupported) and log; no guessed `SLP_TYP`.
Everything else goes to `super::haltRestart`.

### 6.6 NVRAM (after T0, step P10)

x86_64: an `IODTNVRAM` subclass in the x86 takeover mode (`IONVRAM.cpp:1413-1455`) whose
store is the EFI variable service, called through `gPEEFIRuntimeServices` with
`pal_efi_call_in_64bit_mode` (2.7), using Apple's NVRAM GUIDs so `nvram(8)` behaves
(archived S06). It registers with `registerNVRAMController`, which publishes `IONVRAM` and
the platform UUID (2.8). The loader's runtime window is already shown to answer
`GetVariable` (`loader.md` 2.3, `CHECK get-variable status=0`). QEMU needs a writable
`OVMF_VARS` pflash for persistence (R10). Not designed further here; it gets its own
design note before P10.

### 6.7 arm64 behaviour

- `VirtualBoardPlatformExpert`: as 6.1 steps 1, 6 (no ACPI); nubs from the ADT; UTC forwarding.
- `GICv3::start`: map GICD and GICR; disable the distributor, set every SPI to group 1,
  priority 0xa0, target the boot CPU's affinity; wake this CPU's redistributor
  (`GICR_WAKER`); enable group 1 (`ICC_IGRPEN1_EL1`, `ICC_PMR_EL1 = 0xf0`); then M6:
  `getPlatform()->setCPUInterruptProperties(provider)` (waits for the passthrough, 2.3),
  `provider->registerInterrupt(0, this, handler, 0)`, `enableInterrupt(0)`, and
  `getPlatform()->registerInterruptController(name, this)` for the GIC's own name so CPU
  and device nubs resolve their `interrupt-parent`. INFERENCE for the register sequence
  (GICv3 architecture), each step logged.
- `sendIPI(cpu, deferred)`: SGI 0 (immediate) or SGI 1 (deferred, delivered immediately:
  QEMU has no deferral hardware; the semantics are "at the latest after the deferral",
  so immediate delivery is correct), `cancelDeferredIPI`: nothing pending to cancel because
  delivery was immediate. INFERENCE about xnu's tolerance of early delivery (experiment A-E3).
- `VirtualBoardPMGR`: `enableCPUCore(cpu, pa)` = PSCI `CPU_ON(mpidr, pa, 0)` over `hvc` or `smc`
  per `/arm-io/psci method`; error codes logged and turned into a panic naming the CPU
  (a CPU that fails to start is a boot failure). `disableCPUCore` = PSCI `CPU_OFF` (runs on
  the target CPU). One cluster, never powered down.
- `PL031RTC`: `getGMTTimeOfDay` = `RTCDR`; `setGMTTimeOfDay` = `RTCLR`; `setAlarmEnable`
  = `RTCMR` + `RTCIMSC` (the GIC routes its SPI).

---

## 7. Build integration

### 7.1 How a kext is built

`Kernel/kext.sh --arch <x86_64|arm64> --kernel-framework <dir> --src <comp dir>
--plist <Info.plist> --out <run>/kexts/<Name>.kext` (bash, linted, no make, no denied host
tools: it calls stage-1 `clang`/`clang++` and the Apple ld64 path from
`Tools/toolchain/ld64.sh --print-bin`):

- Compile flags (INFERENCE, fixed by experiment E2): `--target=<arch>-apple-macos26.5
  -mkernel -fapple-kext -nostdinc -nostdinc++ -std=gnu++17 -fno-rtti -fno-exceptions
  -fno-builtin -fno-common -DKERNEL -DKERNEL_PRIVATE -DAPPLE -DNeXT
  -I<KF>/Headers -I<KF>/PrivateHeaders -isystem <clang resource dir>/include`;
  `-Wall -Wextra -Werror` as `Boot/build.sh` does for loader code.
- `kmod_info.c` with `KMOD_EXPLICIT_DECL(org.graphyx.driver.<Name>, "1.0.0", _start, _stop)`
  (`osfmk/mach/kmod.h:155`) plus xnu's `libkern/kmod/cplus_start.c`/`cplus_stop.c`
  compiled from the pristine tree (design-kernel-collection 9).
- Link: `ld64 -arch <arch> -kext -platform_version macos 26.5 26.5` (ADR-04); output
  `MH_KEXT_BUNDLE` with classic relocations only (design-kernel-collection 2.6).
- The host-testable C files (`acpi_tables.c`, `cmos_time.c`) include only `<stdint.h>`-class
  headers and a local `acpi_platform_cfg.h`, so the same source builds for the kext and for
  `Tests/host/acpi-tables`.

### 7.2 Where the headers come from

`Kernel/make.sh` (the only make user, repo-rules 0.3) gains an `installhdrs` pass into
`$run/$target/xnu/dst` and prints the `Kernel.framework` path; 2.10 shows the internal
`EXPORT_HDRS` tree cannot be used. `Kernel/make.sh` then runs `Kernel/kext.sh` for the
components of the target architecture after the kernel link, in the same run directory.

### 7.3 To the boot image

`forge kernelcache <kernel> <run>/kexts/ACPIPlatform.kext ... -o <run>/kernelcache`
(design-kernel-collection 9), then `Boot/image.sh --kernel <run>/kernelcache`. Nothing new
in the loader for kexts beyond what that design specifies.

### 7.4 CI

Host unit tests run in the gates job (they need only clang for the host). Kext builds need
Apple ld64 and the kernel headers, so they run in the job that links xnu; boot tests are
kind `qemu` in the `boot` job, which then needs the collection as an artifact or the ld64
cache entry (shared risk R7 of the kernel-collection design).

---

## 8. Test plan

### 8.1 Host unit tests (`Tests/host/acpi-tables/`, expect line `acpi-tables: N passed, 0 failed`)

Tables are synthesized in C at test time (no binary fixtures):

| Case | Expect |
|---|---|
| q35-like RSDP v2 + XSDT + MADT (1 LAPIC, 1 IOAPIC, 5 ISO, 1 LAPIC NMI) + FADT 6.x | `ncpus 1`, IOAPIC id/addr, century 0x32, reset reg 0xCF9 |
| 4 LAPICs, one disabled; one x2APIC entry | `ncpus 3`, x2APIC recorded and flagged |
| RSDT only (rev 0 RSDP) | parsed through RSDT |
| bad RSDP 20-byte checksum; bad extended checksum; bad MADT checksum | each returns its own error code, `out` untouched |
| MADT entry length 0; entry running past table end; table length past the map | error, no read beyond the map (run under ASan) |
| FADT 116 bytes (ACPI 1.0) | reset fields absent, `century` from offset 108 |
| `cmos_decode`: BCD/binary x 12h/24h x PM; century byte; out-of-range month | correct seconds; range error |
| `cmos_encode` round-trips 1970..2099 at 1-hour steps | identity |

### 8.2 Boot ladder (`Tests/boot/platform/`, QEMU q35 TCG, `-smp 1`, boot-args `serial=3 -v debug=0x14e kextlog=0xfff`)

Prerequisites: boot-path X1-X5 (banner), kernel-collection L1-L5.

| Step | Collection | Milestone (serial) | Negative check |
|---|---|---|---|
| B1 | kernel + pseudo-kexts (L3) | `Unable to find driver for this platform` | — (this is the baseline) |
| B2 | + `ACPIPlatform` with only the platform-expert personality (test build of the plist) | `ACPIPlatform: RSDP ... cpus=1`, no `Unable to find driver`, then `ACPIPlatform: waiting for CPU drivers (0 of 1 registered)` | loader built without the configuration-table node (test option): `ACPIPlatform: no ACPI RSDP` then `Unable to find driver` |
| B3 | full `ACPIPlatform` minus RTC | `ACPICPU: cpu 0 apic 0 up`; boot continues past `PE_lockdown_iokit`; `bsd_init` reaches the root search: `Still waiting for root device` (no ramdisk) after about 60 s (two 30 s waits) | none of the `waiting for CPU drivers` lines; `IOInterruptStrays` empty or each stray logged once |
| B4 | + RTC | `ACPIRTC: 2026-...Z` within a second of the host date; the gap before the root search drops by 30 s (harness compares line timestamps) | QEMU `-rtc base=1999-12-31T23:59:50`: driver prints `1999-12-31T23:59:5xZ`, proving the century byte is read rather than assumed 20xx |
| B5 | + mockfs, ramdisk, static T0 (boot-path X9-X11) | `BSD root: md0`, `t0: exit 42`, `initproc failed to start -- ... (exit status 42 )` | T0 replaced by `exit(41)`: harness fails on status 41 |
| B6 (P11) | `-smp 4` | four `ACPICPU: cpu N apic N up` lines | `cpus=1` boot-arg with `-smp 4`: one CPU up, three registered but not started (S8), no panic |

Every boot step is run three times; a step passes only if all three runs show the milestone.

### 8.3 arm64 ladder (`Tests/boot/platform/` with `--arch arm64`; prerequisites VIRTBOARD A1-A7)

| Step | Milestone (PL011) | Negative check |
|---|---|---|
| A-B1 | `VirtualBoardPlatformExpert` start line; no `Unable to find driver` | ADT root without `graphyx,virtboard`: `Unable to find driver` |
| A-B2 | `GICv3: GICD v3 ... redistributor awake`; `cpu_boot_thread` passes `ml_set_max_cpus` (the `VirtualBoardPMGR: start` line appears, M2) | test ADT with one specifier per CPU node: panic `Platform does not support ACC Fast IPI` (M3, M4); with none: panic `Error finding interrupts for CPU 0` |
| A-B3 | boot CPU's self-IPI seen (`GICv3: SGI 0 on cpu 0` once), boot proceeds into `bsd_init`; `PL031RTC: <date>` | — |
| A-B4 | T0 gate lines as B5 | — |

---

## 9. ADR drafts (numbers assigned at commit from ADR-73, after the kernel-collection and loader lanes take theirs)

### ADR-P1 — Platform support is one kext per platform, written by us on xnu's open classes

**Proposed.** x86_64 PCs and QEMU q35 get `Kernel/Extensions/ACPIPlatform`
(`org.graphyx.driver.ACPIPlatform`); QEMU `virt` arm64 gets
`Kernel/Extensions/VirtualBoardPlatform`. Each kext holds the platform expert, CPU and interrupt
glue and the RTC driver as separate classes and personalities. BSD-2-Clause, our code,
subclassing `IODTPlatformExpert`, `IOCPU`, `IOCPUInterruptController`,
`IOInterruptController`, `IOPMGR` and `IORTC`.
*Rejected:* re-vendoring Apple's old APSL `IOACPIFamily`/`AppleAPIC` now (not needed for
T0, and their platform expert is not published; archived S06 keeps the family for third-party
kexts later); a patch making xnu boot without a platform expert (changes pristine
semantics for a driver's job, ADR-10 spirit); one kext per class (more dependency edges and
collection entries for code that is always loaded together); `CONFIG_KXLD` and booter kexts
(boot-path section 4, design-kernel-collection ADR-K1).

### ADR-P2 — On x86_64 the MADT is the CPU list; the device tree carries no `/cpus`

**Proposed.** The platform expert reads the MADT and creates the CPU nubs; it counts CPUs by
the same rule as `acpi_count_enabled_logical_processors` (`osfmk/i386/acpi.c:710-760`),
because the kernel sizes per-CPU memory from that count. The loader stops writing
`/cpus/cpu@0`; until it does, `deleteList` removes it.
*Rejected:* a loader-written `/cpus` (a second writer of the same fact, already wrong for
`-smp 4` because it is a constant); AML `Processor`/`ACPI0007` objects (needs AML).

### ADR-P3 — The x86_64 CPU interrupt controller decodes `(cpu << 8) | vector`

**Proposed.** `ACPICPUInterruptController` overrides `handleInterrupt`; unowned vectors are
counted, logged once and acknowledged with `lapic_end_of_interrupt`.
*Rejected:* using `IOCPUInterruptController` unchanged (indexes `vectors[source]` out of
bounds, `IOCPU.cpp:790-806`, `trap.c:403-417`); calling `PE_install_interrupt_handler`
from the kext (not exported, and the kernel already installs the controller's handler).

### ADR-P4 — No CPU power-management kext

**Proposed.** Nothing calls `pmKextRegister`; xnu's own fallbacks (`hlt` idle, pass-through
deadlines, `pmCPU.c:162-176,237-290,386-430,706-716`) are the behaviour.
*Rejected:* an XCPM-like PM kext now (needs model-specific MSRs TCG does not provide, and
power policy is archived S21's).

### ADR-P5 — Time of day comes from the platform's RTC through `IORTC`

**Proposed.** `ACPIRTC` (CMOS, FADT century index) and `PL031RTC` publish `IORTC`; the
platform experts forward `get/setUTCTimeOfDay` to it.
*Rejected:* EFI `GetTime` (a firmware call on every read, and only on x86); a platform
expert that returns 0 (the calendar would start at 1970: wrong behaviour presented as a
working clock).

### ADR-P6 — NVRAM is not on the T0 path; x86_64 NVRAM will be the EFI variable store

**Proposed.** Before T0 no NVRAM controller registers; the x86_64 boot accepts the bounded
30 s `IONVRAM` wait (`IOStartIOKit.cpp:83-85`) and the test harness budgets it. The first
step after T0 adds the EFI-variable `IODTNVRAM` subclass.
*Rejected:* a RAM-only NVRAM that reports successful `sync` (a stub by the repository's
definition); a file-backed store (no filesystem at that point).

### ADR-P7 — Kexts compile against xnu's installed `Kernel.framework` with `KERNEL_PRIVATE`; `Kernel/kext.sh` builds them

**Proposed.** `Kernel/make.sh` runs `installhdrs`; `Kernel/kext.sh` compiles and links
kexts with Apple ld64 `-kext`; the components' manifests say `state = "incomplete"` with the
same comment as `Manifests/libfirehose_kernel` (forge carries, `Kernel/make.sh` builds).
*Rejected:* xnu's `EXPORT_HDRS` tree (fails, 2.10); forge's `kind = "kext"` build (no kernel
header root, and new forge schema is frozen by ADR-50); per-kext Makefiles (ADR-60, make only
in `Kernel/make.sh`); a second helper under `Tests/boot/kc/` (two compile paths for one kind
of binary).

### ADR-P8 — arm64 CPU nodes carry three interrupt specifiers and IPIs go through `GICv3::sendIPI`

**Proposed.** Loader CPU nodes have `<SGI 0, PPI 23, SGI 1>` with the GIC as parent, which
puts `AppleARMSMP` on its interrupt-controller IPI path (`aic_ipis`).
*Rejected:* `HAS_IPI` (Apple system registers QEMU lacks; `ml_cpu_signal` panics without
it, `osfmk/arm64/machine_routines.c:257-264`); patching `AppleARMSMP`.

### ADR-P9 — Matching and identity

**Proposed.** Bundle ids `org.graphyx.driver.<Name>`; platform experts match
`IOPlatformExpertDevice` by `IONameMatch` on the root `compatible` (`"ACPI"`,
`"graphyx,virtboard"`) with `IOProbeScore 10000`; the x86 loader adds `"ACPI"` in front of
`"graphyx,vm"` when ACPI tables exist.
*Rejected:* matching with no name (would claim any platform, including one a later
platform kext should own); `"graphyx,vm"` alone (names the hypervisor, not the firmware
interface the driver needs; real PCs boot the same loader).

---

## 10. Risks and unknowns

| # | Risk / unknown | Experiment that settles it |
|---|---|---|
| R1 | The kernel's own MADT count (S2) reads the EFI system table at `PHYSMAP_PTOV(efiSystemTable)` and the configuration table at `PHYSMAP_PTOV(ConfigurationTable & 0x3fffffff)` (`model_dep.c:1809-1880`). The loader's runtime window maps the system table at `0xffffff80003fc018` while the firmware's copy is elsewhere (`loader.md` 2.3, 4), so the physmap read may see the wrong page, the CRC check fails, the count is 0 and the kernel panics in `cpu_data_startup_init` before IOKit. | In the test kernel, repeat `efi_get_cfgtbl_by_guid` and `acpi_count_enabled_logical_processors` exactly (physmap = identity map of low memory in the test kernel) and print `CHECK madt-cpus=<n>`; must be 1 for `-smp 1` and 4 for `-smp 4`. If 0, the loader lane decides between copying the system table and configuration table array to the physical address the window offset names, or another layout; this design does not change. |
| R2 | Kernel.framework from `installhdrs` builds our classes with `KERNEL_PRIVATE` (2.10 showed `EXPORT_HDRS` cannot). | E2: run `installhdrs` in `Kernel/make.sh` scratch run; compile `pk.cpp` against it; `llvm-nm -u` lists only symbols in 2.7. |
| R3 | Matching of `IONameMatch` against `compatible` on nubs created with properties, not from the DT. | E4: B3 run with `kextlog=0xfff` and `iokit=0x...` matching logs; if it fails, switch the personalities to `IOPropertyMatch` on `device_type`/a `acpi-hid` string, recorded in the ADR. |
| R4 | `IOMemoryDescriptor::withPhysicalAddress` + `map()` on ACPI reclaim/NVS memory that the VM never manages (boot-path E13). | B2: the parse line appears; a fault there shows as a kernel trap with the PE in the backtrace. |
| R5 | `IOPMrootDomain::start` on a platform with no ACPI sleep support. | B2/B3 with `kextlog`; any `IOPMrootDomain` panic or wait is visible before the root search. |
| R6 | `/options` with no `nvram-proxy-data`: `IONVRAMCHRPHandler::init(this, NULL, 0)` path (`IONVRAM.cpp:1562-1602`, `IONVRAMCHRPHandler.cpp:295-320`). | B2 on RELEASE and DEVELOPMENT, with and without `/options`; record which is required (the assert makes it required on DEVELOPMENT). |
| R7 | Stray external vectors after `ExitBootServices` (8259 or I/O APIC state left by OVMF). | B3 counts `IOInterruptStrays`; ten runs. |
| R8 | arm64: `PassthruInterruptController::init` registers the controller (50) before creating the semaphore (53); a child registering in between would signal an invalid semaphore. INFERENCE from reading; the child normally waits in `setCPUInterruptProperties` (475) which needs `registerService` (49) first. | A-B2 twenty runs; if seen, `GICv3` delays its `registerInterrupt` until `waitForService` of the passthrough returns, which it already does. |
| R9 | arm64 PMU PPI number and GICv3 SGI group setup under QEMU 8.2.2 `virt,gic-version=3`, TCG. | A-E2: dump the FDT (`-machine dumpdtb`) for `arm,armv8-pmuv3` `interrupts`; A-B3 self-IPI line. |
| R10 | Boot time: TCG plus 30 s `IONVRAM` against the run script's 90 s timeout (`Boot/run.sh`, boot-path 2.2). | B5 measures; the xnu boot mode's timeout is set from three measured runs plus margin, and lowered when P10 lands. |
| R11 | `ACPIPlatform: waiting for CPU drivers` timer uses an `IOWorkLoop`; on x86 `IOPlatformExpertDevice::getWorkLoop` exists from `startIOServiceMatching` (`IOPlatformExpert.cpp:2103-2119`). | B2 negative shows the line. |
| R12 | QEMU q35 MADT entry types for APIC IDs (type 0 vs 9). | E7: B6 run logs entry types; host test covers both. |

---

## 11. Ordered implementation plan

Each step is one commit series, verifiable alone. "Milestone" is what proves it.

| # | Step | Where | Milestone | Depends on |
|---|---|---|---|---|
| P0 | ADR-P1..P9; layout lines; DESIGN 3.2; `Kernel/Extensions/README.md`; STATUS GAPs (sleep unsupported in `ACPICPU`, RTC alarm needs I/O APIC, NVRAM before T0, no ACPI S5) | `Docs/`, `Tools/ci/layout.txt` | `check-layout.sh`, commit gate, SPDX gate pass | — |
| P1 | R1 experiment in the test kernel | `Boot/testkernel/` (loader lane owns any fix) | `CHECK madt-cpus=1` under `-smp 1`, `=4` under `-smp 4` | loader X1-X3 |
| P2 | `acpi_tables.c` + `cmos_time.c` and their host tests | `Kernel/Extensions/ACPIPlatform/{include,src}`, `Tests/host/acpi-tables/` | `acpi-tables: N passed, 0 failed`, ASan clean | — |
| P3 | `installhdrs` pass in `Kernel/make.sh`; `Kernel/kext.sh`; empty-start probe kext (logs one line in `start`) built for x86_64 | `Kernel/make.sh`, `Kernel/kext.sh` | E2: kext links; `llvm-nm -u` only 2.7 symbols; relocation kinds as design-kernel-collection 2.6 | link lane (Apple ld64), xnu link |
| P4 | Loader interface items 5.6 (x86 `compatible`, `/options`, no `/cpus`) | `Boot/loader/main.c` (loader lane) | test kernel prints the root `compatible` list and `/options` present | loader lane |
| P5 | `ACPIPlatformExpert` (probe, parse, PIC mask, CPU interrupt controller, nubs, wait timer) | `ACPIPlatform/src` | B2 milestone and negative | P2-P4, kernel-collection L5 |
| P6 | `ACPICPU` two-phase registration, `ACPICPUInterruptController::handleInterrupt` | `ACPIPlatform/src` | B3: `ACPICPU: cpu 0 apic 0 up`, `Still waiting for root device` | P5 |
| P7 | `ACPIRTC` and UTC forwarding | `ACPIPlatform/src` | B4 and its century negative | P6 |
| P8 | T0 gate on x86_64 | `Tests/boot/platform`, `Tests/boot/t0` | B5: `exit status 42` | boot-path X9-X11 |
| P9 | `haltRestart` via FADT reset register | `ACPIPlatform/src` | T0 variant calling `reboot(RB_AUTOBOOT)` (if mockfs T0 has the syscall) shows the loader banner twice | P8 |
| P10 | EFI-variable NVRAM (own design note first) | `ACPIPlatform/src` | no 30 s gap before root search; `IOPlatformUUID` in a kprintf of the registry | P8 |
| P11 | x86_64 SMP | `ACPIPlatform/src` | B6 | P6 |
| A1 | Loader ADT items 5.6 (arm64) | board/loader lane | arm64 test kernel prints CPU `interrupts` (3 cells), `/arm-io/rtc`, `/options` | VIRTBOARD A3-A4 |
| A2 | `VirtualBoardPlatformExpert` + `PL031RTC` | `VirtualBoardPlatform/src` | A-B1; RTC line | VIRTBOARD A6, kernel-collection A1-A3 |
| A3 | `GICv3` (passthrough child, SGI send, SPI dispatch) | `VirtualBoardPlatform/src` | A-B2 first half | A2 |
| A4 | `VirtualBoardPMGR` | `VirtualBoardPlatform/src` | A-B2, A-B3 | A3 |
| A5 | arm64 T0 gate | tests | A-B4 | VIRTBOARD A7-A10 |

The first three steps an implementer should start with, all doable before a linked kernel
exists: **P0** (documents and layout, so later commits pass the gates), **P2** (the table
reader and calendar code with host tests: most of the parsing risk, no QEMU), and **P1**
(the R1 experiment in the test kernel, because if the kernel cannot count CPUs from the
MADT it panics before any kext runs and that must be fixed in the loader first).

---

## 12. Changes after review

The review of the first round did not take place: the critic found no design file (the
designer step had not written it) and left a checklist of seven contracts checked in
source. This document is the first complete version. Each checklist item, checked again
here:

1. `IOPanicPlatform` panic at `IOPlatformExpert.cpp:2364` and the need to out-score it:
   confirmed (D1, D2); personalities use `IOProbeScore 10000` and the `start`-failure
   fallback is used deliberately for missing ACPI (6.1).
2. Unbounded waits at `IOPlatformExpert.cpp:475` and `:1567`: confirmed and extended to
   every wait on the path (table 2.3), including `lookUpInterruptController`
   (`IOLockSleep ... THREAD_UNINT`, 458-459), `IOCPUInterruptController::registerInterrupt`
   and the four arm64 waits in `cpu_boot_thread`. Correction to the checklist's framing:
   475 is not reached on the x86_64 T0 path (no device interrupt controller calls
   `setCPUInterruptProperties` before the I/O APIC step); on arm64 it is ended by xnu's
   own `PassthruInterruptController` (`PassthruInterruptController.cpp:42-56`).
3. The 30 s waits at `IOKitBSDInit.cpp:711` and `:1052`: 711 is the kernel's own `IOBSD`
   resource; 1052 (`IOSecureBSDRoot`) is **not compiled on x86_64**, because
   `MASTER.x86_64:69` lacks `config_secure_bsd_root` (VERIFIED); on arm64 MacOSX it is
   compiled and any `IOPlatformExpert` subclass satisfies `serviceMatching("IOPlatformExpert")`.
   The waits that do cost time are `IORTC` and `IONVRAM` in `IOKitInitializeTime` (S15).
4. No PM kext: the fallbacks were read (2.5); nothing waits for `pmInitComplete`;
   decision ADR-P4.
5. `ml_wait_max_cpus` body read: `lck_mtx_sleep(..., THREAD_UNINT)` until `MAX_CPUS_SET`
   (VERIFIED, `machine_routines.c:856-866`). Caller of `ml_set_max_cpus` named: the
   kernel's `IOCPUInterruptController::initCPUInterruptController` (`IOCPU.cpp:632`),
   invoked by `ACPIPlatformExpert::start` before phase 2 (S8 makes the order mandatory).
6. Export facts confirmed; `PE_install_interrupt_handler` is not called by any of our code,
   because the kernel's `enableCPUInterrupt` installs the handler (S13), and the handler
   must decode `(cpu << 8) | vector` (2.4, ADR-P3), a defect the checklist did not name.
7. `KernelConfigTables.cpp:35-47` and the prelinked-only delivery re-read: confirmed
   (D1, D3). The plan orders the kernel-collection ladder L1-L5 before P5.

Findings beyond the checklist, all VERIFIED: the kernel's own MADT count and its panic when
the count is 0 (S2, R1); `processTopLevel`'s assert on `/options` (S6); `IORTC` must be
forwarded by the platform expert (2.8); `IOCPU.h`/`IOPMGR.h` are PrivateHeaders-only and the
`EXPORT_HDRS` tree does not compile kexts (2.10); the private-KPI restriction is
KXLD-only (D4); arm64 needs all of platform expert, GIC child, PMGR and three CPU
interrupt specifiers even with one CPU (2.9), which answers the open question in
design-arm64-board 4.6.

Refuted: nothing in the checklist was wrong as a statement of source; item 3's implied
requirement for x86_64 (satisfy the 1052 wait) does not apply on x86_64.
