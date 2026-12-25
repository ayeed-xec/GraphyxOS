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
did not ask for a reply. Passing that dictionary to
`xpc_connection_send_message(connection, reply)` serializes it and sends it
on the bound connection with the stored message id; the caller keeps its
reference and releases it. `xpc_dictionary_get_remote_connection` returns the
borrowed connection that sent the message.

## Wire format

Messages are carried in a single Mach message. The payload is a
`struct xpc_wire_header` followed by one tagged value:

| field | type | meaning |
| --- | --- | --- |
| `magic` | u32 | `0x57435058` ("XPCW") |
| `version` | u16 | 1 |
| `flags` | u16 | bit 0: sender expects a reply on this message id |
| `body_length` | u32 | length of the tagged value in bytes |
| `port_count` | u32 | number of port rights in the Mach message |
| `message_id` | u64 | 0 for a plain message, otherwise a process-wide counter |
| `pid`, `euid`, `egid` | i32, u32, u32 | sender credentials for the peer |

Integers in the tagged value are little-endian. Tags: 0 null, 1 bool, 2
int64, 3 uint64, 4 double (IEEE bits), 5 date, 6 string (u32 length + bytes),
7 data (u32 length + bytes), 8 uuid (16 bytes), 9 array
(u32 count + values), 10 dictionary (u32 count + key string + value), 11
endpoint (u32 index into the port list), 12 error (string). Nesting is
limited to 64 levels; a value that cannot be encoded (a connection, a
malformed length) fails the send rather than sending a partial message.

When the value contains endpoints, the Mach message is complex: one
out-of-line memory descriptor (`MACH_MSG_VIRTUAL_COPY`, `deallocate = false`)
holds the payload and one `MACH_MSG_PORT_DESCRIPTOR` per endpoint carries a
send right (`MACH_MSG_TYPE_COPY_SEND`). Without endpoints the payload is
inline right after the header. The receiver maps the OOL region, decodes it
and `vm_deallocate`s it; unused port rights are deallocated.

## Connections

A connection is an object of type `connection` over its own receive right.

- `xpc_connection_create(NULL, targetq)` creates an anonymous listener: it
  allocates a receive port and inserts a send right for it. It is created
  suspended; `xpc_connection_resume` or `xpc_connection_activate` starts a
  receive thread and releases queued events. A non-NULL name returns NULL
  because named service lookup needs launchd (Gap).
- `xpc_endpoint_create(listener)` returns an endpoint object holding another
  send right to the listener's port. Endpoints survive serialization: the
  port right is passed in the Mach message.
- `xpc_connection_create_from_endpoint(endpoint)` creates a client
  connection with its own receive port and a send right to the listener as
  its peer port. It starts suspended.

Every message a client sends carries the send right to its own inbox as the
Mach message's local port (`MACH_MSG_TYPE_COPY_SEND`), and its own inbox
send right is the reply port field. On the listener thread a message from an
unknown sender port creates a peer connection object whose peer port is the
received right; the listener's event handler is given that connection object
as an event (type `connection`) and the message is queued on the peer until
the handler sets an event handler and resumes/activates the peer. Peer
connections have no inbox of their own: the listener thread keeps receiving
on the listener port and demultiplexes by the sender's port name. A message
from a known peer is delivered to that peer's event handler.

On the client side the receive thread matches `message_id` against pending
reply handlers; an unmatched message goes to the connection's event handler.
`xpc_connection_send_message_with_reply` registers a handler and reply queue
and sends with the reply flag; `..._with_reply_sync` waits on a dispatch
semaphore. A reply dictionary from `xpc_dictionary_create_reply`, sent with
`xpc_connection_send_message`, goes directly to the peer's inbox send right.
When a pending reply's connection is cancelled, its handler (or the sync
caller) receives `XPC_ERROR_CONNECTION_INVALID`.

Event handlers run asynchronously on the connection's target queue when one
is set (`dispatch_async_f`), and on the receive thread when it is NULL.
`xpc_connection_set_event_handler`, `xpc_connection_set_target_queue`,
`xpc_connection_set_context`, `xpc_connection_get_context` and
`xpc_connection_set_finalizer_f` store per-connection state; the finalizer
runs when the connection object is released. `xpc_connection_send_barrier`
runs its block on the target queue after messages already sent (messages are
sent synchronously).

`xpc_connection_suspend` raises the suspension count and `resume` lowers it;
events queue while suspended. `activate` clears suspension and starts the
connection. `cancel` marks the connection cancelled, delivers
`XPC_ERROR_CONNECTION_INVALID` to its handler, fails pending requests, and
cancels every peer of a listener. The receive thread leaves `mach_msg` within
50 ms of cancel and closes its receive port. `xpc_connection_copy_invalidation_reason`
returns a malloc'd copy of `"Connection invalid"` after cancel.

`xpc_connection_get_pid`, `get_euid` and `get_egid` return the peer's
credentials from the wire header of its messages (its own for a client, the
process's own credentials before any message arrives). `xpc_connection_get_name`
returns NULL for anonymous connections.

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

## Open points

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
