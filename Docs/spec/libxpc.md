<!-- SPDX-License-Identifier: BSD-2-Clause -->
<!-- Copyright (c) 2026 The GRAPHYX Authors -->

# libxpc: object model, wire format and connections

This spec is the clean-room definition of `libxpc.dylib` on GRAPHYX: the XPC
object model and containers, their serialization, and message-passing
connections over Mach ports. Apple does not publish libxpc's source, so the
behaviour here is specified from Apple's public XPC documentation and
Apple's published launchd protocol definitions; the exported symbol names
were checked by a name comparison under ADR-13 as amended (2026-12-22), and
names with no allowed source for their behaviour are recorded under Open
points and in the Gap of `Docs/spec/libxpc-exports.md`. Every mechanism here
(the wire format, the connection protocol, the object layout) is ours.
ADR-160 and ADR-158 record the decision; `Docs/spec/libxpc-exports.md`
records the subset this library implements and the gap against Apple's
exports.

The implementation lives in `Libraries/libxpc` and is BSD-2-Clause.

## Sources

| Id | Source |
|---|---|
| D1 | Apple's public XPC documentation, XPC objects, https://developer.apple.com/documentation/xpc/xpc-objects |
| D2 | Apple's public XPC documentation, XPC connections, https://developer.apple.com/documentation/xpc/xpc-connections |
| D3 | Apple's public XPC documentation, Utilities, https://developer.apple.com/documentation/xpc/utilities |
| D4 | Apple's public XPC documentation, XPC, https://developer.apple.com/documentation/xpc |
| O1 | Apple's published launchd, `liblaunch/protocol_jobmgr.defs` (apple-oss-distributions/launchd): the bootstrap protocol's subsystem and routine numbers |
| N1 | ADR-13 as amended (2026-12-22): symbol names recorded by the SDK name comparison, names only |
| D5 | Apple's public XPC documentation pages for the type and error macros (for example https://developer.apple.com/documentation/xpc/xpc_type_array-c.macro and https://developer.apple.com/documentation/xpc/xpc_error_connection_invalid-c.macro): what the values of `_xpc_type_*` and `_xpc_error_*` mean |

## Scope

Implemented: the value types (null, boolean, int64, uint64, double, date,
data, string, uuid), arrays and dictionaries, deep equality, hashing,
copying and description strings, the XPC error objects, endpoints, anonymous
listener connections with endpoints and client connections built from them,
asynchronous and synchronous request/reply, event handlers on a dispatch queue,
context/finalizer, `xpc_main`, and `bootstrap_parent`.

Not implemented (see Gap in the exports spec): named services through launchd
(`xpc_connection_create_mach_service`, named `xpc_connection_create`), file
descriptors and Mach send rights as XPC objects, shared memory, activities,
session and pipe interfaces, bundle/service/rich-error classes, the launchd
and `_vproc_*` / `_spawn_*` bootstrap routines other than `bootstrap_parent`.

## Objects

Every `xpc_object_t` points at a reference-counted `struct _xpc_object_s`
that carries a type pointer, a reference count, its payload and, for a
message received with a reply expected, the connection and message id the
reply goes to. `xpc_retain` adds a reference; `xpc_release` drops one and
destroys the object at zero. Immutable singletons (the null object and the
three error objects) use an immortal reference count and are never freed.

`xpc_get_type` returns the type, and `xpc_type_get_name` its name: `null`,
`boolean`, `int64`, `uint64`, `double`, `date`, `data`, `string`, `uuid`,
`array`, `dictionary`, `endpoint`, `connection`, `error`. The
exported type tokens are the `_xpc_type_*` globals behind the `XPC_TYPE_*`
macros. `xpc_get_type(NULL)` returns NULL.

Getters that receive the wrong type return the zero value of the result type
(`false`, `0`, `0.0`, NULL). `xpc_retain(NULL)` and `xpc_release(NULL)` do
nothing.

### Values

- `xpc_date_create(interval)` stores nanoseconds since 2001-01-01 00:00:00 UTC
  (Apple's epoch); `xpc_date_create_from_current` reads `CLOCK_REALTIME` and
  converts it.
- `xpc_data_create(bytes, length)` copies the bytes. `xpc_data_get_bytes`
  copies at most `length` bytes into `buffer` and returns the number copied.
- `xpc_string_create` copies a C string. Strings are always NUL-terminated.
- `xpc_uuid_create` copies 16 bytes; `xpc_uuid_get_bytes` returns them.

### Equality, hash, copy, description

`xpc_equal` compares types first, then values. Doubles compare equal when
their bit patterns match or the `==` comparison is true (so NaN equals NaN).
Arrays compare element by element in order; dictionaries compare by key lookup
regardless of insertion order.

`xpc_hash` is FNV-1a over the type token and the value; dictionaries xor the
per-entry hashes so insertion order does not change the hash.

`xpc_copy` deep-copies arrays and dictionaries and returns a retained copy of
immutable objects.

`xpc_copy_description` returns a malloc'd string of the form
`<xpc: kind: value>`, with strings quoted in `'...'`, arrays as
`<xpc: array: [a, b]>`, dictionaries as `<xpc: dictionary: { key = value }>`,
data as `<xpc: data: { length = N, bytes = 0x... }>` (at most 64 bytes shown
in the description), dates as `YYYY-MM-DD HH:MM:SS +0000`, UUIDs in dashed
hex and errors as `<xpc: error: message>`.

### Errors

`_xpc_error_connection_interrupted`, `_xpc_error_connection_invalid` and
`_xpc_error_termination_imminent` (the `XPC_ERROR_*` macros) are immortal
objects of type `error`.
`xpc_get_type` on them returns `XPC_TYPE_ERROR`; `xpc_dictionary_get_string`
with `XPC_ERROR_KEY_DESCRIPTION` (`"XPCErrorDescription"`) returns the
message. Their serialized form stores the message as a tagged error value.

## Containers

Arrays grow as needed. `xpc_array_set_value` beyond the end fills the gap
with null objects; setting NULL stores a null object.
`xpc_array_append_value` retains the value. `xpc_array_get_value` returns a
borrowed reference. `xpc_array_apply` calls back with
each index and value in order and stops early when the callback returns false.

Dictionaries keep insertion order; keys are copied. `xpc_dictionary_set_value`
replaces an existing value or appends a new entry; setting NULL removes the
entry and compacts the remaining entries. `xpc_dictionary_get_value` returns
a borrowed reference. `xpc_dictionary_apply`
iterates in insertion order with the same early-stop rule. Typed setters build
the value object and store it; typed getters check the type and return zero
or NULL otherwise. `xpc_dictionary_set_connection` stores a connection object
(connections are local-only and are not serializable).

`xpc_dictionary_create_reply(original)` returns a new dictionary bound to the
connection and message id that delivered `original`, or NULL if `original`
did not ask for a reply or is a reply itself. Passing that dictionary to
`xpc_connection_send_message(connection, reply)` serializes it and sends it
on the bound connection with the stored message id; the caller keeps its
reference and releases it. `xpc_dictionary_get_remote_connection` returns the
borrowed connection that sent the message.

## Wire format

Messages are carried in a single Mach message with id `0x58504331`. The payload is a
`struct xpc_wire_header` followed by one tagged value:

| field | type | meaning |
| --- | --- | --- |
| `magic` | u32 | `0x57435058` ("XPCW") |
| `version` | u16 | 2 |
| `flags` | u16 | bit 0: a request, the sender expects a reply; bit 1: the reply to a request; bit 2: the listener's side closed this connection, with a null value |
| `body_length` | u32 | length of the tagged value in bytes |
| `port_count` | u32 | number of port rights in the Mach message |
| `message_id` | u64 | 0 for a plain message, otherwise a counter of the requesting process; a reply repeats it |

The header says nothing about who sent the message. Version 1 did, and any client could
claim to be root.

Integers in the tagged value are little-endian. Tags: 0 null, 1 bool, 2
int64, 3 uint64, 4 double (IEEE bits), 5 date, 6 string (u32 length + bytes),
7 data (u32 length + bytes), 8 uuid (16 bytes), 9 array
(u32 count + values), 10 dictionary (u32 count + key string + value), 11
endpoint (u32 index into the port list), 12 error (string). Nesting is
limited to 64 levels; a value that cannot be encoded (a connection, a
malformed length) fails the send rather than sending a partial message. Only a
dictionary can be sent as a message.

A payload of at most 4096 bytes without endpoints is inline after the Mach header.
Any other makes the message complex: one out-of-line memory descriptor
(`MACH_MSG_VIRTUAL_COPY`) holds the payload, then one `MACH_MSG_PORT_DESCRIPTOR` per
endpoint, at most 32, carries a send right (`MACH_MSG_TYPE_COPY_SEND`). So a message
always fits the receiver's 8 KB buffer, whatever its payload.

A receiver takes exactly those two shapes. Anything else, and any payload that does not
decode to a dictionary, is destroyed with the rights and memory it carried. A Mach
message too large for the buffer is dropped by the kernel. Neither ends the connection.
A decoded endpoint has a reference of its own on its port; one whose listener is gone
decodes to an endpoint that cannot be connected to.

## Connections

A connection is an object of type `connection`, one of three kinds:

- `xpc_connection_create(NULL, targetq)` creates an anonymous **listener**, which owns a
  receive right. A non-NULL name returns NULL because named service lookup needs
  launchd (Gap).
- `xpc_connection_create_from_endpoint(endpoint)` creates a **client**, which owns a
  receive right, its inbox, and a send right to the listener. `xpc_endpoint_create(listener)`
  makes the endpoint, which holds a send right to the listener's port and survives
  serialization.
- A **peer** is the listener's side of one client. It owns a send right to the client's
  inbox and no receive right: the listener's thread reads for all its peers.

Listeners and clients start suspended. `xpc_connection_resume` or
`xpc_connection_activate` starts the receive thread.

Every message a client sends carries a send right to its inbox, made for that message
(`MACH_MSG_TYPE_MAKE_SEND`); the client keeps none itself. The listener tells peers apart
by the name of that right. The first message with an unknown one creates a peer, which
the listener's event handler gets as an event; messages wait on it until the handler
gives it an event handler and activates it. The listener keeps a reference on the peer
until its client is gone.

### Requests

Either side can send a request, `xpc_connection_send_message_with_reply` or
`..._with_reply_sync`. The answer is a dictionary from `xpc_dictionary_create_reply`
passed to `xpc_connection_send_message`; it goes to the request's sender whatever
connection is named, and it alone has the reply flag. A received reply is matched by id to
a waiting request, and dropped if there is none. Any other dictionary, including one that
was itself received, goes to the connection named.

Every request is answered once: by its reply or, when it cannot be sent or the connection
ends first, by `XPC_ERROR_CONNECTION_INVALID`. A synchronous request on a client that was
never activated fails at once, since nothing would read the answer.

### Who the remote is

The receiver asks for the audit trailer, which the kernel fills in. An all-zero audit
token is the kernel's own, and only from that sender is a message taken as a port
notification. A connection belongs to the first process heard on it, by pid and pid version;
messages from any other are dropped, so that neither a leaked send right nor a program
started by `exec` in the same pid can speak for it.

`xpc_connection_get_pid`, `get_euid` and `get_egid` return what the last accepted
message's token says. Before any message, and for something that is not a connection,
they return pid 0 and `(uid_t)-1`, `(gid_t)-1`: an unknown remote is never root.
`xpc_connection_get_name` returns NULL for anonymous connections.

### The end of a connection

A connection ends once, for good. Its event handler then gets
`XPC_ERROR_CONNECTION_INVALID` as its last event and is released, its waiting requests fail,
and `xpc_connection_copy_invalidation_reason` returns a malloc'd `"Connection invalid"`.
The causes:

- `xpc_connection_cancel` here. Events not yet delivered are dropped. Cancelling a
  listener cancels its peers. A cancelled peer sends its client a message with the closed
  flag, again for each message the client still sends.
- The remote closed or its process ended; events already received are delivered first. A
  client learns it from the closed flag or, since only the listener's side holds send
  rights to its inbox, from a no-senders notification. A listener has a dead-name request on
  every peer's right.
- A send finds the remote's port dead.
- A client does not read: a peer waits one second for room in its inbox, then is
  cancelled. An inbox holds 1024 messages.

The receive thread notices a cancel within 50 ms and closes its port. The port's name stays
reserved, as a dead name, until the object is freed. Before that a listener takes back its
dead-name requests and reads out the notifications already sent, since each carries a
reference on a name.

### Delivery

Every connection has a serial dispatch queue, targeting the queue the caller gave, if any.
Events, reply handlers with a NULL reply queue and barriers run on it, never on the receive
thread, so events are in order and a handler may send synchronous requests on other
connections. Nothing is delivered before activation or while
`xpc_connection_suspend` calls outnumber `resume` calls; events wait. The finalizer
from `xpc_connection_set_finalizer_f` runs when the object is freed.

## Bootstrap

`bootstrap_parent(bp, &parent_port)` sends the launchd bootstrap protocol's
`parent` request (MIG subsystem 400, routine 4, so message id 404 and reply id
504) to `bp` with a send-once reply port and waits for the reply. The reply
carries one port descriptor: the parent bootstrap port, returned with a send
right. A non-success return code in the MIG reply is returned as the
`kern_return_t`; a send or receive error is returned as is. The subsystem and
routine numbers come from Apple's published launchd
`liblaunch/protocol_jobmgr.defs`; launchd itself is not built yet, so on a
system without the bootstrap server the call fails at the Mach send.

## xpc_main

`xpc_main(handler)` creates an anonymous listener on the main dispatch queue,
resumes it, calls `handler(listener)`, and enters `dispatch_main()`.

## Threading

Reference counts are atomic. Container mutation and connection state are not
locked beyond the primitive itself; as in Apple's XPC, a dictionary or array
shared between threads must be copied or externally synchronized. A
connection's state is protected by its own mutex, and user handlers are
invoked without that mutex held.

## Tests

`Tests/userland/libxpc` builds the component for x86_64 and arm64 and checks
identity, the declared sibling links, `forge check-links`, the exact export
list from `Docs/spec/libxpc-exports.md`, a set of core exports, and a syntax
probe of the public headers with blocks. `forge test libxpc` runs it.

`Tests/host/libxpc_behaviour` runs the library's own sources on the build host, against a
model of Mach ports, libdispatch and the blocks runtime, with AddressSanitizer and with
ThreadSanitizer. It covers what Connections and Wire format say: identity, forged and
malformed messages, either side ending in every way, requests both ways, suspension
and load. Every case ends by checking that no port name, queue or block is left.

`Tests/boot/smoke-machipc.sh` boots the x86_64 kernel into a static program that checks
the behaviour the library relies on, and the model copies, with raw Mach traps.

## Open points

Known limits: decoding a dictionary takes time quadratic in its number of keys; the events
waiting on a suspended peer, and the peers one process may open, are not limited.

Of the 125 exports (123 plus `_xpc_type_fd` and `_xpc_type_shmem` for
libsystem_asl), 104 are documented on D1–D4, 20 type and error tokens
(`_xpc_error_*` and `_xpc_type_*` except `_xpc_type_pointer`) are sourced
from Apple's public XPC documentation pages for the corresponding
`XPC_TYPE_*` and `XPC_ERROR_*` macros (D5; N1 gives the symbol names), and
`bootstrap_parent` comes from O1. Every export therefore has an allowed
source. 15 names with no allowed source (`_xpc_type_pointer`,
`xpc_array_apply_f`, `xpc_array_get_pointer`, `xpc_array_set_pointer`,
`xpc_copy_clean_description`, `xpc_copy_short_description`,
`xpc_data_get_inline_max`, `xpc_dictionary_apply_f`,
`xpc_dictionary_get_connection`, `xpc_dictionary_get_pointer`,
`xpc_dictionary_send_reply`, `xpc_dictionary_set_pointer`,
`xpc_pointer_create`, `xpc_pointer_get_value`, `xpc_string_create_no_copy`)
were removed from the export list and are listed under Gap in
`Docs/spec/libxpc-exports.md` with `xpc_endpoint_compare`.
