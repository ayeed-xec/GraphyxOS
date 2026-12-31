<!-- SPDX-License-Identifier: BSD-2-Clause -->
<!-- Copyright (c) 2026 The GRAPHYX Authors -->

# Input: xHCI, USB HID, and the HID service (WS-23)

How a key press and a click reach the window server's router: a USB host controller drives
the bus, a HID layer parses reports, and ws_hid.h turns them into router input. Design for
step 4 of ADR-400. The kernel-free core written so far is the controller ring core
`Kernel/Extensions/IOUSBXHCI/src/ws_xhci_ring.c`, with the suite `Tests/host/skylight_xhci`
(the report-to-input half already has `PrivateFrameworks/SkyLight/src/server/ws_hid.c` and
`Tests/host/skylight_hid`). The report-descriptor parser `ws_hid_desc.c` is not written yet;
its suite `Tests/host/skylight_hiddesc` is planned for a later step.
ADR-463 is **Proposed** and records the IOHIDFamily / IOUSBFamily comparison without deciding.

## What the design must answer

1. **The controller.** QEMU's `-device qemu-xhci` is an xHCI controller (Intel's public
   "eXtensible Host Controller Interface" specification, revision 1.1 — the same document the
   vendored AppleUSBXHCI of Kernel/Extensions/IOUSBFamily implements against). The driver owns
   the command ring, an event ring, and one transfer ring per endpoint, in memory the
   controller reads by DMA. Our service sits above it and feeds ws_hid.
2. **The devices.** QEMU gives a boot keyboard and a boot mouse over USB HID — the two report
   layouts the public HID 1.11 specification's appendix B pins, which ws_hid.h already
   implements. No descriptor parsing is needed for them; the parser is planned for a device
   that declares a report descriptor instead of falling back to its boot protocol.
3. **The service.** One input service per controller; it translates reports and posts them to
   the router (ws_hid.h's functions, ws_router.h's inputs) in arrival order. A report is
   bounded work: ws_hid.h already refuses a malformed report in O(1).
4. **Bounds and time.** Every transfer the controller completes is bounded by the endpoint's
   max packet size from the descriptor; a device claiming a 64 KiB packet gets its descriptor
   refused at enumeration. A keyboard that floods reports cannot slow another device: each
   endpoint's ring is bounded, and a full ring drops the newest report of that endpoint only.

## Options compared (ADR-463, Proposed)

ADR-463 was rewritten as **Proposed** after the earlier rejection reasons were found false:
IOHIDFamily and IOGraphics are APSL-2.0, which ADR-17 allows, and our xnu already runs Apple's
published IOKit families (IOPCIFamily, IOStorageFamily, IONetworkingFamily, IOUSBFamily).
Two families remain open; neither is decided here:

- **Option A — Apple's published IOHIDFamily with our own xHCI driver below it**, as our
  NVMe driver (IONVMeFamily) sits below IOStorageFamily and our 82574L driver (IO82574L)
  sits below IONetworkingFamily. Missing parts: IOHIDFamily (46,901 lines / 1,859,728 bytes),
  IOHIDSystem (25,836 / 896,240), HID (10,367 / 324,714), IOHIDLib (6,548 / 237,890) and
  IOHIDEventSystemPlugIns (9,489 / 340,223) are not vendored; IOReportFamily and
  CoreAnalyticsFamily, its published dependencies, are not in Kernel/Extensions; our own xHCI
  driver below it has only the ring core (the register HAL, context setup, doorbells and
  interrupt path are not written); `ws_hid_desc.c` and its suite are not written yet; no
  QEMU probe runs. Programs on macOS use IOHIDSystem (`IOHIDPostEvent`,
  `IOHIDSetMouseLocation`, `IOHIDSetCursorEnable`, `IOHIDGetButtonEventNum` over the
  IOHIDSystem user client) or IOHIDEventSystem (`IOHIDEventSystemClientCreateSimpleClient`,
  `IOHIDEventSystemClientCopyServices`), and `IOHIDManagerCreate`/`IOHIDManagerOpen` for
  devices.
- **Option B — our own input family.** Existing parts: `ws_hid.c` (578 lines / 16,114 bytes)
  with `Tests/host/skylight_hid`, and `Kernel/Extensions/IOUSBXHCI/src/ws_xhci_ring.c` (158
  lines / 5,131 bytes) with `Tests/host/skylight_xhci` (3,464 checks). Missing parts: the
  xHCI register HAL, the HID descriptor parser (planned), the input service, and — for
  programs that call IOHIDSystem or IOHIDEventSystem — compatible user clients carrying
  those entry points. No kernel code is written before owner review.

## The kernel-free cores (written, tested on the host)

- `Kernel/Extensions/IOUSBXHCI/src/ws_xhci_ring.c`: the ring layout and the cycle rules of
  the specification's chapter 6 — 4 segments of 64 TRBs, each ending in a written Link TRB
  (type 6); only the link from the last segment back to the first has Toggle Cycle set; the
  TRB types are Normal 1, Setup 2, Data Stage 3, Status 4, Link 6, Transfer Event 32 and Port
  Status 34. The consumer reads a TRB only when its Cycle bit matches the consumer's cycle,
  so an event ring the controller writes directly is read correctly. The suite
  `Tests/host/skylight_xhci` drives: every segment's Link TRB at create and after a full
  ring, the cycle flipping only at the wrap link, enqueue and dequeue across segments and
  past the wrap, a full ring (252 data TRBs) refusing and changing nothing, an event ring
  written raw and read by cycle bit across a wrap, and a hostile ring leaving a second ring
  intact.
- The report-descriptor parser `ws_hid_desc.c` is not written yet and its suite
  `Tests/host/skylight_hiddesc` is not written yet; the planned parser will have a fixed
  4 KiB bound and its descriptor bytes will be treated as hostile.

## The kernel part (designed here, written after approval)

The xHCI HAL: the capability, operational and runtime register sets of the specification's
chapter 5 over the ring core — controller reset, context setup, doorbells, and the interrupt
path that a completed transfer becomes. QEMU's controller is the first target; the report path
from there is already covered by the host suite `Tests/host/skylight_hid` (ws_hid.c).

## Budgets

- A keyboard report is 8 bytes, a mouse report 4 to 8; a transfer ring of 252 data TRBs (4
  segments x 63, one Link TRB per segment) holds up to 252 reports of one endpoint. The input
  path is O(report), with no allocation on the hot path.
- The planned descriptor parser is O(descriptor bytes), bounded by a fixed 4 KiB limit — a
  hostile descriptor cannot take longer.

## How it is tested in QEMU (planned; the probe is not written yet)

The probe will boot with `-device qemu-xhci -device usb-kbd -device usb-mouse`; a user
program subscribes to the router and prints the inputs. A scripted sequence of QEMU's
`sendkey` and `mouse_move` reaches the program's queue with the right key codes and buttons —
the same inputs the host suite `Tests/host/skylight_hid` proves from raw reports. Failing: a
controller that does not reset, a device that floods, a descriptor that lies about its
length.
