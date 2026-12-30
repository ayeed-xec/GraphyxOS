<!-- SPDX-License-Identifier: BSD-2-Clause -->
<!-- Copyright (c) 2026 The GRAPHYX Authors -->

# W2d design: x86_64 SMP (and the arm64 design that follows)

ADR-360 to ADR-379. This document is the design; the ADRs record the decisions.

## 1. What the request asks, and the assumptions behind it

Functional scope: boot and run the x86_64 kernel on 1, 2, 4 and 8 local APICs,
including x2APIC MADT entries; tolerate disabled, duplicate and malformed entries;
prove IPIs, TLB shootdown and a clock that does not go backwards; make the kernel
extensions we own safe on more than one CPU; prove it with a stress program and the
boot smokes under QEMU TCG with one host thread per vCPU. A processor that never
answers (ADR-365), a restart on several processors and disk load on them are not
covered yet.

| Requirement | Value used here | Why |
| --- | --- | --- |
| CPU count | 1, 2, 4, 8 (max 64) | xnu `MAX_CPUS` is 64; `cpumask_t` is 64 bits (`osfmk/i386/mp.h:160`) |
| Latency of CPU start | 10 s timeout in xnu, which then halts (ADR-365) | xnu's own wait (`osfmk/i386/mp.c:468`, `mp_wait_for_cpu_up`) |
| Consistency | x86 TSO; no new memory-ordering assumptions | published through xnu's existing `ml_processor_register` |
| Availability | boot proceeds with the CPUs that xnu accepts | a `cpus=` limit must not stop the machine |
| Cost | no new hardware, no new dependency | only xnu, the platform kext, loader and tests change |
| Emulation | `-accel tcg,thread=multi` | one emulator thread hides races (request) |

Assumptions: the firmware's ACPI tables are readable from
`/efi/configuration-table` (already the only path: `ACPIPlatformExpert.cpp:65`);
QEMU's Skylake-Client model is the reference CPU (`Boot/run-xnu.sh:10`);
xnu's x86_64 smp code (`mp.c`, `mp_native.c`, `mp_desc.c`, `cpu_topology.c`,
`start.s`) is used unmodified except where a patch below says otherwise.

## 2. The split: what xnu does, what the platform must supply

Reading xnu's own code settles the `ACPICPU::startCPU` question: on x86_64 the
IOCPU virtual is **not** in the boot path.

| Step | Owner | Source |
| --- | --- | --- |
| Count enabled MADT processors to size per-CPU storage | xnu | `osfmk/i386/i386_init.c:960` -> `acpi_count_enabled_logical_processors` (`osfmk/i386/acpi.c:711`), `cpu_data_startup_init` (`osfmk/i386/mp_desc.c:543`) |
| Publish one CPU nub per enabled MADT entry, BSP flagged boot | platform | `ACPIPlatformExpert::start` (`ACPIPlatformExpert.cpp:282`), `publishCPUNub` (`:175`) |
| Register each CPU (no start) | platform -> xnu | `ACPIPlatformExpert::start` -> `ml_processor_register(..., start=false)` (`machine_routines.c:595`) |
| Tell xnu how many interrupt sources / CPUs | platform | `initCPUInterruptController` (`xnu iokit/Kernel/IOCPU.cpp:599` -> `ml_set_max_cpus`) |
| Sort topology, assign logical numbers | xnu | `cpu_topology_sort` (`osfmk/i386/cpu_topology.c:87`) |
| Start each CPU in logical order | platform calls `startPhase2`; xnu starts it | `ml_processor_register(..., start=true)` -> `cpu_topology_start_cpu` (`cpu_topology.c:240`) -> `processor_boot` (`kern/processor.c:1302`) -> `cpu_start` (`i386/cpu.c:139`) |
| INIT-SIPI to the real-mode trampoline | xnu | `intel_startCPU` (`i386/mp.c:428`), `i386_start_cpu` (`i386/mp_native.c:72`), `slave_pstart`/`pstart` (`x86_64/start.s:264`, `:141`), copy to low memory by xnu (`install_real_mode_bootstrap`) |
| AP per-CPU data, GDT/IDT, LAPIC, timer, interrupts | xnu | `pstart` -> `i386_init_slave`/`do_init_slave` (`i386_init.c:1119`), `lapic_configure` (`i386_init.c:1058`, `lapic_native.c:664`) |
| Call the platform back on each CPU | xnu -> platform | `cpu_machine_init` (`cpu.c:182`) -> `PE_cpu_machine_init` (`xnu iokit/Kernel/IOCPU.cpp:146`) -> `ACPICPU::initCPU` -> enable CPU interrupt |
| IPIs, TLB shootdown, panic NMI, timers, time base | xnu | `lapic_send_ipi` (`lapic_native.c:1034`), `mp_rendezvous` (`mp.c:941`), `mp_kdp_enter`/NMI (`mp.c:114`), `tsc_init` patched per ADR-82 |
| `IOCPU::startCPU` | nobody on x86_64 | only `PE_cpu_start_from_kext` calls it (`IOCPU.cpp:106`); that KPI is not used on x86_64, and `ACPICPU::startCPU` stays `KERN_NOT_SUPPORTED` |
| Halt/restart | platform | `ACPIPlatformExpert::haltRestart` (`ACPIPlatformExpert.cpp:424`), ACPI reset register; `ACPICPU::haltCPU`/`quiesceCPU` must not panic |

Consequence: `ACPICPU::startCPU` is recorded as a stub, but it is the wrong
place to implement x86_64 SMP. The platform's real duties are: give xnu
exactly the CPU set xnu counts itself, register it through
`ml_processor_register`, call `startPhase2` in logical order, and not turn a
refused or timed-out start into a panic.

```mermaid
flowchart LR
  subgraph FW[Firmware]
    MADT[MADT]
  end
  subgraph KEXT[ACPIPlatform.kext]
    P[ACPIPlatformExpert<br/>MADT filter, nubs, start order]
    C[ACPICPU<br/>register / startPhase2 / initCPU]
  end
  subgraph XNU[xnu x86_64]
    A[acpi_count_enabled_logical_processors]
    R[ml_processor_register]
    T[cpu_topology_sort]
    S[intel_startCPU + trampoline]
    AP[do_init_slave: LAPIC, timer, IDT]
  end
  MADT --> A
  MADT --> P
  P --> C
  C -->|start=false| R
  R --> T
  P -->|startPhase2 in cpu order| C
  C -->|start=true| R
  R -->|cpu_topology_start_cpu| S
  S -->|INIT-SIPI| AP
  AP -->|PE_cpu_machine_init| C
```

## 3. Options considered

**A. Platform starts processors itself from `ACPICPU::startCPU`.** This is how
arm64's PSCI works and what the stub name suggests. Rejected for x86_64:
xnu already implements the INIT-SIPI-SIPI sequence, the real-mode trampoline,
per-CPU page tables, GDT/IDT and LAPIC setup; duplicating them in a kext would
need the trampoline's physical page and would collide with `intel_startCPU`'s
own wait for `cpu_running`. Kept for arm64, where the platform must issue
PSCI `CPU_ON` (ADR-379).

**B. xnu starts CPUs (`intel_startCPU`), platform only registers the MADT
set.** Chosen. Matches `ml_processor_register`'s documented two-call contract
(`machine_routines.c:582`: "AppleACPICPU calls this function twice for each
CPU"). Requires two xnu patches (ADR-361, ADR-367) and the platform changes
below.

**C. Platform probes each AP before registering it.** A pre-flight INIT-SIPI
to a kext-owned real-mode ack page would keep a dead CPU out of xnu's
topology without touching the scheduler. Rejected for this PR: it duplicates
LAPIC programming in both xAPIC and x2APIC modes, needs a reserved page below
1 MiB the loader must allocate, and doubles the INIT/SIPI traffic on every
boot. Recorded as the fallback if the xnu skip path proves too invasive
(ADR-365).

## 4. MADT rules: one set, read twice (ADR-361 to ADR-364)

The driver's `acpi_tables.c` and xnu's `osfmk/i386/acpi.c` apply the same rules:

1. The list starts with the processor that is running, by its APIC id from CPUID leaf
   0xb, or leaf 1 where there is none.
2. A type 0 entry (8 bytes, 8-bit id) and a type 9 entry (16 bytes, 32-bit id) add
   their processor when bit 0 of the flags is set and the id is not the broadcast id.
3. An APIC id that the list has already is the same processor. The ACPI UID does not
   count: firmware repeats it.
4. The list ends at 64.
5. An entry shorter than its type, shorter than 2 bytes or past the end of the table
   leaves the boot processor alone.

The driver logs what it skipped. It registers each processor with xnu, then announces their
number with `initCPUInterruptController`, and publishes one `ACPI0007` nub for each. The
announcement comes second because xnu writes the number of registered processors into the
commpage at that moment. libdispatch reads it there to size its heaps.

## 5. The order of the start (ADR-366, ADR-367)

```mermaid
sequenceDiagram
  participant B as xnu bootstrap thread
  participant P as ACPIPlatform (IOKit matching)
  B->>P: StartIOKitMatching
  P->>P: register every processor (start = false)
  P->>B: initCPUInterruptController: the number of processors
  Note over B: the commpage and the rest go on
  B->>B: machine_lockdown waits
  P->>P: start the boot processor: xnu sorts and runs processor_init for all
  P->>P: start the others by APIC id
  P->>B: the last one is registered and started
  B->>B: the constant data becomes read-only
```

`processor_init()` writes data that is read-only after `machine_lockdown()`. Before
the patch `x86-lockdown-after-processors` the bootstrap thread went from the number
of processors to the lock-down without waiting for the registration, and xnu faulted
on 2, 4 and 8 processors. One processor never showed it.

xnu completes its set-up in the call for the last registered processor, so
`startPhase2` calls it for every one, and logs a refusal (`cpus=`) without a panic.
A processor that does not answer still halts the machine after ten seconds; ADR-365
has what it takes to change that.

`ACPICPU::haltCPU` and `quiesceCPU` stop the processor they run on with interrupts
off. A restart writes the FADT reset register, which resets every processor.

## 6. Proof (ADR-378)

- `Tests/host/acpi-tables`: the MADT rules.
- `Tests/boot/smoke-xnu.sh`: T0 on 1 and 4 processors.
- `Tests/boot/smoke-xnu-smp.sh`: `/bin/stress` on 1, 2, 4 and 8 processors and on 4
  again, 20 times or `SMP_REPEATS`; then the programs of `smoke-userland.sh` on 4.
- `/bin/stress` (`Tests/images/userland/stress.c`) says in its first comment what it
  runs. init starts it instead of the other programs when the boot-args have the word
  `stress`.

Not covered: ADR-365, a restart on more than one processor, and the disk and APFS
smokes on more than one.

## 7. Kext audit (ADR-372 to ADR-377)

Reviewed: `Kernel/Extensions/Image4`, `Libraries/libpthread/kern` (Pthread),
`Kernel/libapfs` + `Kernel/Extensions/apfs`, `Kernel/Extensions/tmpfs`,
`Kernel/Extensions/IONVMeFamily`, `Kernel/Extensions/ECAMHostBridge`.
Image4 needed a lock (ADR-372). The review of the others found nothing to change; it
was a reading of the code, and only tmpfs and Pthread run under `/bin/stress`.

## 8. Rollback

The Image4 lock can go alone. The two xnu patch series and the driver's list of
processors go together, because both sides have to count the same. One processor boots
with or without them.
arm64 is the next pull request (section 9).

## 9. arm64 design (design only; second PR)

- **CPU discovery**: loader reads the device tree `/cpus/cpu@N` nodes
  (`reg` = MPIDR, `enable-method = "psci"`), writes the count and MPIDR list
  into boot args; the DT is passed to xnu as today. Loader and
  `Boot/run-xnu-arm64.sh` stop refusing `--smp > 1`.
- **Start**: PSCI `CPU_ON` (SMC conduit from DT `/psci/method`) takes
  (target MPIDR, entry point physical address, context id). The platform
  supplies `ACPICPU::startCPU(start_paddr, arg_paddr)` -> `psci_cpu_on`;
  xnu's arm64 code passes the resume address and per-CPU context id. On
  `PSCI_DENIED`/`PSCI_INVALID_PARAMS`/timeout, log and exclude the CPU like
  the x86 path (ADR-365), never panic.
- **Interrupts**: each AP initialises its GICv3 redistributor (GICR_WAKER
  wake, `ICC_SRE_EL1`, `ICC_PMR_EL1`, `ICC_IGRPEN1_EL1`), affinity routing
  (ARE) is enabled on the boot CPU before any AP starts; IPIs use GICv3
  SGI (INTID 0..15) with `ICC_SGI1R_EL1`; TLB shootdown reuses xnu's arm64
  IPI; the generic timer PPI is enabled per CPU from its `CNTFRQ`/`CNTV*`
  registers.
- **Time**: `CNTVCT_EL0` is architecturally synchronized on real hardware,
  not under TCG without `-accel tcg,thread=multi`; keep xnu's per-CPU offset
  path and test monotonicity across CPUs.
- **Data flow**: loader DT -> `VirtualBoardPlatform` parses `/cpus` and
  `/psci` -> publishes nubs -> xnu registers/starts via PSCI -> per-CPU
  GICv3/timer init -> `PE_cpu_machine_init`. Validation: the same
  `hw.ncpu` matrix and stress program on arm64.

## 10. ADR index

ADR-360 scope and split. ADR-361 MADT single truth/parity. ADR-362 entry
rules. ADR-363 MAX_CPUS cap. ADR-364 bad/missing MADT. ADR-365 silent CPU.
ADR-366 `cpus=`/limits. ADR-367 order of the start and the lock-down. ADR-368
IPI/TLB. ADR-369 timers/time. ADR-370 disk interrupts. ADR-371 panic/halt/
restart. ADR-372 Image4. ADR-373 Pthread. ADR-374 apfs. ADR-375 tmpfs.
ADR-376 IONVMeFamily. ADR-377 ECAMHostBridge. ADR-378 tests and TCG
multi-thread. ADR-379 arm64 design deferred.
