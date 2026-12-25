<!-- SPDX-License-Identifier: BSD-2-Clause -->
<!-- Copyright (c) 2026 The GRAPHYX Authors -->

# Boot: the minimal QEMU platform GRAPHYX boots on

The device set both CI boots use, what each device is, who owns its driver and which
boot tier may need it. S06 owns the x86_64 side, S07 the arm64 side and S10 the IOKit
family each driver is written against; this spec is the contract between them and
`Boot/`, and the acceptance list for T0.

## Sources

| Id | Source |
|---|---|
| Q1 | QEMU `virt` board, https://www.qemu.org/docs/master/system/arm/virt.html (master, read 2026-12-13) |
| Q2 | QEMU `hw/arm/virt.c` memory map, https://github.com/qemu/qemu/blob/master/hw/arm/virt.c (master, read 2026-12-13) |
| Q3 | QEMU `hw/i386/pc_q35.c`, https://github.com/qemu/qemu/blob/master/hw/i386/pc_q35.c (master, read 2026-12-13) |
| Q4 | QEMU `docs/config/q35-virtio-graphical.cfg`, https://github.com/qemu/qemu/blob/master/docs/config/q35-virtio-graphical.cfg (master, read 2026-12-13) |
| S | `Docs/design/archive/SYSTEM-DESIGN.md`, S04 (bootloader), S06 (x86_64 platform), S07 (arm64 platform), S10 (native drivers) |
| B | `Boot/run.sh`, `Boot/run-xnu.sh`, `Boot/run-arm64.sh`, `Boot/loader/util.c`, `Boot/loader/util-arm64.c` on this branch |
| X | `Kernel/xnu` `osfmk/i386/cpuid.c`, `osfmk/i386/tsc.c`, `osfmk/i386/i386_init.c`, `osfmk/i386/AT386/model_dep.c` (xnu-12377.121.6) |
| M | the firmware memory maps `Boot/loader` prints under QEMU 8.2.2 with OVMF, asserted by `Tests/boot/smoke-xnu-handoff.sh` |

## Behavior

1. The loader's own x86_64 smokes run `qemu-system-x86_64 -machine q35 -cpu max` with
   an OVMF `CODE`/`VARS` pflash pair and the image as `-drive if=ide` (B). `max` is
   for the test kernels only: under TCG it reports the vendor `AuthenticAMD` (M), and
   `cpuid_set_info` panics with "Unsupported CPU" unless the vendor is `GenuineIntel`
   and `cpuid_set_cpufamily` knows the model (X).
1a. XNU itself boots with `Boot/run-xnu.sh`: `-machine q35 -cpu Skylake-Client
   -global ICH9-LPC.disable_s3=1 -device virtio-rng-pci`, serial to a file, and the
   boot arguments `debug=0x4e serial=3 -v keepsyms=1` unless others are given (B).
   - `Skylake-Client` is S06's model. Under TCG it has no CPUID leaf 15H, and stock
     `tsc_init` divides by that leaf's denominator for the Skylake family, so this
     model needs S06's `x86-cpu-vendor` patch, which takes `TSCFrequency` and
     `FSBFrequency` from `/efi/platform` (X). `--cpu Penryn` selects the one family
     whose stock `tsc_init` path needs nothing TCG lacks.
   - With S3 offered, OVMF keeps `0x800000`-`0x8fffff` as ACPI NVS, inside the range
     XNU and its first page tables must occupy, and the loader refuses the placement;
     with S3 disabled the range holds only memory the firmware releases at
     `ExitBootServices` (M).
   - OVMF publishes `EFI_RNG_PROTOCOL` only when the machine has a `virtio-rng`
     device; on `Penryn`, which has neither RDRAND nor RDSEED, it is the loader's
     only source for `/chosen/random-seed` (M).
2. `q35` is the Q35 host bridge with an ICH9 LPC; the LPC forwards every GSI to the
   I/O APIC, and the machine's default NIC is `e1000e` (Q3).
3. The arm64 CI boot runs `qemu-system-aarch64 -machine virt -cpu cortex-a57`, with the
   AAVMF `CODE`/`VARS` pflash pair, one `virtio-blk-pci` holding the raw image, and
   serial to a file (B). `-machine virt,virtualization=on` is used when the hand-off
   needs EL2 (B).
4. `virt` gives the guest two PL011 UARTs, an RTC, a PL061 GPIO controller, fw_cfg,
   PCIe, 32 virtio-mmio transports, and an MSI controller that is GIC ITS when GICv3
   is selected (Q1). GICv3 is what the board in S07 needs (S).
5. On `virt` only two addresses survive a QEMU upgrade: flash at `0x0` and RAM at
   `0x4000_0000`; every other address must be read from the DTB the board generates
   (Q1). QEMU's current values, for cross-checking a DTB that does not parse: GICD
   `0x0800_0000`, GICC `0x0801_0000`, ITS `0x0808_0000`, redistributor `0x080A_0000`,
   UART0 `0x0900_0000`, RTC `0x0901_0000`, fw_cfg `0x0902_0000`, virtio-mmio
   `0x0A00_0000` + `0x200` per transport, PCIe ECAM `0x3F00_0000`, PCIe MMIO
   `0x1000_0000` (Q2).
6. The loader writes its console to COM1 at `0x3f8` on x86_64 and to the PL011 at
   `0x0900_0000` on arm64 (B). Both are the devices in the table below, so T0 needs no
   console driver in the kernel.
7. On arm64 both transports are offered: `virtio-mmio` (Q1) and `virtio-pci`; on `q35`
   the endpoints are PCIe, and QEMU's own guests use `virtio-scsi-pci`,
   `virtio-net-pci`, AHCI at `00:1f.2` and a VGA or ramfb display (Q4).
8. T0 needs nothing above the console: firmware, loader, a static Mach-O and the
   serial line (B, S04). T1 adds, in order, the interrupt controller, the timer, PCIe
   enumeration, one block device and one NIC (S06, S07, S10).
9. Every T1 driver is an IOKit driver in `Kernel/Extensions`, written against the
   family it belongs to, matched by the node the platform expert publishes, and not
   added before that family exists (S10).

## State and formats

| Device | Where (x86_64 / arm64) | Tier | Owner | Found by |
|---|---|---|---|---|
| Serial console | COM1 `0x3f8` / PL011 `0x0900_0000` | T0 | loader, then `IOSerialFamily` | fixed address |
| Interrupt controller | I/O APIC + LAPIC / GICv3 dist+redist | T1 | S06 / S07 | ACPI MADT / DTB |
| Timer | TSC + LAPIC / generic timer | T1 | S06 / S07 | CPUID + MSR / `CNTFRQ_EL0` |
| PCIe host bridge | ECAM from MCFG / DTB `pci` node | T1 | `IOPCIFamily` (S10) | ACPI MCFG / DTB |
| Block | AHCI or virtio-blk | T1 | `IOStorageFamily` | PCI class / virtio device ID |
| Network | e1000e or virtio-net | T1 | `IONetworkingFamily` | PCI class / virtio device ID |

The tier column is the contract: a T0 change may not depend on a T1 row.

## Tests

| Test | Asserts |
|---|---|
| `Tests/boot/smoke-macho.sh` | the loader boots a Mach-O test kernel under `q35` and its output reaches the serial log |
| `Tests/boot/smoke-macho-arm64.sh` | the same under `virt` on arm64 |
| `Tests/boot/smoke-xnu-handoff.sh` | with S3 offered the loader prints the memory map and refuses the placement; with S3 off it stages the kernel, calls `SetVirtualAddressMap`, and the test kernel calls runtime services through the virtual map; `Boot/run-xnu.sh` boots the test kernel on `Skylake-Client` and on `Penryn` with a fresh random seed each time |
| `Tests/boot/handoff-units.sh` | placement classification, arena layout, runtime-region assignment, frequency arithmetic and seed mixing, on the host |
| `Tests/boot/t0` | T0 links as a static Mach-O (`LC_UNIXTHREAD`, no dyld load command) with the stage-1 `ld64`, opens `/dev/console` itself, and is built to exit 42 |

## Open points

- `Skylake-Client` versus `Penryn` for XNU before the `x86-cpu-vendor` patch exists:
  on `Penryn` stock `tsc_init` multiplies `FSBFrequency` by the ratio QEMU reports in
  `IA32_PERF_STS`, which is not the TSC's real ratio, so the kernel would boot with a
  clock at the wrong rate. Settle it by booting XNU on both and reading the TSC
  frequency it prints against the loader's `LOADER tsc` line.
- Whether TCG accepts `+invtsc` on `Skylake-Client` (S04 asks for it); the loader's
  measurement does not depend on it.
- Whether the CI boots should run with `-nodefaults`, so the guest sees exactly the
  table above; today they inherit every default device (Q3, Q4).
- The display: `QEMU_DEVICE=ramfb` exists in `Docs/STATUS.md` because AAVMF has no
  PCI VGA driver. T1 needs no display and the spec keeps it out.
- MSI versus legacy INTx on arm64 (ITS) and on `q35` (MSI-X through
  `IOPCIMessagedInterruptController`): a T1 driver picks one, and the choice belongs
  here once measured.
- Whether `virtio-mmio` is worth supporting on arm64 given the boot already uses
  `virtio-blk-pci` (B).
- Wall-clock source for T1: the `virt` RTC (Q1) or the `q35` ICH9 RTC.
