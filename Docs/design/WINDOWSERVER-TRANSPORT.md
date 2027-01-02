<!-- SPDX-License-Identifier: BSD-2-Clause -->
<!-- Copyright (c) 2026 The GRAPHYX Authors -->

# The window server's transport

How the two halves of SkyLight reach each other over Mach (WS-20). The protocol itself is
`ws_wire.h`, and what the halves expect of the transport is in `ws_server.h` and `ws_client.h`.
Why each thing is as it is: ADR-650 to ADR-655. The kernel's behaviour named here was read in
`Kernel/xnu/osfmk/ipc` (xnu-12377.121.6); the boot test checks each of the points marked **[K]**.

## Parts

All of it is in `PrivateFrameworks/SkyLight/src/transport`, the only directory of SkyLight that
includes system headers.

| File | What |
|---|---|
| `ws_port_message` | the three messages below: written, and read with every check. No calls |
| `ws_port_memory` | the memory of a surface: made by a client. `ws_port_mapping.h`: mapped and unmapped by the server |
| `ws_port_iosurface` | the same for an IOSurface (WS-21, [IOSURFACE.md](IOSURFACE.md)); the server's half only |
| `ws_port_server` | `struct ws_server_host`'s `send`, `map_surface`, `unmap_surface`, `during_frame`; connections; the loop |
| `ws_port_client` | `struct ws_client_host`; connecting, and connecting again; a turn for a program that waits by itself and one for its run loop |
| `ws_port_displays` | the other callbacks: which buffer a frame is drawn in, when it is sent, displays that come, change and go (ADR-656, ADR-657) |
| `ws_port_device` | what `ws_port_displays` asks of one display, by IOKit's messages |

The program, `Services/WindowServer` (ADR-658), joins the server's parts. `ws_port_client`,
`ws_port_memory`, `ws_port_message` and the client half are SkyLight.framework (ADR-662).

## A connection

```
 client                                                   server
 M  one receive port for its life                         S  receive port of the service
                                                          C  receive port, one a connection
      -- CONNECT to S, carries a send right to M -->
                                                          identity from the audit token;
                                                          checks M; ws_server_connect; makes C
      <-- ACCEPT to M, carries a send right to C --
      -- HELLO to C, and all that follows -->             the token must be the CONNECT's
      <-- WELCOME to M, and all that follows --
```

- One protocol message is one Mach message, inline, with nothing between the Mach header and the
  bytes. ADD_SURFACE has one port descriptor before them, the right to the memory.
- CONNECT and ACCEPT carry a version of the transport, and ACCEPT a status: a program past its
  limits, or of a user who has not the screen, is told so, and its client half asks again later.
- **Until a message comes on C with the CONNECT's audit token, the server sends nothing to M but
  the ACCEPT.** A program can put somebody else's port in its CONNECT. It gets that port one message
  that nobody there understands, and no more: only who receives on M learns C.
- **Both directions end by the rights.** Each end holds one send right to the other's port and
  nothing else does. The client lets C go, or dies: the server gets NO_SENDERS for C. The server lets
  M go, or dies: the client gets NO_SENDERS for M. Both come behind every message sent before **[K]**,
  so nothing is lost at an end and nothing of an old connection comes after it.
- The client uses the same M again for the next connection, since the program has it in its event
  loop. It does so only after NO_SENDERS, so messages of two connections never mix.
- A CONNECT waits in S while there is no server: launchd keeps the receive right. If S dies with
  the message in it, the right in it dies too, and that is again NO_SENDERS.

## What a hostile client can send

Every message ends in `mach_msg_destroy`; what the server keeps is first taken out of it. So one
rule covers every right and every byte of memory in it, known to us or not.

| Sent | What happens |
|---|---|
| To C: another shape than the ones above, a reply port, a right too many or too few, a right to receive, memory out of line, an id of ours that is not for C | destroyed; disconnected |
| To C with another audit token than the CONNECT's | the same: the client gave its right away |
| A notification that the kernel did not send | the same. The kernel's token is all zero, and no process has pid 0 |
| Longer than 64 KiB | the kernel keeps it back (`MACH_RCV_LARGE`) and says on which port **[K]**; the port is destroyed with it |
| To S: anything but a CONNECT | destroyed |
| In CONNECT: a dead right, one to a port the server receives on, one it has already, or one that is no plain message queue (a kernel object as a semaphore is one, or a timer) | refused, nothing is ever sent to it |
| A surface whose memory is in many pieces (`MAP_MEM_VM_SHARE` of a range whose pages differ) | refused before it is mapped, see below |

The line about CONNECT is not a formality. A task that sends an ordinary message to a kernel object, or
in some cases to a timer, is ended by the kernel with a guard exception when it says that it means a
queue (`MACH64_SEND_MQ_CALL`, which `mach_msg` adds on macOS) **[K]**. So the type of the port is
asked for (`mach_port_kobject`) before anything is sent to it. A program asks the same of the right
in an ACCEPT.

## Sending

- The server sends with a timeout of 0. When M's queue is full the kernel gives the message back and
  arms a SEND_POSSIBLE request (`MACH_SEND_NOTIFY`), which the server made when it accepted M. That is
  WS_SEND_FULL; the notification is `ws_server_writable`, after the request is made again. The same
  request tells when M dies. Any other failure is WS_SEND_GONE.
- When M dies its name in the server gets one reference more, for the notification, whether or not
  that is ever read **[K]**. The end of M's sender can be read first, and then C goes with the
  notification in it. So a right whose room was watched is ended with all its references
  (`ws_port_forget`): first the request is taken back, then what is left is counted.
- Both notifications of a connection come to its own C. So they are found without a table, take their
  turn with its messages, and vanish with C: none can come late and name a port of another
  connection.
- The client sends the same way. What does not fit it keeps, in order, and sends on SEND_POSSIBLE:
  `ws_client` has no FULL. The queue is bounded by what `ws_client` lets wait for an answer.
- C takes 16 messages, 1 MiB of the kernel's memory at most. M takes 256.

## The loop

One thread. All ports of the server are in one port set. Those that must not wait, which are
input, a display's completions and the timer, are also in a second one, and those of input in a
third.

```
 forever:
     take everything from the urgent set, without waiting
     compose if ws_server_wake_time has come
     take one message from the whole set; wait for it when nothing is due
     disconnect who is to go
```

The kernel takes from a port set in turn: a port that gave a message goes behind the others
**[K]**. So a program that sends without end gets one message for each of everybody else's.
`during_frame` takes from the set of input alone, for nothing else may be handed on then. The wait ends by an `mk_timer` in the urgent set
and not by a timeout of the receive, which counts whole milliseconds.

## A program's run loop

`ws_port_client.h` says what a program does: a CFRunLoop source of version 1 for the port, and a timer
for `ws_port_client_wake_time`. The run loop takes each message from the port and gives it to
`ws_port_client_take`.

| | message in the port | the client half has no room |
|---|---|---|
| `ws_port_client_turn` | received here | the message is held; nothing more is received |
| `ws_port_client_take` | the run loop has received it | it is held, and up to 256 that come later are kept behind it; the wake time is 10 ms away |

Events, and then the end of a connection, are handed on in the order in which they came.

## Limits

| What | Limit | Where |
|---|---|---|
| Connections: one program, one user, all | 8, 3072, 4096 | `ws_server_connect` |
| Mapped bytes of one program, over all connections, whole pages | half of the memory of the machine, or what the configuration says | `ws_port_server` |
| Windows: one program, one user, all | 4096, 12288, 16384 | `ws_server` |
| Surfaces: one program over all connections, one user, all | 12288, 24576, 32768 | `ws_server` |
| Windows in lists not yet all sent, one user | 262144 | `ws_server` |
| Messages waiting to be read | 16 a connection | the kernel |
| Messages a run loop took that wait for room | 256, then the connection ends | `ws_port_client` |

A program is a pid with its pid version: a pid that is used again, and a process after `exec`, is
another program. A connection that was not greeted yet counts. One whose place a HELLO took counts no
more, and the transport lets go of it at the end of that turn (`replaced`).

Who may connect at all is the host's to say, by the user in the audit token (`admits`). The service
lets in root and the owner of `/dev/console` (ADR-661).

## The memory of a surface

The wire carries one send right beside ADD_SURFACE and says nothing about what it is. The server
asks the kernel for its type and has a function to map each type it knows: a memory entry, and an
IOSurface's port (WS-21). What follows is about the first; for the second, see
[IOSURFACE.md](IOSURFACE.md).

- The client makes an entry of its own memory that allows only reading. The server maps it reading
  only, and the kernel refuses a size past the entry's.
- After that nothing the client does can make the server's read fail, except with two kinds of
  memory, and the server refuses both: a file's, which can be cut short, and purgeable memory, which
  can be emptied under a debug option. Anonymous memory cannot become either later. It is checked
  over the whole range after mapping, before anything is read.
- An entry can stand for a range of a map, of as many pieces as its maker likes, and each piece would
  be one of the server's map. 64 MiB in 16384 pieces stopped the server for 1.9 s in QEMU (x86_64),
  and 1 ms when whole. So the kernel is asked first: `mach_make_memory_entry_64` with `MAP_MEM_ONLY`
  and the entry as parent changes nothing, takes the same time for all, and refuses an entry that is
  not one object. After that the mapping is one region, or it is refused.
- What is left is the kernel's: who lets go of the last right to such an entry waits until its pieces
  are freed. The server refuses those 16384 pieces in 9.5 ms, and the program made them in 40 ms
  (arm64, 4096 pieces: 4.8 and 23 ms). Every receiver of rights has this; the maker pays more.

## Tests

- `Tests/host/skylight_transport`: this code against a model of the kernel's ports and of the surface
  driver, with every
  allocation and every kernel call failing in turn, hostile messages, and fuzzing. The model counts
  rights, so each test ends by proving that none is left. All of it runs twice, the second time with
  programs that receive as a run loop does.
- `Tests/images/windowserver`: the script of `skylight_joined` with the server and the programs in
  processes of a booted GRAPHYX. It is run with each side killed, compares pictures, counts ports and
  memory before and after, and prints the times. Each server's death is over before the end is
  compared: the programs tell process 1 that they are there. It also checks the points marked **[K]**,
  so that a new xnu that differs is found there and not in the field.
  A second program there has SkyLight.framework and a CFRunLoop: a window, keys in two modes of the run
  loop, answers in hundreds, and a server that dies.
- `Tests/host/skylight_swap`: `src/server/ws_swap`, against a device that answers in every order and
  a model of what each buffer has.
- `Tests/host/skylight_displays`: `ws_port_displays` with the real server and transport, and devices
  that are played. What a screen shows is compared with a server that draws all of it anew.
- `Tests/boot/smoke-windowserver-display.sh`: windows of two programs on QEMU's screen, byte by byte,
  with one buffer (`single`, the firmware's framebuffer) and with three (`modes`, virtio-gpu). The
  server is killed seven times, also while it draws and after a mode was set, and the picture must be
  there again without a program that draws. Two pictures shown in turn must never be seen mixed. The
  last server ends by itself and has the rights it began with.

## Measured

2026-12-31, `Tests/boot/smoke-windowserver.sh`, xnu's DEVELOPMENT kernel in QEMU without hardware
virtualization, one processor, both checked as above (64 servers ended, 16 pairs of programs ended).
An emulator is many times slower than a machine, so these are for comparison with later runs. There is
no measurement on hardware yet, and none beside macOS.

| Median (99 %) | x86_64 | arm64 |
|---|---|---|
| a request until its reply | 1.8 ms (3.1) | 1.5 ms (3.3) |
| input until the program has it | 1.7 ms (3.8) | 1.0 ms (2.8) |
| a commit until PRESENTED, at 60 Hz | 16.4 ms (23.1) | 15.9 ms (25.2) |
| a new connection until it is READY | 9.1 ms (23.8) | 4.8 ms (9.4) |
| the server's memory before and after 20 scripts | 388, 388 KiB | 1232, 1264 KiB |

After every script the server has the rights it had before, to the last one.

`Tests/boot/smoke-windowserver-display.sh modes`, on the same kernels: a program that draws the whole
screen of 1280 x 800 anew for every frame gets 9 of them a second in the emulator, on x86_64 (41 in
4.4 s) and on arm64 (40 in 4.3 s). The test's own filling of the pattern is part of that time.
