<!-- SPDX-License-Identifier: BSD-2-Clause -->
<!-- Copyright (c) 2026 The GRAPHYX Authors -->

# Network: the stack configuration, IONetworkingFamily and the 82574L driver

This spec covers what GRAPHYX has of the network stack after ADR-380: the options of
xnu-12377.121.6 that build sockets, IPv4/IPv6, BPF and Skywalk; the pinned
IONetworkingFamily that turns an Ethernet controller into `en0`; and the clean-room driver for
the Intel 82574L (QEMU's `e1000e`), split into a kernel-independent hardware core and an
`IOEthernetController` kext. Part 1 ends at a booted `en0` with its MAC address and link state;
packet traffic is part 2.

## Sources

| Id | Source |
|---|---|
| X1 | `Kernel/xnu/config/MASTER` (xnu-12377.121.6, pinned in `VENDORS`) |
| X2 | `Kernel/xnu/config/MASTER.x86_64`, `Kernel/xnu/config/MASTER.arm64` |
| X3 | `Kernel/xnu/bsd/conf/files` |
| X4 | `Kernel/make.sh` (x86_64 builds `RELEASE`, arm64 builds `DEVELOPMENT`) |
| A1 | `Manifests/IONetworkingFamily/PROVENANCE`, tag `IONetworkingFamily-188` |
| D1 | Intel 82574L Gigabit Ethernet Controller Datasheet (public), register map, RX/TX descriptor rings, MSI-X and statistics |
| D2 | PCI Express Base Specification, MSI-X capability (capability id 0x11) |

## Kernel network stack (xnu-12377.121.6)

1. `options INET` selects `SOCKETS` and `NETWORKING` (X1 lines 56, 99, 103), and
   `pseudo-device ether`, `loop` and `bpfilter 4` (X1 lines 476, 480, 503). `NETWORKING` is in
   both architectures' configuration lists (X2).
2. There is no separate `INET6` option in this xnu: IPv6 is compiled with `INET`
   (`bsd/netinet6/ip6_input.c ... optional inet`, X3 line 324).
3. BPF is built as `bpfilter` under `inet` (X3 line 164).
4. Skywalk: `options SKYWALK` selector `<skywalk>` (X1 line 85); `SKYWALK_RELEASE`/`SKYWALK_DEV`
   carry `SKYWALK_BASE` (X2 lines 32-34), and `bsd/skywalk/*` is built under `optional skywalk`
   (X3 lines 551-563).
5. x86_64 builds `RELEASE` and arm64 builds `DEVELOPMENT` (X4 lines 20-30).

### What was missing, and where it is fixed

| Gap | Layer | Fix |
|---|---|---|
| arm64 `NETWORKING` did not list `vlan` (x86_64 did) | xnu configuration | `Manifests/xnu/patches/arm64-network-vlan/0001-select-vlan-on-arm64.patch`, series entry `arm64-network-vlan` |
| IONetworkingFamily not vendored | family tree | `Kernel/Extensions/IONetworkingFamily` at `IONetworkingFamily-188` |
| No Ethernet controller driver or `en0` | our kext | `Kernel/Extensions/IO82574L` (`e82574.c` core + `IO82574LController`) |
| PF absent on x86_64 (present on arm64) | not needed for part 1 | left unchanged; noted as open |

`sendfile`, `bond`, `gif`, `stf`, `MULTIPATH`, `remote_vif` and `ifnet_input_chk` remain
x86_64-only; the Ethernet driver does not need them.

## IONetworkingFamily tag

`IONetworkingFamily-188` is the newest published tag (tag object
`41159c9178d626007c1c1ab7a8f9333ce4e9ba14`, commit
`bb910e2b458939f6b1f53c0fa6907f258b431ea4`, tree
`260787527188b4b361d69083cf26a44a7140b7f5`, dated 2026-04-17). It is the release that pairs with
the Darwin 25 / macOS 26 line of xnu-12377.121.6 and needs no API that xnu-12377 lacks.

Licence check of every file before commit (A1):

- 32 files `*.cpp`/`*.h` carry `APPLE_LICENSE_HEADER_START`..`END` under APSL Version 1.1;
  none carry APSL 2.0 or another licence; no file is missing the header.
- `APPLE_LICENSE` at the root is APSL Version 2.0.
- 17 non-source files (project files, `Info.plist`, `English.lproj`, `config/`, `dpkg/`,
  `pbxbuild.data/`) contain no licence text and no prohibited licence name.
- Both APSL-1.1 and APSL-2.0 are allowed by `Tools/ci/licence-policy.txt`; no GPL/LGPL/MPL text
  appears anywhere in the tree.

The tree is vendored whole (no `prune`), with `license = "APSL-1.1 AND APSL-2.0"` in
`VENDORS`, `Manifests/IONetworkingFamily/PROVENANCE`, and every licence-bearing file
fingerprinted in `Tools/ci/vendored-licenses.txt`.

## Driver split (82574L)

The driver is split as IONVMeFamily is (ADR-201):

### Hardware core — `Kernel/Extensions/IO82574L/src/e82574.{h,c}`

Pure C with no kernel headers. It sees the card through callbacks (`read32`, `write32`,
`config_read32`, `config_write32`, `dma_address`, `now_ms`, `sleep_ms`) so the host suite can
substitute a model, and the kext supplies IOPCIDevice and IOBufferMemoryDescriptor.

- Reset: write `CTRL.RST`, wait for the bit to clear, wait for EEPROM auto-read; read MAC from
  EEPROM words 0-2 with signature `0x5A` check, fallback to `RAL/RAH`.
- Link: `STATUS.LU`, `STATUS.SPEED`, `STATUS.FD`; `CTRL` speed/duplex forced bits cleared for
  auto-negotiation; link-change interrupts via `ICR.LSC`.
- Rings: 82574 legacy RX and TX descriptors (16 bytes each); `RDBAL/H/LEN/H/T`, `TDBAL/H/LEN/H/T`;
  ring lengths are multiples of 128 bytes and powers of two; `RDH/RDT`, `TDH/TDT`; wrap at
  descriptor count.
- DMA ordering: descriptor writes complete before the tail register write; status reads after
  descriptor reads (compiler and CPU barriers through host callbacks).
- Offloads in the core: RX checksum status (`IXSM`, `IPCS`, `TCPCS`, `UDPCS`, `VP`), TX
  checksum context descriptor (`DEXT`, `DTYP`, `CSS`/`CSO`, `TUCSS`/`TUCSO`, `IPCSE`/`TUCSE`),
  RX/TX VLAN tag (`CTRL.VME`, `RCTL.VFE`, `VFTA`, TX `VLE` + special field), multicast table
  `MTA` (128 dwords) indexed by the 12-bit slice of the destination address selected by
  `RCTL.MO` (no CRC), `RAL/RAH` exact filters, promiscuous (`RCTL.UPE/MPE`), broadcast accept
  (`RCTL.BAM`), CRC strip (`RCTL.SECRC`). Driver wiring of checksum/VLAN offload is part 2.
- MSI-X: parse capability id 0x11 through config space, enable, program vector entries in the
  table (BIR, offset, address/data), mask/unmask, `IVAR` allocation, `ICR` cause with
  write-one-to-clear, `IMS`/`IMC`, moderation in `ITR` (`0x00C4`) and `RDTR` (`0x2820`).
- The card is untrusted: every descriptor length, index, status and error bit is validated.
  A malformed descriptor or packet drops that one packet and counts it; it never writes out of
  bounds, wraps an index, or stalls the ring. DMA addresses are checked for alignment and
  boundary; buffer lengths are checked against the frame limit and the descriptor's buffer.
- Failure modes: an uncompleted TX descriptor past the watchdog deadline is a hang, recovered
  by reset and ring reinitialization; a reset clears all state; a removed card (reads of
  `0xFFFFFFFF`, writes ignored) marks the core failed and returns error from every entry point.

### Kext — `Kernel/Extensions/IO82574L/src/IO82574LController.{h,cpp}`

`IOEthernetController` subclass matched on `0x8086:0x10D3`. It owns:

- `IOPCIDevice` setup: BAR0 map, bus master, MSI-X allocation and interrupt source; falls back to
  one MSI or legacy IRQ only if no message source exists (the 82574L has MSI-X).
- DMA memory: page-aligned RX descriptor ring, TX descriptor ring, RX buffers (2048 bytes,
  separate cluster or page-backed), MSI-X table mapping.
- `IONetworkInterface` / `IONetworkMedium`; `en0` is named by `IONetworkingFamily` when a
  program asks through the `IONetworkStack` user client, with the MAC from the core's EEPROM
  read and link state from the STATUS/link-change path. `IONetworkStats` is part 2.
- Data path hooks: `outputPacket` -> core TX; interrupt handler -> core `e82574_interrupt` ->
  RX completion -> `IONetworkInterface::inputPacket`; `setMulticastMode`/`setMulticastList`
  and `setPromiscuousMode` -> core MTA/UPE/MPE; `enable`/`disable` -> core start/stop;
  `getHardwareAddress`/`setHardwareAddress` -> RAL/RAH. Packet buffer constraints and
  checksum/VLAN capabilities advertised through `IOEthernetController` getters are part 2.
- Watchdog and teardown: a timer calls the core watchdog; a hang resets and reinitializes the
  rings; `free`/`stop` masks interrupts, stops rings and frees DMA. A card that disappears is
  detected through failed config/MMIO accesses and unpublished cleanly.

### Boot and test surface

- Host suite `Tests/host/io82574l`: card model (MMIO register file, DMA rings, packet FIFO,
  MSI-X table, evolution of link/reset/removal) and deterministic fault injection (wrong
  lengths, reordered completions, hung completion, reset, removed card); built with
  clang and gcc-14 under `-Werror`, ASan/UBSan, and a receive fuzzer.
- Boot smoke `Tests/boot/smoke-network.sh` (part 1 criterion): both architectures boot with the
  kext loaded, `en0` exists with the MAC from the EEPROM contents and the link state QEMU
  reports.

## Open points

- PF on x86_64 and the x86_64-only networking options on arm64 remain disabled.
- Real-hardware link/EEPROM timings cannot be verified without QEMU or hardware; the host
  model proves the state machine and bounds, not electrical timing.
