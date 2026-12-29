<!-- SPDX-License-Identifier: BSD-2-Clause -->
<!-- Copyright (c) 2026 The GRAPHYX Authors -->

# W2d design: x86_64 SMP (and the arm64 design that follows)

ADR-360 to ADR-379. This document is the design; the ADRs record the decisions.

## 1. What the request asks, and the assumptions behind it

Functional scope: boot and run the x86_64 kernel on 1, 2, 4 and 8 local APICs,
including x2APIC MADT entries; tolerate disabled, duplicate, malformed and
silent processors; prove IPIs, TLB shootdown, per-CPU timers, a monotonic time
base, disk interrupts, panic stop of all CPUs, halt and restart; make the six
G. kernel extensions we own safe on more than one CPU; prove it with a stress
program and the boot smokes under QEMU TCG with one host thread per vCPU.

| Requirement | Value used here | Why |
| --- | --- | --- |
| CPU count | 1, 2, 4, 8 (max 64) | xnu `MAX_CPUS` is 64; `cpumask_t` is 64 bits (`osfmk/i386/mp.h:160`) |
| Latency of CPU start | 10 s timeout in xnu, then continue without the CPU | xnu's own wait (`osfmk/i386/mp.c:468`, `mp_wait_for_cpu_up`) |
| Consistency | x86 TSO; no new memory-ordering assumptions | published through xnu's existing `ml_processor_register` |
| Availability | boot proceeds with the CPUs that answered | a dead socket must not stop the machine |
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
| Tell xnu how many interrupt sources / CPUs | platform | `initCPUInterruptController` (`xnu iokit/Kernel/IOCPU.cpp:599` -> `ml_set_max_cpus`) |
| Register each CPU (no start) | platform -> xnu | `ACPICPU::start` -> `ml_processor_register(..., start=false)` (`machine_routines.c:595`) |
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
PSCI `CPU_ON` (ADR-378).

**B. xnu starts CPUs (`intel_startCPU`), platform only registers the MADT
set.** Chosen. Matches `ml_processor_register`'s documented two-call contract
(`machine_routines.c:582`: "AppleACPICPU calls this function twice for each
CPU"). Requires two xnu patches (ADR-362, ADR-365) and the platform changes
below.

**C. Platform probes each AP before registering it.** A pre-flight INIT-SIPI
to a kext-owned real-mode ack page would keep a dead CPU out of xnu's
topology without touching the scheduler. Rejected for this PR: it duplicates
LAPIC programming in both xAPIC and x2APIC modes, needs a reserved page below
1 MiB the loader must allocate, and doubles the INIT/SIPI traffic on every
boot. Recorded as the fallback if the xnu skip path proves too invasive
(ADR-365).

## 4. MADT rules: one set, read twice (ADR-361, ADR-362, ADR-363, ADR-364)

Both readers (platform `acpi_tables.c`, kernel `osfmk/i386/acpi.c`) apply the
same rules, in the same order:

1. Walk the MADT entries; reject a table whose length is short, whose entry
   length is < 2 or runs past the table end, or whose entry is too short for
   its type. A rejected table is treated as "no MADT": one CPU (BSP only),
   logged, boot continues (ADR-364).
2. Type 0 (Local APIC, length 8): enabled only when flags bit 0 is set;
   processor id and APIC id are bytes.
3. Type 9 (Local APIC x2APIC, length 16): enabled only when flags bit 0 is
   set; APIC id is a little-endian 32-bit word. The same UID/APIC id as a
   type 0 entry is one processor: x2APIC wins (ACPI 6.x: a type 0 entry for a
   processor with an x2APIC id 255+ is a placeholder; if both appear, the
   type 9 entry is authoritative).
4. A duplicate APIC id (or duplicate UID with a different APIC id that maps to
   the same id) is counted once, logged by the platform.
5. Disabled entries are skipped and counted in the log, never registered.
6. Cap at `MAX_CPUS` (64). The platform logs every dropped entry; xnu counts
   at most 64 so its per-CPU array (`cpu_data_startup_init`) is never
   overrun.
7. The BSP (from CPUID `initial APIC ID`) must be in the set. If the MADT
   does not name it, the platform adds it as the boot CPU and logs a bad
   table; xnu's count then is at least 1.

The platform passes `min(count, MAX_CPUS)` to
`initCPUInterruptController` and publishes one `ACPI0007` nub per surviving
CPU, BSP first. Nothing is published, registered or started for a CPU the
filter dropped.

## 5. Startup order and what a refused start means (ADR-365, ADR-366, ADR-367)

The platform's `startPhase2` builds the CPU list BSP first, then ascending
APIC id, and calls `ACPICPU::startPhase2` on each in that order
(`ml_processor_register(..., start=true)`). xnu's contract: the call for the
last registered CPU runs `ml_cpu_init_completed` (`machine_routines.c:660`),
so the platform must call `startPhase2` for **every registered CPU**, even one
whose start is refused, and never skip ahead.

`ml_processor_register(start=true)` returns `KERN_FAILURE` in two different
cases, and the platform must not panic on either:

- **CPU beyond `max_cpus`** (`cpus=` boot arg or firmware cap;
  `cpu_topology_start_cpu` returns `KERN_FAILURE`): expected. Log
  `CPU apic N not started (limit K)` and continue.
- **CPU did not answer INIT-SIPI within 10 s** (`intel_startCPU`): this is the
  ADR-365 case, **not implemented in the x86_64 PR**. xnu's stock code still
  calls `halt_cpu()` after printing "rebooting..." (`i386/mp.c:476`). The
  design in ADR-365 was checked against the scheduler and needs more than the
  start path: CPU ids are dense (`processor_array[cpu_id]`,
  `cpu_id < machine_info.logical_cpu_max` loops), `check_all_cpus_are_done_starting`
  panics for any registered processor that is not online, and
  `sched_cpu_init_completed` asserts that `pcs_managed_cores` has
  `machine_info.logical_cpu_max` bits (`sched_prim.c:7582-7584`). Dropping a
  CPU whose id is in the middle of that range therefore needs either a
  "failed to start" processor state threaded through the scheduler, or a
  pre-registration answer test in the platform driver (a probe with its own
  real-mode stub and LAPIC INIT-SIPI, not sharing xnu's trampoline). That is
  its own design and PR; until then a silent AP keeps xnu's stock behaviour
  and the platform's `startPhase2` only logs the refused start and continues.

`hw.ncpu` (`bsd/kern/kern_mib.c:351`, host `max_cpus`) and `hw.activecpu`
(`:357`, `avail_cpus`) therefore follow `machine_info`.

`ACPICPU::haltCPU` and `quiesceCPU` stop calling `panic`: `haltCPU` clears
interrupts and halts in a loop (`cli; hlt`), `quiesceCPU` does the same with
`interrupts disabled until reset`; `sleepCPU` stays unsupported (no ACPI S3
without an AML interpreter, GAP-47).

Restart: `haltRestart(kPERestartCPU)` writes the FADT reset register
(`0xCF9`, `ACPIPlatformExpert.cpp:426`); it resets the whole VM, APs included.
Halt: `kPEHaltCPU` still returns -1 (no AML `_S5`); xnu then halts the boot CPU
through its own `halt_all_cpus`, and the kext's `haltCPU` lets each AP park in
`hlt` rather than panic (ADR-371).

## 6. Proof plan (ADR-378)

- `Boot/run-xnu.sh` and `Boot/run-arm64.sh` always pass
  `-accel tcg,thread=multi`; a single emulator thread serializes vCPUs and
  would hide every race below.
- New boot smoke `Tests/boot/smoke-xnu-smp.sh`: boots the userland image at
  `-smp 1`, `2`, `4`, `8` and checks `stress: hw.ncpu=N hw.activecpu=N` for
  each, `stress: <n> checks, 0 failed`, `init: 0 of 18 programs failed`, no
  panic and no `Failed to start CPU`; then repeats the 4-CPU boot 20 times
  locally or 3 times in CI (`SMP_REPEATS`, which CI sets to 3). Prints the
  stress milliseconds at 1 and 4 CPUs and their ratio as the speed-up.
- Stress program `Tests/images/userland/stress.c`, part of the userland
  image (`/bin/stress`, 18th program of init): 12 threads x 300 rounds, each
  round a mutex counter, a rwlock reader count, an anonymous `mmap`/`munmap`
  pattern check, a tmpfs file write/read/verify/unlink under `/private/tmp`,
  a read of `/bin/hello` on the root image, a pipe round trip, and at
  intervals a `SIGUSR1` to the process and a `fork`+`exec` of `/usr/bin/true`
  from the worker threads. Every result is checked; the program fails loudly
  on any mismatch or missing signal. init runs it only when boot-args hold
  the `stress` token, which `smoke-xnu-smp.sh` passes; a normal userland
  boot runs the other 17 programs and does not spend time on stress.
- Speed-up: measured by the smoke from the stress wall time at 1 and 4 CPUs.
- `Tests/boot/smoke-xnu.sh` runs its T0 boot at `-smp 1` and `-smp 4`.
- Not covered by a smoke yet: panic stopping every CPU and the reset register
  restart, per-CPU timestamp monotonicity across CPUs, and `-smp 4` for the
  other existing boot smokes.
- Host suite (no QEMU, run with a C11 compiler): `Tests/host/acpi-tables`
  gains MADT rules (disabled, duplicate, x2APIC replacement/placeholder,
  type 0 field order, cap 64) - 57 checks pass.

## 7. Kext audit (ADR-372 to ADR-377)

Reviewed: `Kernel/Extensions/Image4`, `Libraries/libpthread/kern` (Pthread),
`Kernel/libapfs` + `Kernel/Extensions/apfs`, `Kernel/Extensions/tmpfs`,
`Kernel/Extensions/IONVMeFamily`, `Kernel/Extensions/ECAMHostBridge`.
Each finding and fix is in its ADR; each fix gets a host test in the suite
that already builds that kext's core (`Tests/host/image4`, `apfs_core`,
`tmpfs_core`, `nvme`) or a new one where none exists.

## 8. Phased delivery and rollback

1. Design + ADRs (this file, ADR-360 to ADR-379). Done.
2. Host-testable platform parsing (MADT rules, type 0 byte order fix) + xnu
   count parity patch (`x86-smp-madt-parity`); roll back by dropping the
   patchseries entry and reverting `acpi_tables.c`. Done.
3. CPU start refusal in the platform (`startPhase2` logs, never panics);
   silent-CPU timeout drop (ADR-365) deferred, see section 5.
4. Kext fixes, each an independent commit that can be reverted alone: Image4
   cache lock done; the other five reviewed with no change (ADR-373..377).
5. Userland stress, smokes, runner `thread=multi`; CI-only, no kernel risk.
6. arm64 (next PR): PSCI `CPU_ON` in `ACPICPU::startCPU`/`VirtualBoardPlatform`,
   per-CPU GICv3 redistributor setup, DT `cpu` nodes, loader `-smp`; design
   only here (section 9).

Riskiest assumption proved first: that xnu's stock `intel_startCPU` +
`ml_processor_register` sequence boots an AP under QEMU `tcg,thread=multi`
with only MADT parity fixed. A 2-CPU boot smoke runs before any stress or
kext work is accepted.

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
ADR-366 `cpus=`/limits. ADR-367 CPU interrupt controller wiring. ADR-368
IPI/TLB. ADR-369 timers/time. ADR-370 disk interrupts. ADR-371 panic/halt/
restart. ADR-372 Image4. ADR-373 Pthread. ADR-374 apfs. ADR-375 tmpfs.
ADR-376 IONVMeFamily. ADR-377 ECAMHostBridge. ADR-378 tests and TCG
multi-thread. ADR-379 arm64 design deferred.
