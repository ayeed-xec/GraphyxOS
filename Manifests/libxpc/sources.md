<!-- SPDX-License-Identifier: BSD-2-Clause -->
<!-- Copyright (c) 2026 The GRAPHYX Authors -->

# libxpc source coverage

Origin: clean-room `Libraries/libxpc` (BSD-2-Clause, this tree). There is no
pinned upstream tree and no `Vendor/` copy; Apple does not publish libxpc's
sources, so the behaviour is specified first in `Docs/spec/libxpc.md`
(ADR-160) and implemented from that spec (ADR-158). The manifest builds six C
files into `libxpc.dylib` on both targets:

- `src/object.c`: the object header, type globals, reference counting,
  hashing, equality, copy and the description.
- `src/primitives.c`: null, bool, int64, uint64, double, date, data, string
  and uuid creation and accessors.
- `src/container.c`: arrays and dictionaries, their typed accessors, apply,
  replies and remote connections.
- `src/serialize.c`: the little-endian wire format and the endpoint port
  table.
- `src/connection.c`: connections over Mach ports, listeners and peers,
  delivery queues, cancellation, endpoints and barriers.
- `src/misc.c`: the error objects, `bootstrap_parent` (launchd bootstrap
  protocol 404) and `xpc_main`.

Internal declarations shared by the sources are in `src/internal.h`; the
public headers are `include/xpc/base.h`, `include/xpc/xpc.h`,
`include/xpc/endpoint.h` and `include/xpc/connection.h`, staged into the
sysroot as `<xpc/*.h>`. Internal helpers are built with hidden visibility so
the dylib exports only its public symbols.

Exports: 125 per target, measured with `llvm-nm -gUj` and enforced against
`Docs/spec/libxpc-exports.md`. Apple's `libxpc.tbd` (macOS 26.5) records 798
symbols per target, to be rerun under ADR-13 as amended (2026-12-22); the
673 not implemented (activities, sessions, services, bundles, pipes, file
transfer, named/Mach services, private helpers, the launchd ABI and the
undocumented helpers removed in ADR-158) are listed by family under Gap in
that exports document. The install name and versions are `pending-probe`
(R8 of `Tests/probes/REQUESTS.md`).
