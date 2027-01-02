<!-- SPDX-License-Identifier: BSD-2-Clause -->
<!-- Copyright (c) 2026 The GRAPHYX Authors -->

# libSystem headers: os/signpost.h

A signpost marks a point or an interval of a program's work and goes to a log object. On
macOS the interface belongs to libsystem_trace, whose source Apple does not publish. This
spec covers the header `Libraries/libsystem_trace` installs as `usr/include/os/signpost.h`
and the four functions behind it, in `Libraries/libsystem_trace/src/signpost.c` (ADR-557).
The first user is the Swift runtime (`Docs/spec/Swift-needs.md`).

## Sources

| Id | Source |
|---|---|
| P1 | Apple's public developer documentation of `os_signpost_enabled`, `os_signpost_id_generate`, `os_signpost_id_make_with_pointer` and the `os_signpost` macros: names, arguments and results |
| P2 | Dart SDK, `runtime/vm/timeline_macos.cc` (BSD-3-Clause), commit `5c0d316d3a95d591473122071ac829c1b04b2d23`: a caller of `_os_signpost_emit_with_name_impl` |
| P3 | Ghostty, `pkg/macos/os/signpost.zig` (MIT), commit `20bb71c627f2e0e5cb3b8b318f877cbb33d088f1`: a second caller, the type values and the mask |
| P4 | Swift 5.2.5, commit `71d85a7c28eed8f46241649a723ddf23989139c6` (Apache-2.0): `stdlib/public/SwiftShims/OSOverlayShims.h` has the identifier constants and the category name; `stdlib/public/Darwin/os/format.h` and `format.m` write the argument buffer |
| P5 | clang, `clang/include/clang/AST/OSLog.h` (Apache-2.0 with LLVM exception): the layout that `__builtin_os_log_format` writes |
| P6 | swift-6.3.2-RELEASE, the runtime's tracing files: which macros and functions it uses |

P2 and P3 were read for the order of the arguments and for values. No code was copied. No
Apple header or `.tbd` was read.

## Behaviour

1. `os_signpost_type_t` is 8 bits wide: `OS_SIGNPOST_EVENT` 0, `OS_SIGNPOST_INTERVAL_BEGIN` 1
   and `OS_SIGNPOST_INTERVAL_END` 2, in the bits of `OS_SIGNPOST_TYPE_MASK` 0x03. (P3)
2. `os_signpost_id_t` is 64 bits wide. `OS_SIGNPOST_ID_NULL` is 0, `OS_SIGNPOST_ID_INVALID` has
   every bit set, and `OS_SIGNPOST_ID_EXCLUSIVE` is 0xEEEEB0B5B2B2EEEE, for an interval that
   never overlaps another of its name. `OS_LOG_CATEGORY_POINTS_OF_INTEREST` is
   `"PointsOfInterest"`. (P4)
3. `os_signpost_enabled(log)` is what `os_log_type_enabled` answers for a debug message of
   `log`: false for `OS_LOG_DISABLED`, true for every other log. (P1; ADR-557)
4. `os_signpost_id_generate(log)` gives an identifier that no other call in the process gave.
   Ours count up from 1. For a log that is off it is `OS_SIGNPOST_ID_NULL`. (P1, P3)
5. `os_signpost_id_make_with_pointer(log, ptr)` gives the same identifier for the same pointer.
   Ours is the pointer's value, so it is null for a null pointer, and for a log that is off.
   (P1)
6. `os_signpost_interval_begin`, `os_signpost_interval_end` and `os_signpost_event_emit` take a
   log, an identifier, a name, and optionally a format with arguments.
   `os_signpost_emit_with_type` takes the type as well. Name and format must be string constants
   and are placed in `__TEXT,__os_log`. The compiler checks the arguments against the format.
   They are evaluated only if the identifier is neither null nor invalid and the log is on.
   (P1)
7. Each macro ends in `_os_signpost_emit_with_name_impl(dso, log, type, spid, name, format, buf,
   size)`, which returns nothing. `buf` and `size` are the arguments as
   `__builtin_os_log_format` encodes them. (P2, P3)
8. The buffer starts with a summary byte and the number of arguments. Each argument is a byte
   with the kind in its high half and flags in its low half, a size byte, and the value. The
   kinds are scalar 0, count 1, string 2, data 3, object 4, wide string 5, errno 6 and mask 7;
   flag 1 means private. A string is a pointer, not its text. (P4, P5)

## What GRAPHYX records

libsystem_trace keeps no log, so a signpost leaves as one debug message through the sink of
`libsystem_trace.md` behaviour 3, with the subsystem of its log:

```
signpost begin scan id=0x10: items=3
signpost event tick id=0xeeeeb0b5b2b2eeee
```

- The kind is `event`, `begin` or `end`. The part after the colon is the format with its
  arguments, and is absent without a format.
- A private argument is written as `<private>`.
- Every read of the buffer is checked against `size`. An argument that is missing, or does not
  fit, is written as `<?>`; if the rest can no longer be read, the line ends there.
- A line longer than 1023 bytes is cut.
- A type other than the three, a null or invalid identifier, and a null name record nothing.
- `errno` is the same after the call as before it, and `%m` prints the value it had then.

## Tests

- `Tests/userland/libsystem_trace` runs the code on the build host: identifiers, kinds, each
  conversion compared with `printf`, private arguments, and damaged buffers that end at an
  unmapped page.
- `Tests/userland/sdk-headers` compiles every macro as C and as C++ with `-Werror`, and checks
  the section and the values of behaviours 1 and 2.
- `Tests/images/userland/signposts.c` listens on the log socket in the booted image, emits
  signposts and reads them back, and checks that `OS_LOG_DISABLED` is silent.

## Open points

- `pending-probe`: the library that has each function (`libsystem/signposts:owner`), and what
  identifiers macOS gives (`libsystem/signposts:identifiers`). Behaviours 4 and 5 promise only
  what the documentation does.
- `pending-probe`: how macOS shows an argument that has no mark
  (`libsystem/signposts:privacy`). Ours writes `<private>` only for what the compiler marked.
- The cost of tracing in each Swift program is measured in part F of step 1 (ADR-557).
- The animated intervals and the functions that take a Mach port or a time are not provided.
