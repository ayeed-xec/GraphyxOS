<!-- SPDX-License-Identifier: BSD-2-Clause -->
<!-- Copyright (c) 2026 The GRAPHYX Authors -->

# Services/WindowServer (WS-24)

The window server as a system service: the launchd job that starts it, the user it runs as,
the epoch file that makes numbers of one life distinct from another's, and what happens when
it crashes again and again. Design for step 4 of ADR-400. ADR-464 records the choice. The
parts are small; the design is mostly about failure.

## The job

- `Services/launchd` runs one job `com.graphyx.windowserver`, from a job definition in the
  same jobwire format the other GRAPHYX services use (`Services/launchd/src/jobwire.h`). The
  job's program is the server of WS-20: it checks in the bootstrap name
  `com.graphyx.windowserver` (the transport design), then serves.
- The job starts once at boot, after the display service (WS-22) has its boot framebuffer —
  a job that cannot draw starts anyway and stays up with a black frame; the display arriving
  is not worth a crash loop.
- The job runs as the user `_windowserver` (below). Its stdio goes to the launchd log, its
  environment is empty, its working directory is `/`, and its umask is 022.

## The user

- `_windowserver` is a system user without a shell and without a home that anyone logs into:
  created by the service installation, UID from the system range, group of its own.
- What it may touch: its receive right in the bootstrap, `/var/run/windowserver-epoch` (the
  epoch file, below), and nothing else. It holds no device access of its own — the display
  service (WS-22) and the input service (WS-23) are the kernel's; the window server talks to
  them through the same Mach protocol as any client. A compromised window server therefore
  holds the pixels and the input stream, but not the scanout, the bus, or the file system.
- The surfaces (WS-21) it maps stay the property of their programs; the mapping dies with the
  connection.

## The epoch file

- The design pins the mechanism: the epoch is in the top bits of every window number, a new
  life of the server never reuses a number a program still holds, and `/var/run` keeps the
  last epoch; after 127 it starts again at 1.
- The file is one byte: the last epoch. The new server reads it, takes epoch+1, writes it back
  before it answers its first HELLO, and fsyncs. A read failure or a missing file means epoch 1.
  A file that holds something other than a number in 1..127 is treated as corrupt and reset to 1;
  the design's own rule covers the collision risk of the wrap, and ADR-401's token check is what
  actually protects a number: a program presenting a token of a dead epoch gets nothing back.
- The file is not a secret (its content is a small counter) and is not a lock: two servers
  never race, because launchd starts one at a time and the bootstrap name is checked in by
  exactly one.

## Crash loop

launchd already throttles a job that exits repeatedly (the launchd L2 behaviour
`Tests/host/launchd` pins). The design adds what the window server owes its programs while
it is down:

1. The bootstrap name vanishes with the server; a program's next request fails with
   MACH_SEND_INVALID_DEST, which ws_client.h maps to "lost" — the program is told, and no drag,
   held key or frame wait hangs (the design's Restart section).
2. Programs retry their connect on their own backoff (the client half keeps the steps);
   when the server returns, they present their tokens (ADR-401) and take their windows back.
3. If launchd stops restarting (throttle exceeded), the service stays dead and the screen
   freezes on the last frame: no program hangs, because every wait is a Mach receive with a
   timeout on the client side. Recovery is manual (start the job again) until the watchdog
   design of launchd grows one.
4. A server that crashes while holding an open commit keeps no state that outlives it except
   the epoch file: the next life is clean by construction, and the programs' restore rebuilds
   the scene from their side.

## Failure cases

- The epoch file is unwritable (read-only /var/run): the server exits nonzero at once, before
  answering anything — better a clean throttle than a life that hands out numbers it cannot
  distinguish.
- The job is asked to stop (launchd stop): the server answers its clients' connections gone
  (the transport's death notices) and exits; the same restore path as a crash covers it.
- Two job definitions with the same name: launchd refuses the second; the design needs no
  arbitration of its own.

## How it is tested in QEMU (planned; boot tests not written yet)

Boot, then the host of the boot tests the design's Done list names: the server is up as
`_windowserver`, `kill -9` on it makes launchd start a new one with the next epoch (read the
epoch file before and after), and the same windows come back through the programs' restore.
The crash loop: kill it five times in a row inside launchd's window and read the throttle
behaviour from launchd's log.
