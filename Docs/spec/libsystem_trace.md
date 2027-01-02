<!-- SPDX-License-Identifier: BSD-2-Clause -->
<!-- Copyright (c) 2026 The GRAPHYX Authors -->

# libsystem_trace: the unified logging library

`libsystem_trace.dylib` implements the `<os/log.h>` interface of
`Docs/spec/os-log.md` and its private `os/log_private.h` entry points for
GRAPHYX. Apple does not publish its source (ADR-160), so the implementation is
ours: `Libraries/libsystem_trace/src`, written from `os-log.md` and
this spec (ADR-139). `signpost.c` has the signposts of `Docs/spec/os-signpost.md`,
which leave through the same sink. It is not a stub: messages are formatted and handed to
libsystem_platform's simple ASL transport, the path Apple's own `syslog`
shim uses.

## Sources

| Id | Source |
|---|---|
| T1 | `Docs/spec/os-log.md` (O1-O4): the header, the types, the macros and the private entry points |
| T2 | `Libraries/libplatform/private/os/log_simple_private_impl.h:106` and `Libraries/libplatform/src/simple/log_simple.c:161` (pinned libplatform, APSL-2.0): the exported private sink `_os_log_simple_shim(uint8_t type, const char *subsystem, const char *message)` |
| T3 | The pinned callers: `Libraries/Libc/os/assumes.c:238-270` and `Libraries/libsystem_asl/libsystem_asl.tproj/src/asl.c:811,878,921`, `syslog.c:147` |
| T4 | libdispatch's `os/object_private.h` and `src/object.m` (published): the fields of an os object, and the class `OS_object` that counts its references |
| T5 | Apple's manual page os_log_create(3): one object for each pair of subsystem and category, made by the first call and never deallocated |

## Constants

- Install name `/usr/lib/system/libsystem_trace.dylib`, compatibility version
  `1.0.0`. Current version `1861.120.4`, as in the 26.5 SDK (ADR-840,
  `Manifests/libsystem_trace/manifest.toml`).
- Umbrella `System`. Built for `x86_64-graphyx` and `arm64-graphyx`.

## Behavior

1. **Log objects.** A handle is an object of the class `OS_os_log`, a subclass of libdispatch's
   `OS_object`, because `os/log.h` declares it as an os object (`os-log.md` behaviour 2; ADR-700).
   After the three fields of every os object it has the next handle, `char *subsystem` and
   `char *category`, opaque outside the library. `_os_log_default` (Mach-O `__os_log_default`) is a
   global object with both names NULL. `os_log_create(subsystem, category)` copies both strings
   (NULL stays NULL). There is one object for each pair of names: a later call with an equal pair
   returns the first one's. Objects live as long as the process, so retain and release do nothing.
   Nothing bounds the number of
   pairs, as on macOS: each new pair keeps an object and two strings, and a search takes time in
   proportion to the number of pairs. A program makes a handle once and keeps it. Without memory for a
   new pair the result is `OS_LOG_DEFAULT`, because the result is never NULL. (T1, T4, T5)
2. **Types.** `os_log_type_enabled(log, type)` is true for every type when
   `log` is not `OS_LOG_DISABLED`, false for `OS_LOG_DISABLED`; GRAPHYX has no
   log configuration store that would turn INFO or DEBUG off. (T1)
3. **Sink.** A non-disabled message is sent with
   `_os_log_simple_shim(type, subsystem, message)` from libsystem_platform,
   with the message as a NUL-terminated C string and `subsystem` NULL unless
   the log object carries one. The transport carries the type byte as is
   (0x00, 0x01, 0x02, 0x10 or 0x11). When no log socket is listening the
   platform transport fails silently; this library does not crash or block.
   (T2)
4. **Formatting.** Messages are formatted with C printf rules through
   `vsnprintf`. A message that does not fit a fixed stack buffer (512 bytes)
   is formatted again into an exact-size `malloc` buffer, which the library
   frees after sending. Formatting failure (an encoding error or allocation
   failure) sends nothing. `%@` is not a supported conversion; the pinned C
   trees use C conversions only. (T1)
5. **`_os_log_internal(dso, log, type, message, ...)`** returns at once when
   `log` is `OS_LOG_DISABLED` or `message` is NULL. Otherwise it formats and
   sends per behaviours 3 and 4. `dso` is ignored: the simple transport has no
   image UUID argument. It returns void. (T1, T2)
6. **`os_log_send_and_compose(flags, in_fmt, buf, bufsize, oslog, type, fmt, ...)`**
   follows `os-log.md` private behaviour 1-3: with `OS_LOG_F_COMPOSE` it fills
   `buf` or an allocated buffer and returns it; with `OS_LOG_F_SEND` it sends
   it; `*in_fmt` receives `fmt`; with only SEND it sends from a scratch buffer
   and returns NULL; with neither flag it does nothing and returns NULL. (T1, T3)
7. **`os_log_pack_send_and_compose(pack, oslog, type, buf, bufsize)`** copies
   the NUL-terminated `pack->olp_format` into `buf` or an allocated buffer,
   sends it, and returns it; NULL pack or format returns NULL. (T1, T3)
8. **`os_log_shim_enabled(addr)`** is `addr != NULL`; NULL is passed by callers
   with no return address. **`os_log_with_args_4syslog(oslog, type, format,
   args, addr)`** formats `format` with `args` and sends with `oslog`'s
   subsystem and `type`, ignoring `addr`; it returns void. (T1, T3)
9. **Thread safety.** Each call uses only its stack buffers and its own
   allocation. There are two mutable globals. The counter of signpost identifiers is atomic
   (`os-signpost.md` behaviour 4). The list of handles only grows, at its front and with one atomic
   exchange, so it is read without a lock. (T1)
10. **Start-up and fork.** libSystem's `init.c` calls `_libtrace_init` and
   `_libtrace_fork_child`. There is nothing to build or to drop: a forked child
   has the list whole and goes on counting signpost identifiers from its copy of the counter. Both
   return at once. `_os_trace_basesystem_storage_available`, which Libc's
   `libdarwin/variant.c` calls, says whether a base system keeps the messages
   logged in it. It is false: no message is stored. (ADR-184)

## Exports

`Docs/spec/libsystem_trace-exports.md` lists the 17 exported symbols
(`__os_log_default` and the 14 functions); internal helpers are `static` or hidden.
The Manifest links `libplatform`, `libmalloc`, Libc, `libpthread`, `libsyscall`
and `compiler-rt`.

## Open points

- `os_activity` and `os_trace` are not built.
- No in-memory log store or log daemon exists yet; messages reach the simple
  ASL transport only. Apple's full 196-symbol interface is not covered.
