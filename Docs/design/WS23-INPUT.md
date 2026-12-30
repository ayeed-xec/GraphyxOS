<!-- SPDX-License-Identifier: BSD-2-Clause -->
<!-- Copyright (c) 2026 The GRAPHYX Authors -->

# Input: xHCI, USB HID, and the HID service (WS-23)

How a key press and a click reach the window server's router: a USB host controller drives
the bus, a HID layer parses reports, and ws_hid.h turns them into router input. Design for
step 4 of ADR-400; the kernel-free cores are `ws_xhci_ring.c` (controller rings) and the
descriptor parser `ws_hid_desc.c`, with the suites `Tests/host/skylight_xhci` and
`Tests/host/skylight_hiddesc` (the report-to-input half already has `Tests/host/skylight_hid`).
ADR-463 records the choice and the IOHIDFamily / IOUSBFamily comparison.

## What the design must answer

1. **The controller.** QEMU's `-device qemu-xhci` is an xHCI controller (Intel's public
   "eXtensible Host Controller Interface" specification, revision 1.1 — the same document the
   vendored AppleUSBXHCI of Kernel/Extensions/IOUSBFamily implements against). The driver owns
   the command ring, an event ring, and one transfer ring per endpoint, in memory the
   controller reads by DMA. Our service sits above it and feeds ws_hid.
2. **The devices.** QEMU gives a boot keyboard and a boot mouse over USB HID — the two report
   layouts the public HID 1.11 specification's appendix B pins, which ws_hid.h already
   implements. No descriptor parsing is needed for them; the parser exists for a device that
   declares a report descriptor instead of falling back to its boot protocol.
3. **The service.** One input service per controller; it translates reports and posts them to
   the router (ws_hid.h's functions, ws_router.h's inputs) in arrival order. A report is
   bounded work: ws_hid.h already refuses a malformed report in O(1).
4. **Bounds and time.** Every transfer the controller completes is bounded by the endpoint's
   max packet size from the descriptor; a device claiming a 64 KiB packet gets its descriptor
   refused at enumeration. A keyboard that floods reports cannot slow another device: each
   endpoint's ring is bounded, and a full ring drops the newest report of that endpoint only.

## Options compared (ADR-463)

- **Apple's published IOHIDFamily as our HID layer.** Compared before writing ours, and the
  comparison recorded: IOHIDFamily gives the event-matching machinery (usage pages, button
  and axis remapping, a user client) built on IOKit's IOService and its own event system. What
  our path needs is narrower: boot-protocol reports straight to the router, which ws_hid.h
  already does with a host suite proving it. The event system's generality buys nothing here
  and would import IOKit's scheduler-facing parts. Not taken; the parser keeps its report
  descriptor support so a non-boot device still works.
- **The vendored IOUSBFamily tree (Kernel/Extensions/IOUSBFamily, including AppleUSBXHCI) as
  our controller driver.** It is Apple's code under its own licence, vendored unmodified with
  PROVENANCE recorded, as the repository's rule allows. What it costs: it is an IOKit driver —
  it stands on IOPCIFamily and the IOService lifecycle, and it targets Apple's controllers.
  What our need is: one QEMU xHCI controller now, real ones later. Verdict: not taken as the
  driver we run; kept as the reference for the register programming and the ring layout, which
  is exactly where a second reading of the public xHCI specification catches mistakes. Our
  driver is small, new, and ours; the comparison stays recorded.
- **Our own xHCI driver, rings first.** The command/event/transfer rings are plain memory
  structures with a defined layout (the specification's chapter 6, "data structures"), testable
  on the host without any controller; the register interface is a thin HAL above them, and
  QEMU's controller is the first real target. Chosen.

## The kernel-free cores (written, tested on the host)

- `ws_xhci_ring.c`: the ring layout and the cycle rules of the specification's chapter 6 —
  enqueue and dequeue, link segments, cycle-bit toggling, the TRB types the driver needs
  (transfer, setup, status, normal, event), and the "no room" rule (a full ring reports and
  changes nothing). The suite drives: enqueue to wrap and past a link segment, the cycle bit
  toggling at the link, dequeue advancing on events, a full ring refusing, and every field
  read back as the specification's layout says.
- `ws_hid_desc.c`: the report descriptor parser of HID 1.11's chapter 6 — items (main, global,
  local), report sizes and counts, usage ranges, and the two boot report layouts checked
  against appendix B. Bounded: a descriptor longer than WS_HIDDESC_MAX bytes is refused without
  reading it. Fuzzed: every byte of a descriptor is hostile.

## The kernel part (designed here, written after approval)

The xHCI HAL: the capability, operational and runtime register sets of the specification's
chapter 5 over the cores above — controller reset, context setup, doorbells, and the interrupt
path that a completed transfer becomes. QEMU's controller is the first target; the report path
from there is already tested (ws_hid.h, skylight_hid).

## Budgets

- A keyboard report is 8 bytes, a mouse report 4 to 8; a transfer ring of 256 TRBs holds about
  512 reports of one endpoint. The input path is O(report), with no allocation on the hot path.
- The descriptor parser is O(descriptor bytes), bounded by WS_HIDDESC_MAX (4 KiB) — a hostile
  descriptor cannot take longer.

## How it is tested in QEMU

The boot brings up `-device qemu-xhci -device usb-kbd -device usb-mouse`; a user program
subscribes to the router and prints the inputs. A scripted sequence of QEMU's `sendkey` and
`mouse_move` reaches the program's queue with the right key codes and buttons — the same
inputs the host suite proves from raw reports. Failing: a controller that does not reset, a
device that floods, a descriptor that lies about its length.
