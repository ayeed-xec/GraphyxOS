<!-- SPDX-License-Identifier: BSD-2-Clause -->
<!-- Copyright (c) 2026 The GRAPHYX Authors -->

# IOSurface (WS-21)

The pixel memory of every window: who owns it, how it crosses a process boundary, how the
server counts its users, and what happens when a program dies mid-frame. Design for step 4
of ADR-400; the kernel-free core is `ws_surface.c` with the suite `Tests/host/skylight_surface`.
ADR-461 records the choice.

## What the design must answer

1. **Ownership and lifetime.** A surface lives while at least one send right to it exists
   (use count > 0) or its creator holds it. The creator's death alone does not free it: the
   server may still be reading it for a window that is on screen. When the last use drops,
   the memory returns to the allocator. On the machine the kernel is the counter (the port's
   rights); in the kernel-free core `ws_surface.c` is the counter, and the tests drive it.
2. **Access through ports.** ADD_SURFACE carries a port, not bytes (the transport design,
   WS-20). The server maps the memory through the port once per connection and unmaps at
   disconnect. A program cannot map another program's surface: the map right is derived from
   the same send right the transport already authenticated by audit token.
3. **Limits per program.** A program may hold at most WS_SURFACE_PER_CLIENT surfaces and at
   most WS_SURFACE_BYTES_PER_CLIENT of mapped pixels; the ninth surface of a 4K program is
   refused with WS_ERR_LIMIT, before memory is taken. The server's own total is bounded too:
   refusing a new surface is always better than evicting a live one.
4. **The map contract** (already pinned by ws_server.h and held by the joined suite): the
   mapped memory is `height * row_bytes` bytes at `width` logical pixels of the display's
   scale; `window_layers` must not read past it. The core's map call returns exactly that
   shape or fails.

## Options compared (ADR-461)

- **Kernel object with port-mediated mapping, use counts in the kernel.** The XNU way
  (IOSurface's own kernel service does exactly this). Costs a kernel extension; GRAPHYX's
  Kernel/ tree supports them. Chosen for the machine: the counter is the kernel's, a dying
  holder's rights vanish with it, and a program cannot forge a use.
- **Pure user-space registry in the server, shared memory handed out by fd.** No kernel
  part at all; the server holds the counter. Weaker: a program can close its fd out from
  under a live frame, and the server learns only at the next read fault. Kept as the
  kernel-free core's model — which is exactly what `ws_surface.c` implements and the host
  suite tests — because the failure cases (unmap under the compositor, double unmap, use
  after the last right) can be proven on the host before the kernel part exists.
- **Copy on commit.** Every commit copies pixels into server-owned memory. Simplest and
  safest, but it doubles the bandwidth of every commit: at 1710x1112 scale 2 that is about
  15 MiB per full-window commit — outside the 8 ms compose budget the speed work pinned.
  Not chosen for the steady state; kept as the fallback for a program that sends more
  surfaces than its limit (the server maps the extra ones read-only, copies once, and drops
  the port).

## The kernel-free core (written, tested on the host)

`ws_surface.c`: a registry keyed by surface number per connection, with use counts, map and
unmap, per-client and global byte limits, and the death path (every use of a dead connection
drops; the memory frees when the last use drops). The host suite drives:

- create, map, use, unmap, drop: the memory frees exactly at the last use
- a program dying with its window on screen: the server's use keeps the memory readable
  until the window closes, then it frees
- the per-client count and byte limits refuse with WS_ERR_LIMIT and change nothing
- unmap under a "compositor" read: the reader keeps its view until it is done (the core
  hands out the pointer with a use taken; unmap waits for it)
- double unmap, map of a dead surface, use after last right: refused, no crash

## The kernel part (designed here, written after approval)

A kernel extension in Kernel/Extensions following the IOService families GRAPHYX already
vendors: one IOService per surface, a port per surface, the use count as the sum of send
rights plus the creator's retain, and the byte limit enforced at create. Death notices ride
the same Mach machinery as WS-20. What the kernel adds over the core is exactly one thing:
the counter cannot be forged by user space.

## Budgets

- Per program: 24 surfaces, 96 MiB of mapped pixels (a 1710x1112 scale-2 RGBA surface is
  about 15.2 MiB, so six full-screen surfaces or many small ones).
- Server total: 512 MiB of mapped pixels; beyond that WS_ERR_LIMIT to the requesting
  program only.
- Map and unmap are O(1): a table index, no scan. Death of a program with 24 live surfaces
  drops them all in one pass over its table.

## How it is tested in QEMU

Two user programs over the WS-20 transport: one creates a surface, commits, dies; the other
keeps compositing. Failing: the ninth surface, the byte limit, a map of another program's
surface port. Checksummed picture compare as WS-22's boot test does.
