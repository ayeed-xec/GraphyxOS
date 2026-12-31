<!-- SPDX-License-Identifier: BSD-2-Clause -->
<!-- Copyright (c) 2026 The GRAPHYX Authors -->

# W2d design: arm64 on more than one processor

ADR-570 to ADR-579. This document is the design; the ADRs record the decisions. It
replaces section 9 of `design-smp-x86_64.md`, which was written before xnu's arm64
start was read. Paths without a folder are in `Kernel/xnu`.

## 1. What section 9 had wrong

| It said | What xnu does |
| --- | --- |
| The loader writes the count and the MPIDRs into boot args | xnu reads `/cpus` of the Apple device tree and nothing else (`ml_parse_cpu_topology`, `osfmk/arm64/machine_routines.c`) |
| `ACPICPU::startCPU` starts a processor | arm64 has no ACPI. xnu calls `IOPMGR::enableCPUCore`, which is the board's `VirtBoardPMGR` |
| PSCI goes over SMC and xnu passes a context id | The device tree names the conduit (`hvc` here), and xnu passes only the address of its reset vector |
| A processor that refuses or is silent is logged and left out by the kext | Too late: xnu has counted it, and panics when it does not come (section 4) |
| ARE has to be enabled for the others | The firmware and `pe_fiq.c` have done that. What is missing is group 1 of the CPU interface, which each processor has for itself (section 6) |
| xnu keeps an offset of the clock for each processor | It does not: `CNTVCT_EL0` is one system counter |
| `VirtualBoardPlatform` publishes the nubs | `IODTPlatformExpert` does, from `/cpus` |

## 2. Who does what

As on Apple's machines, iBoot describes the hardware, IOKit drivers own the interrupt
controller and processor power, and xnu decides everything else. The loader is our iBoot.

| Step | Owner | Where |
| --- | --- | --- |
| Which processors there are, and that each one starts | loader | `Boot/loader/adt-arm64.c`, `cpu-arm64.c` |
| Logical ids, `cpus=`, per-processor memory | xnu | `ml_parse_cpu_topology`, `cpu_data_startup_init` |
| The order: all registered, the boot processor up, then the others at the same time | xnu | `cpu_boot_thread`, `iokit/Kernel/arm/AppleARMSMP.cpp` |
| Power on | `VirtBoardPMGR` | PSCI `CPU_ON` with the address that xnu gives |
| MMU, stacks, the wait for the first interrupt | xnu | `start.s`, `cpu.c`, `processor_boot` |
| Redistributor, group 0, the timer's PPI | xnu | `pexpert/arm/pe_fiq.c`, on the processor itself |
| Group 1, interprocessor interrupts, private interrupts | `GICv3` | sections 5 and 6 |
| TLB shootdown | xnu | broadcast `TLBI ...IS`, no interrupt |
| Clock and timers | xnu | `CNTVCT_EL0` and PPI 27 of each processor |
| Idle | xnu | `WFI`; `VirtBoardPMGR` adds nothing |

Everything xnu needs to know is in the tree before it runs. There is no race with the
lock-down of its read-only data as on x86_64 (ADR-367).

## 3. The loader describes the processors (ADR-571)

For each child `cpu@` of `/cpus` in the FDT, in its order, that is not disabled, there is a
node `/cpus/cpuN` with

- `reg`: the affinity bits of the MPIDR. It is **not** an index: QEMU's GICv3 machine numbers
  16 processors in a cluster, so processor 16 is `0x100`;
- `cpu-id`: N, dense from 0, in the tree's order;
- `state`: `running` for the processor the loader runs on, found by its own `MPIDR_EL1` and
  not by its place in the tree; `waiting` for the others;
- `interrupts`: section 5.

xnu gives logical ids in the same order but leaves some out with `cpus=`, so nothing may
take `cpu-id` for a logical id.

Not described, with a line in the log for each:

- a processor whose affinity xnu's board cannot hold: Aff3 or Aff2 not zero, Aff1 above 1,
  Aff0 above 15. xnu asserts those limits, and a RELEASE kernel has no asserts. An SGI
  reaches Aff0 above 15 only through a range selector the GIC may lack;
- one with an affinity seen before;
- one whose `enable-method` is not `psci`;
- one that does not start (section 4).

A tree that does not name the processor the loader runs on is refused.

## 4. A processor that does not start (ADR-572)

xnu cannot go on without a processor that it has counted. `processor_boot` starts them, and
`processor_wait_for_start` panics after its time is up; the topology, the per-processor
memory and the scheduler's sets are fixed long before. ADR-365 left two ways for x86_64: a new
state in the scheduler, or a test of each processor before it is registered. On Apple's
machines it is the second: the tree has only processors that work, and harvested cores "do
not show up in the DT" (`IOPlatformExpert.cpp`, `createNubs`). So here the loader makes the test.

While boot services still run, the loader calls PSCI `CPU_ON` for every processor but its
own, with the address of a stub. The stub runs with the MMU off, writes a word with its
exception level to a cache line of its own, and calls `CPU_OFF`. The loader waits until each
word is there **and** `AFFINITY_INFO` says OFF, for two seconds in all, so that the
kernel's `CPU_ON` finds the processor off. Then:

| Answer | Result |
| --- | --- |
| The word at EL1, then OFF | in the tree |
| `CPU_ON` refused | left out, with the PSCI error |
| No word, or never OFF | left out as silent |
| The word at another level than EL1 | left out: xnu has no code for a start at EL2 |

The order of the log is the order of the tree. The page with the stub and the words lies below
the kernel's `physBase`, which is memory xnu never uses, so a processor that wakes up later
runs the stub, writes its word where nobody looks any more, and turns itself off. If there is no such
memory, the loader leaves the others out and says so.

Memory: the loader writes the stub with caches on and cleans it to the point of coherency; the
stub writes with caches off; the loader invalidates the line before each read. No line is
written by both sides.

What remains: a processor that answers the loader and then fails under the kernel ends in
xnu's panic, which names it. That is a fault of the machine after its test, as on a Mac.

## 5. A private interrupt belongs to a processor (ADR-574)

Each cpu node names two SGIs and the PPI of its PMU. `IOInterruptController` has one handler
for a vector, and xnu panics when the second processor cannot register its interprocessor
interrupts. Sharing the vector, as for a level interrupt of two devices, would call the
handler once for every processor on each of them, and disabling one source would disable
another's.

Apple's controller gives every processor's interprocessor interrupt a number of its own in
the tree. We do the same. INTID *i* below 32 of processor *n* has the number `1024 + 32n + i`;
`n` is `cpu-id`. Numbers below 1020 are SPIs and equal their INTID, as before. `GICv3` has a
table with, for each logical id, the MPIDR, the redistributor and the first of its 32 numbers,
filled at start from the nubs, because interrupt code cannot take the registry's locks. The
handler turns an INTID below 32 into the number of the processor it runs on.

## 6. The interrupt controller on each processor (ADR-575)

- `ICC_BPR1_EL1` and `ICC_IGRPEN1_EL1` are registers of one processor. `GICv3` set them only
  where it started, so no other processor would ever take an IRQ, and with it no
  interprocessor interrupt. The driver registers for xnu's `CPU_BOOTED` event
  (`cpu_event_register_callback`), which `PE_cpu_machine_init` sends on the new processor
  before its first interrupt to itself, and enables the group there. The same event comes
  when a processor returns after it was taken offline.
- **After the acknowledge.** Reading `ICC_IAR1_EL1` makes an SGI no longer pending, but the
  read alone does not order what follows. An interprocessor interrupt says that there is work
  in memory; the handler may read that memory early, find nothing, while a second interrupt
  sent before the acknowledge took effect was merged with the first. `DSB SY` and `ISB` follow the
  read, as the architecture's programming guide for the GIC asks.
- **Before the send.** `DSB ISHST` before `ICC_SGI1R_EL1` stays, and `ISB` after it.
- **Private enables.** A write to `GICR_ICENABLER0` has effect when `GICR_CTLR.RWP` is 0; the
  driver waits for it, as it does for the distributor.
- `cancelDeferredIPI` stays empty: an SGI cannot be taken back, and xnu allows for a deferred
  interrupt that comes anyway.

## 7. Power (ADR-576)

`VirtBoardPMGR` fills a table of the MPIDRs when it starts. A PSCI result is a signed 32-bit
number in `W0`; the driver read `X0` as 64 bits, where a refusal is a large positive number. A
refusal by `CPU_ON` in the kernel is logged with the processor and the reason, and then xnu's
panic follows (section 4). `CPU_OFF` for sleep is xnu's own call.

Halt, restart and the restart after a panic are `SYSTEM_OFF` and `SYSTEM_RESET`, which stop
every processor from any of them.

## 8. xnu's board (ADR-573)

`VIRTBOARD.h` gets `HAS_CLUSTER`, and `MAX_CPU_CLUSTERS` becomes 2. Without `HAS_CLUSTER`,
`reset_vector` compares only Aff0 with the physical ids, so processor `0x100` would take the
data and the stack of processor 0. 32 processors in two clusters of 16 fill `MAX_CPUS`, which
stays 32. It is the only change to xnu, in the patch that adds the board.

## 9. What does not change

- SPIs and message interrupts go to the boot processor, as ADR-370 has it for x86_64.
- xnu's machine-independent code, the scheduler (one set, no kinds of processor) and the
  time-outs.

## 10. Proof (ADR-579)

| What | How |
| --- | --- |
| Reading the FDT: 1, 2, 4, 8, 18 processors, a boot processor that is not first, every refusal | `Tests/boot/fdt-adt.sh` on trees from QEMU |
| 1, 2, 4, 8, and 4 many times, `/bin/stress`, the speed-up | `Tests/boot/smoke-xnu-smp.sh` |
| Every program of the userland image on 4 | `Tests/boot/smoke-userland.sh` |
| Disk, APFS and network on 4 | their smokes |
| MPIDRs `0x101 0x100 0x1 0x0` in that order, started on `0x0` | `Tests/boot/smoke-xnu-arm64-cpus.sh`: an edited tree on an 18-processor machine |
| A processor that PSCI refuses, one that is silent, one the board cannot hold | the same boot: `0x102` is in the tree only, `0x2` is held by QEMU's debugger port, `0x200` is out of range |
| `cpus=2` of those 4 | its second boot |
| Power off, restart, panic | QEMU's exit and the log of the boots above |

QEMU's TCG on an x86_64 host gives the guest an order of memory accesses that is stronger than
Arm's. A passing test here does not show that a barrier is not missing. The barriers were
therefore reviewed by reading (ADR-578), and hardware or an arm64 host still has to confirm it.

## 11. Rollback

One processor is a tree with one `cpu@`, and the path is the same. `cpus=1` starts one of many.
