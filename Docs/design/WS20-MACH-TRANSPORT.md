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
- **Flow.** Send is attempted once into the connection's bounded queue
  (`WS_TRANSPORT_QUEUE_BYTES`, 256 KiB per direction); a full queue reports FULL and changes
  nothing, and the sender retries on the next tick once the peer has read. The host core
  holds the queue and the fill/cut rules; it has no outbox-staging, writable or key API.
- **Large messages.** A wire message is at most 64 KiB; inline is fine. Surfaces never travel
  as message data: the ADD_SURFACE carries the port to an IOSurface (WS-21) and the map
  callback in ws_server.h takes the memory from the port.

## The kernel-free core (written and tested on the host)

`ws_transport.c` is the connection table and queue discipline with the Mach calls taken out;
`Tests/host/skylight_transport` drives it. What `ws_transport.h` promises and the suite
checks:

- accept gives each peer a new id from a counter that starts at 1 and never repeats, and a
  slot freed by an ended connection is reused for a new peer; 64 live connections is the
  limit, and a 65th is refused until one ends
- send, take, consume and pending all act on the connection id they are given; an unknown
  or ended id is GONE (or 0 pending)
- messages stay whole and in order; a partial message at the tail waits for the rest; a
  full queue reports FULL and leaves the state unchanged
- a frame whose length field is below 16 or above `WS_TRANSPORT_MESSAGE_MAX` ends only that
  connection: its queue and slot are freed and `host->died` is called once; later calls
  for its id report GONE
- disconnect ends one connection and tells the host once; a hostile program that connects
  in a loop, never reads or sends random bytes leaves another program's connection working

The core has no deliver, writable or key/identity API: those are not built. Identity is the
Mach trailer's audit token (the Mach half checks it), and the Mach half — the syscall
wrappers and the audit-token check — is planned and not written yet.

## Budgets

- One wire message = one send. A commit of 100 changes at 60 Hz is 6,000 sends a second,
  about 2 microseconds each of kernel time — estimated at under 1.5 percent of one core
  (not yet measured on the machine).
- Server memory per connection: the inbound queue is 256 KiB at most, reached only when a
  peer stalls without reading; 64 live connections bound the core's queues at 16 MiB.
- Death-to-windows-closed: one notification, one receive, one disconnect — microseconds,
  no scan (planned; the Mach half is not written yet).

## How it is tested in QEMU (planned, not written yet)

The Mach half needs a kernel that answers mach_msg: the QEMU boot (WS-22's boot option)
brings up the Mach port space, checks in the service, and runs two GRAPHYX user programs —
one as the server, one as the client — through a scripted session: connect, create a window,
commit, kill the client, watch the server clean it up. Failing: no service, a second server
of the same name, a client that lies about its token, a client that never reads.
