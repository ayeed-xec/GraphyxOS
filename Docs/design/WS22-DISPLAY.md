<!-- SPDX-License-Identifier: BSD-2-Clause -->
<!-- Copyright (c) 2026 The GRAPHYX Authors -->

# The display (WS-22)

How the window server's composed frame reaches glass: the boot framebuffer first, a real GPU
device later. Design for step 4 of ADR-400; the kernel-free core is `ws_display.c` with the
suite `Tests/host/skylight_display`. ADR-462 records the choice and the IOGraphics comparison.

## What the design must answer

1. **The first display is the boot framebuffer.** The loader fills `boot_args.Video`
   (`Boot/include/boot_args.h`: base address, row bytes, width, height, depth) and the kernel
   service exposes it as the display 1 of `ws_server.h`'s `begin_frame`. No driver, no probe:
   the machine put the pixels somewhere and told us where. This is what QEMU boots today.
2. **The service, not the compositor, owns the scanout.** `ws_display.c` is the boundary: the
   server composes into a buffer `begin_frame` hands out, `end_frame` returns it, and the
   display service decides when the glass shows it (the pacer's target, ws_pacer.h). The
   compositor never touches device memory.
3. **virtio-gpu is the second display.** When a real scanout device exists (virtio-gpu-pci in
   QEMU, a real GPU on the machine), the same service lists both displays and the compositor
   sees two `begin_frame` targets. The boot framebuffer stays display 1; the device becomes
   display 2 with its own mode list.
4. **A boot test that adds a display changes no existing boot test.** `Boot/run-xnu.sh` and
   `Boot/run-xnu-arm64.sh` have no display today; the plan is a separate `Boot/run-xnu-video.sh`
   that passes the same arguments plus `-device virtio-gpu-pci` and the checksummed picture
   test. The existing scripts keep passing byte for byte.

## Options compared (ADR-462)

- **Apple's published IOGraphics release as the display family.** Checked against ADR-17 and
  our needs before writing our own; the comparison, recorded: IOGraphics is Apple's IOKit
  graphics family (IOFramebuffer and friends), published as source in the vendorable releases.
  What it gives: the family shape (a framebuffer nub with mode enumeration, scanout control,
  and a user client), the power management hooks, and the interfaces IOKit programs expect.
  What it costs: it rides on IOKit's IOService/IOCommandGate machinery and libkern allocation
  rules that GRAPHYX's kernel does not yet have in full, and its user client speaks IOKit's
  own wire format, not our Mach protocol — the window server would map through it but still
  need our own path for surfaces (WS-21). What our needs are: one boot framebuffer now, one
  virtio-gpu device later, a mode list, and the ws_server.h begin/end contract. Verdict: the
  family shape is taken as the model (a nub per display, modes, a user client), the code is
  not taken — it does not fit ADR-17's five licence families and would import half of IOKit
  for one scanout. Our kernel framebuffer service keeps the IOGraphics *shape* at a fraction
  of the surface area, and the comparison stays recorded here for the next decision.
- **The framebuffer as just memory in boot_args, no service.** The compositor writes the
  boot framebuffer directly. Cheapest and what the boot test can do first, but it breaks the
  ownership rule above the moment a second display exists, and it puts device memory into a
  host test. Kept only as the loader's setup step: the loader fills boot_args.Video; the
  service reads it.
- **A kernel extension per GPU from the start.** Right shape for the machine, wrong order for
  the work: the service and its host tests are provable now, the drivers wait for the machine.
  The service is designed so a driver plugs in as a second provider behind the same interface.

## The kernel-free core (written, tested on the host)

`ws_display.c`: a display list built from a boot-video record and any providers that
register, the begin/end contract of ws_server.h, mode enumeration, and the pacer target
stepping. The host suite drives:

- boot display 1 from a boot_args.Video record: right shape, right row bytes, mode list
- begin/end: the buffer handed out is the one returned; a failed compose keeps the old frame
- a second provider registering: two displays, the boot one still display 1, each with its
  own modes and its own pending frame
- unregistering a provider mid-run: the display leaves the list, the others keep going
- the pacer target steps only when a frame was shown

## The kernel part (designed here, written after approval)

A kernel framebuffer service following the IOGraphics family shape: one service per display,
a provider interface a virtio-gpu driver implements, the boot framebuffer as the first
provider, mode list and scanout flip as the two calls, and the surface mapping of WS-21 for
the buffer. The QEMU probe brings up `-device virtio-gpu-pci`, lists the two displays, and
shows a checksummed test picture on each.

## Budgets

- 1710x1112 at scale 2, 32 bits: 15.2 MiB per full frame; the compose budget (8 ms worst
  case, the speed work's number) leaves the scanout flip at microseconds — the flip is a
  register write or a page flip, never a copy.
- The service holds no pixel memory of its own: the compositor's buffer is the scanout
  source, and a failed flip just leaves the last frame on glass.

## How it is tested in QEMU

`Boot/run-xnu-video.sh`: the existing boot plus `-device virtio-gpu-pci`, ramfb for the boot
framebuffer, a user program that draws a checksummed test picture through the server (the
same picture the host suite composes), and the checksum read back through the virtio-gpu
DMA region. Failing: no boot video, a provider that dies mid-run, a flip that does not take.
