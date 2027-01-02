<!-- SPDX-License-Identifier: BSD-2-Clause -->
<!-- Copyright (c) 2026 The GRAPHYX Authors -->

# libSystem headers: os/log.h

`<os/log.h>` is the interface of the unified logging system: a log object, five
message types, and macros that record a message whose format string stays constant
in the binary. On macOS it belongs to libsystem_trace, whose source Apple does not
publish. This spec covers the header `Libraries/libsystem_trace` installs as
`usr/include/os/log.h`; the library that implements it is a later component. The
first user is libsyscall (`os/os_log_coprocessor.c` through xnu's
`sys/os_log_coprocessor.h`, which needs `os_log_type_t`).

## Sources

| Id | Source |
|---|---|
| O1 | xnu-12377.121.6, `libkern/os/log.h` (APSL-2.0, published): the same interface for kernel code. The type values, the log objects, the macro set and the entry point `_os_log_internal` |
| O2 | The trees pinned in `VENDORS`: which names their code uses, counted with `grep -rhoE '\b(os_log[a-z_]*\|OS_LOG_[A-Z_]+\|_os_log[a-z_]*)\b'` over `Libraries`, `Frameworks` and xnu's `libsyscall` on 2026-12-17 |
| O3 | libdispatch's `os/object.h` (published): `OS_OBJECT_DECL` and `OS_OBJECT_GLOBAL_OBJECT`, which give an os object its type in C and in Objective-C |
| O4 | The pinned callers of the private header: `Libraries/Libc/os/assumes.h` (crash macro), `Libraries/libsystem_asl/libsystem_asl.tproj/src/asl.c` and `syslog.c` (the syslog/asl shim calls) |

## Behavior

1. `os_log_type_t` is an 8-bit enumeration with `OS_LOG_TYPE_DEFAULT` 0x00,
   `OS_LOG_TYPE_INFO` 0x01, `OS_LOG_TYPE_DEBUG` 0x02, `OS_LOG_TYPE_ERROR` 0x10 and
   `OS_LOG_TYPE_FAULT` 0x11. (O1)
2. `os_log_t` is an os object on macOS: declared with `OS_OBJECT_DECL(os_log)`, so it is
   an Objective-C object type where os objects are, and otherwise a pointer to the
   incomplete `struct os_log_s`. (O1, O3) Here it is that pointer in every language,
   because the log objects of our `libsystem_trace` have no class: ARC would send
   `retain` to one. It becomes an os object again with a class `OS_os_log`.
3. `OS_LOG_DISABLED` is a null log object; `OS_LOG_DEFAULT` is the address of the
   global `_os_log_default`, cast to `os_log_t`. (O1)
4. `os_log_create(subsystem, category)` returns a log object;
   `os_log_type_enabled(log, type)`, `os_log_info_enabled(log)` and
   `os_log_debug_enabled(log)` say whether a message of that type would be kept. (O1)
5. `os_log_with_type(log, type, format, ...)` requires a constant format string,
   places it in the section `__TEXT,__os_log`, checks the arguments against it as
   printf does, and calls `_os_log_internal(&__dso_handle, log, type, format, ...)`.
   `__dso_handle` is declared as `struct mach_header`, the type the linker
   alias and libplatform's `log_simple_private_impl.h` give it.
   It must not be a tail call, so the caller's frame identifies where the message
   came from. `os_log`, `os_log_info`, `os_log_debug`, `os_log_error` and
   `os_log_fault` are `os_log_with_type` with the matching type. (O1)
6. Of these names the pinned trees use `os_log_error` (488 times), `os_log_debug`
   (269), `OS_LOG_DEFAULT` (156), `os_log` (136), `os_log_t` (72), `os_log_create`
   (42), `os_log_info` (30), `os_log_fault` (20), `os_log_type_t` (5),
   `os_log_with_type` (2) and `OS_LOG_DISABLED` (3). The `os_log_simple` family and
   `os_log_pack` are private interfaces of other headers and are not part of this one.
   (O2)
7. The header is C and Objective-C, compiles with `-Wall -Wextra -Werror`, and
   declares its functions inside `__BEGIN_DECLS`/`__END_DECLS` so C++ can include it.

## Tests

`Tests/userland/sdk-headers` compiles a probe that uses every macro and function of
behaviour 4 and 5 with `-Werror`, checks the type values of behaviour 1 with
`_Static_assert`, and that the format string lands in `__TEXT,__os_log`.

## Private compose entry point

`os/log_private.h` declares the entry point libc's `os_assumes()` uses for a
fatal message composed with `os_log` macros: `os_log_send_and_compose(flags,
in_fmt, buf, bufsize, oslog, type, format, ...)`. With `OS_LOG_F_COMPOSE` (0x2)
it formats into `buf` and returns it; with `OS_LOG_F_SEND` (0x1) it also hands
the message to the log system. It returns a C string owned by the caller's
buffer. The header is part of `Libraries/libsystem_trace/include/os/`.

The `os_assumes.h` crash macro (`Libraries/Libc/os/assumes.h:96`) calls it as
`os_log_send_and_compose(OS_LOG_F_SEND | OS_LOG_F_COMPOSE, &fmt,
buf, sizeof(buf), OS_LOG_DEFAULT, OS_LOG_TYPE_ERROR, format, ...)` and reads
back `fmt` and the returned string. The behaviours, with their sources:

1. The message is formatted with C printf rules. If it fits in `buf` with its
   terminating NUL (`buf` non-NULL, `bufsize` greater than 0) the result is
   `buf`. Otherwise, on both a short buffer and a NULL buffer or zero size, a
   buffer of the exact needed size is allocated with `malloc` and returned;
   the caller frees a pointer different from `buf`. NULL is returned only when
   that allocation fails. (O4)
2. When `in_fmt` is not NULL, `*in_fmt` is set to the format string that was
   formatted, the short message the crash report keeps. (O4)
3. `OS_LOG_F_SEND` hands the formatted message to the logging sink of
   `libsystem_trace.md` with the subsystem of `oslog` and `type`;
   `OS_LOG_F_COMPOSE` returns it. With both flags set the message is both
   recorded and returned. With only `OS_LOG_F_SEND` the formatted message is
   sent and NULL is returned. With neither flag nothing is sent and NULL is
   returned. (O4)
4. `os_log_pack_send_and_compose(pack, oslog, type, buf, bufsize)` does the
   same for a prepared message: `pack->olp_format` is the complete message
   text (the pack type of behaviour 5 carries no argument values),
   `pack->olp_size` is its byte length including the terminating NUL. The
   message is copied into `buf` when it fits, otherwise into an allocated
   buffer, sent to the sink and returned. (O4)
5. `os_log_shim_enabled(addr)` tells `libsystem_asl` whether a syslog or asl
   message from the caller at `addr` goes to unified logging instead of the
   asl daemon (`syslog.c:147`, `asl.c:811`, `asl.c:878`, `asl.c:921`). It is
   true for any non-NULL address and false for NULL, which callers without a
   return address pass. (O4)
6. `os_log_with_args_4syslog(oslog, type, format, args, addr)` formats
   `format` with the `va_list` and sends the result to the sink through
   `oslog` and `type`, the variant of xnu's `os_log_with_args` for those
   shim callers; `addr` is not carried by the simple transport. It returns
   void. (O1, O4)

Sources for this section: O1 above, and O4, the call sites in the pinned
trees: `Libraries/Libc/os/assumes.h` and `Libraries/libsystem_asl/
libsystem_asl.tproj/src/asl.c` and `syslog.c`. No Apple header or `.tbd` was
read for them.

## Open points

- Apple's own user-space header may call a different entry point from its macros (a
  buffer-encoding one); a program built against Apple's SDK imports whatever that is,
  and libsystem_trace will have to export it too. Not verified: settling it needs the
  macOS 26 SDK's `libsystem_trace.tbd` (GAP-71).
- `os_activity`, `os_signpost` and `os_trace` are separate headers, not covered here.
