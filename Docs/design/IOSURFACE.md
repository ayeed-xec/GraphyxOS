<!-- SPDX-License-Identifier: BSD-2-Clause -->
<!-- Copyright (c) 2026 The GRAPHYX Authors -->

# IOSurface

Pixels that several processes and drivers have at once, without a copy (WS-21). The kernel part is
`Kernel/Extensions/IOSurface-kext`, the framework `Frameworks/IOSurface`. Written from Apple's public
documentation of the framework and what the project's probes saw on a Mac (claims 25 to 33 of
[windowserver.md](../spec/windowserver.md)). Nothing is known here of how Apple's works inside, and
where the two could differ it is said below.

## Parts

| Part | What |
|---|---|
| `surface_layout.[ch]` | from the properties to rows, planes, offsets and size, with every overflow and limit. Pure C, the same file in the kernel and in the test on a host |
| `surface_state.[ch]` | seed, locks, use counts by holder, purging. Pure C, no calls |
| `IOSurface.cpp` | one surface: its memory, its layout, its state, its attached values |
| `IOSurfaceRoot.cpp` | the service, and the table of surfaces by number |
| `IOSurfaceClient.cpp` | the connection of one process: what it holds, and what is undone when it ends |
| `Frameworks/IOSurface` | `IOSurfaceRef.h`, `IOSurfaceObjC.h`; one connection for a process |

## What the kernel is the judge of

A surface's memory is made once, by the kernel, and its size, planes and row length never change.
The framework sends properties and gets a layout back; it does not send a layout.

- **Numbers grant nothing** (claim 26). A process finds by number only what it has already, or a
  surface that was made global with the deprecated property. A driver in the kernel finds any.
- **A right does** (claim 25). `IOSurfaceCreateMachPort` gives a send right to an object of the
  kernel, made by `IOUserClient::copyPortNameForObjectInTask`. The kernel looks it up again only
  under that type, so no other port passes for one, and no program can make one. When the last right
  is gone the kernel tells us, and the hold ends.
- **A surface lives as long as it has a holder** (claim 29): a client's reference, a right, a mapping
  or a driver.
- **What a process has done ends with the process**: its references, its use counts, its locks.

## State

Each surface has a page of state that its clients map for reading: seed, in use, and the count of
all processes. So `IOSurfaceGetSeed` and `IOSurfaceIsInUse` make no call. Only the kernel writes it.

Lock, unlock, use and unuse are what a program does for each frame. They go by
`iokit_user_client_trap`, which enters the kernel without a message. A lock and its unlock under QEMU,
two calls each: 142 us by messages and 12 us by traps on arm64, 192 and 45 us on x86_64
(`Tests/boot/smoke-iosurface.sh`).

- The seed rises by one with a lock for writing, and with no other (claim 27).
- A lock keeps nobody out (claim 28). It says when the CPU's work begins and ends. All memory of the
  machines we run on is coherent, so nothing is flushed; a driver whose device is not is told.
- `IOSurfaceGetUseCount` is the process's own count, as the probe saw (O1 8860-8875). The framework
  keeps it, and tells the kernel only of the first use and of the end of the last. A process that
  ends takes its own away and nobody else's.
- In use is a use count, or a right that is somewhere (claim 30, first half). Which of the two it is
  on macOS is open: R160 asks.

## Mapping

A surface is mapped in a process when somebody asks for its address, once, and stays until the
process lets go of it. `kIOSurfaceMapCacheMode` says how. Clients map for reading and writing. **A
client may ask for a surface that it only reads**; the window server does, so no fault of its can
change a program's pixels.

## Purging

`IOSurfaceSetPurgeable` gives the memory away when the machine needs it. Reading memory that is gone
ends a program. So a surface that is in use cannot be made volatile, and the use count of one that
is empty cannot be raised: `kIOReturnNotReady`. The window server raises the count before it maps.

## Values

`IOSurfaceSetValue` and its family carry property lists. The kernel keeps them as it gets them, with
at most 64 KiB for a surface: it neither reads them nor sends them on but to clients that ask. The
properties a surface was made with are not among them and cannot be changed.

## The framework

- **One object for a surface in a process**, however often it is looked up. The table does not keep
  it: a lookup while the last holder lets go waits for that, and then makes a new one. The kernel
  gives all mappings of a surface in one process one address, so two objects would unmap each other.
- `IOSurfaceRef` is the class `IOSurface`, a bridged type of CoreFoundation, which counts its
  references. `+alloc` gives a placeholder, as only the properties say what is made.
- Changing the values reads them, changes them and writes them back with the edition that was read.
  When somebody else was faster it does so again. What does not fit, or is no property list, changes
  nothing.
- **Not yet:** `IOSurfaceCreateXPCObject` and `IOSurfaceLookupFromXPCObject`, because our libxpc has no
  object for a send right; the questions about components and subsampling, because what a Mac answers
  for a surface that was made without that is not known (R161); `IOSurfaceSetOwnershipIdentity`; and
  `NSSecureCoding`. They are not in the headers, so a program that needs one does not build.

## Limits

16384 pixels a side and 32768 bytes a row (claim 32). Without a row length, the smallest multiple of
128 bytes (claim 31). A row length that is asked for is kept if a row fits in it. A pixel format is a
label that nobody checks here (claim 33); whoever draws from it does. The memory is in whole pages of
16 KiB, on both architectures, so a program sees one size everywhere. A process may hold 16384
surfaces, and the memory is on the account of the process that made it while that lives.

## The window server

The right that goes with ADD_SURFACE is opaque to both halves of SkyLight (ADR-653).
The server asks the kernel for its type: a memory entry (`ws_port_memory`), or a surface
(`ws_port_iosurface`), which it looks up, checks against the width, height and row length in the
message, marks as used and maps for reading. It takes one plane of `'BGRA'`, and refuses the rest.
Neither the bytes of the message nor `ws_client.h` changed.

The server does not load the framework: `IOSurfaceConnection.c` and `trap.S`, which speak to the
kernel part, are built into it. The kernel gives one process one mapping of a surface, so the server
keeps a table of the surfaces it has mapped, and unmaps one with its last holder. The bytes count for
each program that gave the surface, as they do for a memory entry.

## Order of the work

1. `surface_layout` and `surface_state` with their host tests and fuzzers.
2. The kernel part, with a test in the manner of `Tests/host/virtio_gpu_driver`.
3. The framework, and `windowserver/drawing`'s lines on a booted GRAPHYX.
4. The window server takes surfaces, and shows one in `Tests/boot/smoke-windowserver-display.sh`.
