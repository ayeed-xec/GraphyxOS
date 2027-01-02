<!-- SPDX-License-Identifier: BSD-2-Clause -->
<!-- Copyright (c) 2026 The GRAPHYX Authors -->

# libxpc source coverage

Origin: clean-room `Libraries/libxpc` (BSD-2-Clause, this tree). There is no
pinned upstream tree and no `Vendor/` copy; Apple does not publish libxpc's
sources, so the behaviour is specified first in `Docs/spec/libxpc.md`
(ADR-160) and implemented from that spec (ADR-158). The manifest builds these C
files, and what MIG makes of `src/bootstrap_protocol.defs`, into `libxpc.dylib`
on both targets:

- `src/object.c`: the object header, type globals, reference counting,
  hashing, equality, copy and the description.
- `src/primitives.c`: null, bool, int64, uint64, double, date, data, string
  and uuid creation and accessors.
- `src/container.c`: arrays and dictionaries, their typed accessors, apply,
  replies and remote connections.
- `src/serialize.c`: the little-endian wire format and the endpoint port
  table.
- `src/message.c`: Mach messages built and taken apart.
- `src/connection.c`: connections over Mach ports, listeners and peers,
  delivery queues, cancellation, sessions of services, endpoints and barriers.
- `src/pipe.c`: pipes.
- `src/plist.c`: property lists as XPC objects.
- `src/bootstrap.c`: a process's side of the launchd bootstrap protocol and the
  vproc calls.
- `src/bundles.c`: the XPC services in the program's bundle and its frameworks.
- `src/files.c`: the file access of `bundles.c`.
- `src/image.c`: what the library asks of dyld: the program, the images loaded
  and `CFRunLoopRun`.
- `src/launch.c`: `launch_activate_socket`.
- `src/activity.c`, `include/xpc/activity.h`: `xpc_activity_register` and the other activity calls.
- `src/events.c`, `include/xpc/events.h`: event streams, for the job that is started by events and for the one that publishes them.
- `src/transaction.c`, `include/xpc/transaction.h`: when the process is busy, and its end when it is idle.
- `src/main.c`: `xpc_main`.
- `src/misc.c`: the error objects.
- `src/runtime.c`: the start-up and fork hooks and the sandbox question.

Internal declarations shared by the sources are in `src/internal.h`; the
public headers are `include/xpc/base.h`, `include/xpc/xpc.h`,
`include/xpc/endpoint.h`, `include/xpc/connection.h` and
`include/xpc/private.h`, staged into the
sysroot as `<xpc/*.h>`. Internal helpers are built with hidden visibility so
the dylib exports only its public symbols.

Exports: 144 per target, listed with `llvm-nm -gUj` and enforced against
`Docs/spec/libxpc-exports.md`. Apple's `libxpc.tbd` (macOS 26.5) records 798
symbols per target, to be rerun under ADR-13 as amended (2026-12-22); the
654 not implemented (activities, sessions, file transfer, private helpers, the
rest of the launchd ABI and the undocumented helpers removed in ADR-158) are listed by family under Gap in
that exports document. The install name and versions are `pending-probe`
(R8 of `Tests/probes/REQUESTS.md`).
