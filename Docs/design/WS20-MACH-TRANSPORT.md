<!-- SPDX-License-Identifier: BSD-2-Clause -->
<!-- Copyright (c) 2026 The GRAPHYX Authors -->

# The Mach transport (WS-20)

How the bytes of `ws_wire.c` cross a process boundary: one Mach message per wire message,
between the client half in the program and the server half in WindowServer. Design for
step 4 of ADR-400; the kernel-free core is `ws_transport.c` with the suite
`Tests/host/skylight_transport`. ADR-460 records the choice against the alternatives.

## What the transport must do

1. Carry a wire message (60 to 65536 bytes, `ws_wire.h` caps) from client to server and from
   server to client, whole, in order, once. The wire's own framing is the truth; the
   transport adds nothing to it.
2. Tell the server when a client dies (a death notice), so its windows close and its
   surfaces drop. No polling.
3. Tell the server who a client is, from the kernel's audit token — the sender's identity
   comes from the kernel, never from the message body (the design's Security section).
4. Never block the sender for another reader: a full queue reports WS_SEND_FULL and the
   server retries through `ws_server_writable` when there is room (ws_server.h).
5. Bound every queue in memory and in messages; a client that never reads cannot grow the
   server's memory. The router's rules (VISIBILITY keeps the last, answers bounded by the
   1024 open-request cap) decide what is dropped; the transport only says when it is full.

## Options compared (ADR-460)

- **One OOL byte stream per direction, message-per-wire-message on top.** The server writes
  each wire message as one `mach_msg` with inline data up to the largest wire message. Send
  is non-blocking where the kernel allows (mach_port space, not queue, is the limit when
  MACH_SEND_ALWAYS is not set; the queue depth is set with `MACH_PORT_QLIMIT_LARGE`, 1024).
  Death notices come from a send-once right the server holds per client. Identity comes from
  `mach_msg_audit_token` in the trailer, which the kernel writes and a client cannot forge.
  Chosen: one syscall per wire message is within budget (a commit is at most a few per
  frame), the trailer solves identity, and the notification solves death.
- **A shared ring buffer per client, one semaphore.** Fastest (no syscall per message), but
  the kernel cannot stamp identity on a write, so a hostile client could write into another's
  ring unless the memory is split per direction with the server holding the write side; even
  then death needs a separate channel and flow control is ours to prove. Kept as the later
  optimization for pixels (IOSurface), not for control bytes.
- **XPC.** libxpc exists in GRAPHYX, but XPC builds on the same mach messages with its own
  serialization, its own process lifetime rules and a dictionary model that does not fit
  "bytes in, bytes out"; it would add a copy and a second format to keep in sync with the
  wire. Not chosen.

## The shape

```
 program                                WindowServer
 ws_client ---- ws_transport (client)        ws_transport (server half) ---- ws_server
   |                |                               |                          |
   boot(): look up  "com.graphyx.windowserver" (bootstrap), make a receive right,
   send a hello to the server's port with a send-once right for the answers.
```

- **Names.** The service is `com.graphyx.windowserver` in the bootstrap namespace, checked
  in by WindowServer's launchd job (WS-24) before it answers. A second server of the same
  name fails to check in and exits; a client whose bootstrap has no such name fails HELLO
  with WS_ERR_NO_SERVICE.
- **Ports.** The server holds one receive right per listening and one send right per client.
  The client holds one send right (the server's) and one receive right of its own, whose
  send-once right it sent in HELLO; the answers of that connection go there and nowhere else.
- **Identity.** On the server, every message's trailer carries the sender's audit token; the
  server maps token to connection once at HELLO (the token travels in the WELCOME, ADR-401)
  and refuses a message whose token does not match its connection. On the client, the server
  is known by the port it bootstrapped, not by any name in a message.
- **Death.** The client sends its send-once right in HELLO; when the client dies the kernel
  turns it into a send-once notification on the server's port set. The server never polls.
  When the server dies, every client's send right turns dead and the client half sees
  MACH_SEND_INVALID_DEST on its next request, which is the transport's "lost" (ws_client.h).
- **Flow.** Send is attempted once; WS_SEND_FULL leaves the message staged in the sender's
  outbox (`ws_server.h` calls it WS_OUTBOX_MAX, the client its CLIENT_INFLIGHT_MAX) and the
  room-again signal is the port's `mach_port_space` becoming available, which the sender
  learns with `mach_port_set_qlimit` + a notification, or by its own retry on the next tick.
  The host core models both with a queue that can be filled and cut.
- **Large messages.** A wire message is at most 64 KiB; inline is fine. Surfaces never travel
  as message data: the ADD_SURFACE carries the port to an IOSurface (WS-21) and the map
  callback in ws_server.h takes the memory from the port.

## The kernel-free core (written, tested on the host)

`ws_transport.c` is the transport with the Mach calls taken out: the same queue discipline,
outbox staging, WS_SEND_FULL/room-again rules and connection table the Mach code needs, over
host callbacks that deliver bytes and report death. The Mach half (the syscall wrappers and
the audit-token check) is a thin file over it and is tested in QEMU / on the Mac later; the
queue discipline, which is where the bugs would be, is tested here:

- connect, greet, request, answer, in order, once
- a full outbox reports WS_SEND_FULL and nothing is lost; room again lets it through in order
- a death notice disconnects exactly that connection and nothing else
- a message from a connection whose identity does not match is refused before the server sees it
- 100,000 connect, use, disconnect rounds keep the memory of 1,000
- every allocation fails once, in turn, during a whole scripted session

## Budgets

- One wire message = one send. A commit of 100 changes at 60 Hz is 6,000 sends a second,
  about 2 microseconds each of kernel time — under 1.5 percent of one core.
- Server memory per client: outbox 1024 × 64 KiB worst case ≈ 64 MiB only when a client
  stalls with 1024 open requests; the open-request cap (ws_server.h) and the router's
  last-one-wins rules keep the steady state far below.
- Death-to-windows-closed: one notification, one receive, one disconnect — microseconds,
  no scan.

## How it is tested in QEMU

The Mach half needs a kernel that answers mach_msg: the QEMU boot (WS-22's boot option)
brings up the Mach port space, checks in the service, and runs two GRAPHYX user programs —
one as the server, one as the client — through a scripted session: connect, create a window,
commit, kill the client, watch the server clean it up. Failing: no service, a second server
of the same name, a client that lies about its token, a client that never reads.
