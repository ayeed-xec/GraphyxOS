<!-- SPDX-License-Identifier: BSD-2-Clause -->
<!-- Copyright (c) 2026 The GRAPHYX Authors -->

# libdispatch source coverage

Pinned tree: `Libraries/libdispatch` (apple-oss-distributions/libdispatch
`1542.100.32`, `Manifests/libdispatch/PROVENANCE`, `VENDORS` name
`libdispatch`). The tree holds 234 files (`git ls-files Libraries/libdispatch
| wc -l`), kept pristine; the manifest selects the sources per target
(`Manifests/libdispatch/manifest.toml`).

Survey: `forge xcode survey Libraries/libdispatch/libdispatch.xcodeproj/project.pbxproj
libdispatch --platform macosx --arch x86_64` and `--arch arm64`. The
`libdispatch` native target lists 32 build files; the manifest follows that
list and excludes the members that need Objective-C or C++ runtime support
that GRAPHYX does not have yet (ADR-125).

Counts from the manifest and the tree:

| set | x86_64 | arm64 |
|---|---|---|
| C sources from the `libdispatch` target | 24 | 24 |
| C++ source from the target (`src/block.cpp`) | 1 | 1 |
| mig `.defs` from the target (`protocol`, `firehose`, `firehose_reply`) | 3 | 3 |
| mig C generated from them (`protocolUser/Server`, `firehoseUser`, `firehose_replyUser/Server`) | 5 | 5 |
| **C and C++ compilations** | **30** | **30** |

`mig_server` holds `protocol.defs` (attributes `Client,Server`: protocolUser.c
and protocolServer.c, the handlers live in `event_kevent.c`) and
`firehose_reply.defs` (attributes `Server`: firehose_replyServer.c, the
handlers live in `firehose_buffer.c`). `firehose.defs` is compiled client-only
(firehoseUser.c); its server half is `libfirehose_server`, not part of
`libdispatch.dylib`.

The 24 C sources, all of them in the `libdispatch` target:

- allocator.c, apply.c, benchmark.c, data.c, eventlink.c, init.c, io.c,
  mach.c, object.c, once.c, queue.c, semaphore.c, source.c, time.c,
  transform.c, voucher.c, workgroup.c (17 in `src/`)
- event/event.c, event/event_kevent.c, event/event_epoll.c (event.c selects
  the backend; event_epoll.c compiles to an empty unit on Darwin)
- firehose/firehose_buffer.c
- resolver/resolver.c
- shims/lock.c, shims/yield.c

## Clean-room support (Manifests/libdispatch/include)

Both files are staged into `gen/` by the manifest's `[[generate]]` steps; the
vendored tree is not patched.

- `firehose_types_private.h`: forwards to the xnu-headers copy
  `<firehose/firehose_types_private.h>`; `firehose_buffer.c` includes it as
  `<firehose_types_private.h>` because the macOS SDK carries a top-level copy.
- `dispatch_compat.h` (force-included with `-include`): declarations that
  newer libdispatch expects from headers newer than the pinned xnu
  (12377.121.6) and libpthread:
  - `_pthread_priority_has_qos()` and `_pthread_priority_relpri()`, the
    inline priority helpers of newer `bsd/pthread/priority_private.h`
    (written from the encoding documented in that header; used by queue.c and
    mach.c).
  - `struct work_interval_data` and the `work_interval_instance_*()`
    prototypes (newer instance-based work interval API). libpthread does not
    provide those functions yet, so they are listed as link gaps in
    `Manifests/known-gaps.toml` (ADR-125) until libpthread is re-pinned.

## Excluded, with reason (ADR-125)

Members of the `libdispatch` Xcode target (4 of 32):

- `src/object.m`: Objective-C object model (`_os_object` ObjC classes,
  retain/release bridging). Needs objc4; its symbols are known gaps under
  objc4 in `Manifests/known-gaps.toml`.
- `src/client_callout.mm`: Objective-C++ client callout (ObjC autorelease
  pool integration). Needs objc4.
- `src/data.m`: Objective-C `dispatch_data` / XPCObject support. Needs objc4.
- `src/provider.d`: DTrace provider (`DISPATCH_USE_DTRACE`). Built out with
  `-DDISPATCH_USE_DTRACE=0`, as in Apple's own build; `internal.h` includes
  `provider.h` only under that macro.

Other source files in the tree that the `libdispatch` target does not build:

- `src/BlocksRuntime/data.c`, `src/BlocksRuntime/runtime.c`: the Blocks
  runtime, built by `libclosure` as `libsystem_blocks.dylib`.
- `src/block.cpp` (the C++ `dispatch_block_*` implementation) is built since
  ADR-132; it takes `<atomic>` through `libkern/OSAtomicDeprecated.h` from the
  staged `libcxx-headers` (`usr/include/c++/v1`).
- `src/exclavekit/once.c`: ExclaveKit variant (`libdispatch exclavekit`
  target).
- `src/event/event_windows.c`, `src/shims/generic_win_stubs.c`: Windows
  backend.
- `src/event/workqueue.c`: libpthread's workqueue implementation; present in
  the tree as a file reference only.
- `src/firehose/firehose_server.c`, `src/firehose/firehose_server_object.m`,
  `src/firehose/firehose_types.defs`: the `libfirehose_server` daemon target.
- `src/introspection.c`: the `libdispatch introspection` variant.
- `src/shims.c`, `src/shims/getprogname.c`: non-Darwin (CMake) build shims.
- `src/swift/Dispatch.mm`, `src/swift/magic-symbols-for-install-name.c`:
  Swift overlay target.
- `tools/dispatch_timers.d`, `tools/dispatch_trace.d`,
  `tools/voucher_trace.d`: DTrace scripts.
