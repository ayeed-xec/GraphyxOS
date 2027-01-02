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
| D6 | Apple's Daemons and Services Programming Guide (archived), "Creating XPC Services": where a program's services live, `CFBundleIdentifier` as the name, the `XPCService` keys |
| D7 | Apple's public XPC documentation pages of `xpc_main`, `xpc_connection_create` and `xpc_connection_handler_t` |

## Scope

Implemented: the value types (null, boolean, int64, uint64, double, date,
data, string, uuid), arrays and dictionaries, deep equality, hashing,
copying and description strings, the XPC error objects, endpoints, anonymous
listener connections with endpoints and client connections built from them,
asynchronous and synchronous request/reply, event handlers on a dispatch queue,
context/finalizer, `xpc_main`, Mach-service connections, connections to the XPC services in
bundles, pipes, property lists,
the fork hooks, and a process's side of the bootstrap protocol.

Not implemented (see Gap in the exports spec): file descriptors and Mach send
rights as XPC objects, shared memory, activities, the session interface,
bundle/service/rich-error classes, the server's side of pipes, and the `launch_*`,
`_vproc_*` and `_spawn_*` calls. launchd, the other end of the bootstrap protocol, is
`Docs/spec/launchd.md`.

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
| `flags` | u16 | bit 0: a request, the sender expects a reply; bit 1: the reply to a request; bit 2: the listener's side closed this connection, with a null value; bit 3: a new session of a Mach service begins, with a null value |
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

A payload of at most 4096 bytes without endpoints is inline, at the end of the message.
Any other is in one out-of-line memory descriptor (`MACH_MSG_VIRTUAL_COPY`), which comes
first. Then one `MACH_MSG_PORT_DESCRIPTOR` per endpoint, at most 32, carries a send right
(`MACH_MSG_TYPE_COPY_SEND`), and a last one the right to the sender's inbox
(Connections, below). So a message always fits the receiver's 8 KB buffer, whatever its
payload.

The header carries a reply port for a pipe and nothing for a connection. launchd makes the
ports of services with `MPO_ENFORCE_REPLY_PORT_SEMANTICS`, and xnu kills a client that puts
an ordinary port there (`kGUARD_EXC_REQUIRE_REPLY_PORT_SEMANTICS`,
`osfmk/ipc/ipc_policy.c`).

A receiver takes exactly those shapes. Anything else, and any payload that does not
decode to a dictionary, is destroyed with the rights and memory it carried. A Mach
message too large for the buffer is dropped by the kernel. Neither ends the connection.
A decoded endpoint has a reference of its own on its port; one whose listener is gone
decodes to an endpoint that cannot be connected to.

## Connections

A connection is an object of type `connection`, one of these kinds:

- `xpc_connection_create(NULL, targetq)` creates an anonymous **listener**, which owns a
  receive right. With a name it creates a client of the XPC service of that name (Service
  bundles, below), or else of the Mach service.
- `xpc_connection_create_mach_service(name, targetq, flags)` creates the listener or a client
  of a Mach service (Mach services, below).
- `xpc_connection_create_from_endpoint(endpoint)` creates a **client**, which owns a
  receive right, its inbox, and a send right to the listener. `xpc_endpoint_create(listener)`
  makes the endpoint, which holds a send right to the listener's port and survives
  serialization.
- A **peer** is the listener's side of one client. It owns a send right to the client's
  inbox and no receive right: the listener's thread reads for all its peers.

Listeners and clients start suspended. `xpc_connection_resume` or
`xpc_connection_activate` starts the receive thread.

Every message a client sends carries a send right to its inbox in its last descriptor, made
for that message (`MACH_MSG_TYPE_MAKE_SEND`); the client keeps none itself. The listener tells peers apart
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
`xpc_connection_get_audit_token` copies the whole token, and `INVALID_AUDIT_TOKEN_VALUE`
in those two cases. Services read a client's entitlements with it.
`xpc_connection_get_name` returns a Mach service's name, and NULL for anonymous connections.

### Mach services

`XPC_CONNECTION_MACH_SERVICE_LISTENER` makes a listener, which gets the service's receive right
from launchd by `bootstrap_check_in` when it is created; if launchd refuses, the connection
ends. Without the flag it is a client, which gets a send right by `bootstrap_look_up2`, from the
privileged bootstrap alone with `XPC_CONNECTION_MACH_SERVICE_PRIVILEGED`.

launchd keeps the service's port while the process that serves it comes and goes, so a client
connection outlives it. When that process ends, the client's event handler gets
`XPC_ERROR_CONNECTION_INTERRUPTED`, its unanswered requests fail with the same error, and the
next message goes to the next process. The listener's side opens each session with a message
that has the session flag and repeats the id of the message that began it; from then on the
client takes messages from that process and no other. Which requests are lost is known from the
kernel's count of the send rights the client's messages carried: the no-senders notification
says how many had been made, and a request sent later than that is still on its way. The count
is only right if messages leave in the order they were numbered, so a client of a service numbers
and sends in one critical section, and takes a number back when the message did not leave.

A process can also end before it said that it has the session. The next one's session message
then settles it: requests older than the message that began the new session are interrupted.
A listener sends that message before its handler sees the peer; if it cannot, it drops the peer,
and the client hears an interruption rather than answers it would not believe.

launchd destroys the port of a name for good when the bundle is refused or the service removed.
A client learns it from its next message or from the no-senders notification of the messages in
the port; when the right to the service is a dead name by then, the event is
`XPC_ERROR_CONNECTION_INVALID`, not an interruption, for the connection and for each request
that waits. An idle client learns it at its next message: the kernel allows one dead-name
request for a name in a process, and two connections to one service share the name.

The listener of a service gets its notifications on a port of its own and reads both as one port
set. When a process ends, the kernel first gives the service's port back to launchd and then sends
a notice for each request still open; in the service's port that would be a message, and launchd
would start the service again for it.

### Service bundles

`xpc_connection_create(name, targetq)` looks for `name` in this order:

1. `Contents/XPCServices` of the main bundle, which is `<X>` when the program is
   `<X>/Contents/MacOS/<program>` and `<X>` ends in `.app`, `.xpc` or `.bundle`, as for launchd.
2. `XPCServices` in the version directory of each framework that is loaded, in the order dyld
   gives.
3. Only for a name that none of them has: a look-up in launchd, as for a Mach service.

`xpc_connection_create_mach_service` never looks at bundles. A bundle is a directory whose name
ends in `.xpc`, and its name is the `CFBundleIdentifier` in its `Contents/Info.plist`. If two have
the same one, the first counts; in one directory they are taken in the byte order of their file
names. A bundle found is sent to launchd by its canonical path with `look_up_bundle` (407). Whether
it is fit to run is for launchd and `xpcproxy` to say; what they refuse is an invalid connection,
and there is no second look-up. An unreadable or malformed `Info.plist`, an identifier over
127 bytes and a path over 1023 bytes leave a bundle out.

The first named connection reads the directories; the result stays. dyld calls the library for
every image, then and later, and only a framework whose `XPCServices` was not looked at yet
costs the next search a call to open it. The callback runs under dyld's locks and only notes the
name, so nothing here calls dyld with a lock held, and an initializer may make a connection. When
memory or descriptors run out, the connection is invalid and the next one goes on where this one
stopped: it is not mistaken for a name that no bundle has.

Limits: 4096 entries and 256 bundles in a directory, 1024 bundles in all, 1 MB for an
`Info.plist`. What is over a limit is left out.

A fork's child keeps what was found, or searches again if the fork came in the middle of a search.
After `chroot` the paths do not resolve, so no new bundle is found and the name is looked up in
launchd. A bundle added to a directory after it was read is not seen until the program starts anew.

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

`src/bootstrap_protocol.defs` is the part of launchd's bootstrap protocol (O1, MIG subsystem
400) a process speaks, and MIG writes its messages:

| Routine | Id | Calls |
|---|---|---|
| `check_in` | 401 | `bootstrap_check_in` |
| `register` | 402 | `bootstrap_register`, `bootstrap_register2` |
| `look_up` | 403 | `bootstrap_look_up`, `bootstrap_look_up2` |
| `parent` | 404 | `bootstrap_parent` |
| `swap_integer` | 405 | `vproc_swap_integer` (`Docs/spec/vproc-priv.md`) |
| `switch_session` | 406 | `_vprocmgr_detach_from_console` (`Docs/spec/vproc-priv.md`) |
| `look_up_bundle` | 407 | `xpc_connection_create` with the name of a bundle (`Docs/spec/launchd.md`) |
| `activate_socket` | 409 | `launch_activate_socket` (`Docs/spec/launchd.md`, Sockets) |

A name must be 1 to 127 bytes, else `BOOTSTRAP_BAD_COUNT`. `bootstrap_strerror` gives the text of
a `BOOTSTRAP_*` code and `mach_error_string`'s for any other. With no server on the bootstrap
port, a call returns the Mach send error.

## Private interface

`<xpc/private.h>` declares what libSystem's members use beyond the public interface.

- **Pipes.** `xpc_pipe_create(name, flags)` looks a Mach service up. `xpc_pipe_routine` sends one
  dictionary and waits for one in the calling thread, on its reply port. It returns 0, `EPIPE`
  when the pipe is invalid or the service gone, `EINVAL` for a message that cannot be sent,
  `EBADMSG` for an answer that is not one, `EIO` for another Mach error and `ENOMEM`.
- **Property lists.** `xpc_create_from_plist(data, length)` takes an XML list or a `bplist00`
  one. Nesting past 128 levels, an offset or length past the end, a loop and a list that refers
  to its objects so often that it would grow out of proportion to its size give NULL.
- `_xpc_runtime_is_app_sandboxed()` reads `com.apple.security.app-sandbox` from the entitlements
  in the process's signature (`csops`), once.

## Start-up and fork

libSystem calls `_libxpc_initializer` and the three `xpc_atfork_*` hooks. The library builds its
state on first use and holds no lock between calls, so only the child's hook does anything: a
child has the memory of its parent's connections, endpoints and pipes but not their ports,
threads or queues. Every object carries the count of forks it was made at, and one from before
the last fork is inert: a call on it fails, and releasing it frees memory and touches no port.

## xpc_main

`xpc_main(handler)` (ADR-261) checks in the name launchd put in `XPC_SERVICE_NAME` as a listener on
the main queue and never returns. It calls `handler(peer)` on the main queue once for each new
client. As everywhere, a peer is suspended: the handler gives it an event handler and calls
`xpc_connection_resume`. The messages of a peer that is never resumed wait, and it stays until its
client is gone. `xpc_connection_handler_t` is a function pointer, not a block (D7).

Then it runs `dispatch_main`, or the main run loop when `RunLoopType` in the `XPCService`
dictionary of the program's own `Info.plist` is `NSRunLoop`. libxpc does not link CoreFoundation: it
asks dyld for `CFRunLoopRun` in the CoreFoundation the program has loaded, and does not load it.

These end the program with one line on standard error that starts with `xpc_main: `, and `abort`:
no `XPC_SERVICE_NAME`; a check-in that launchd refuses; `NSRunLoop` in a program without
CoreFoundation, told before the check-in; the loss of the service's port.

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
and load, and against a model of launchd it covers Mach services, sessions, pipes, the bootstrap
calls and a fork. It covers bundles in a real directory tree: their order and limits, frameworks
loaded later, each allocation failing in turn, a fork at each allocation, threads that search at
once, an initializer that searches under dyld's locks, and mutated `Info.plist` files; and private
services, refused and restarted, and `xpc_main`. Every case ends by checking that no port name, queue or block is left.

`Tests/host/libxpc_plist` runs the property list reader on lists written by Python's `plistlib`,
on hand-made malformed ones and on mutations of both.

`Tests/boot/smoke-machipc.sh` boots the x86_64 kernel into a static program that checks
the behaviour the library relies on, and the model copies, with raw Mach traps.

## Open points

Known limits: decoding a dictionary takes time quadratic in its number of keys; the events
waiting on a suspended peer, and the peers one process may open, are not limited. A message
whose sender ended before the listener read it is lost: the kernel no longer names the sender's
inbox, by which peers are told apart. An event is dropped when there is no memory to queue it.

Of the 143 exports, 18 are the Mach service, pipe, property list, bootstrap, vproc, start-up
and fork entries above: `xpc_connection_create_mach_service` is documented on D2, the bootstrap
and vproc calls come from O1, and the rest are named by their callers in Apple's published
sources (Libsystem's `init.c`, libinfo, syslog, copyfile). Of the other 125 (123 plus `_xpc_type_fd` and `_xpc_type_shmem` for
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
