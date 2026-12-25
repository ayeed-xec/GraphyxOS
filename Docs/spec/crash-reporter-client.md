<!-- SPDX-License-Identifier: BSD-2-Clause -->
<!-- Copyright (c) 2026 The GRAPHYX Authors -->

# libCrashReporterClient: crash log message cell and setters

The small C library Apple's dyld project links statically on macOS
(`/usr/local/lib/libCrashReporterClient.a`, `-lCrashReporterClient` in
`Libraries/dyld/configs/libdyld.xcconfig`, and the optional last line of
`Libraries/dyld/build-scripts/configure-dyld-archives.sh`). dyld, libdyld,
libc++ and libplatform record a message for the crash reporter in it. GRAPHYX
implements the declarations its callers use, in `Libraries/libCrashReporterClient`
(BSD-2-Clause).

## Sources

| Id | Source |
|---|---|
| S1 | `Libraries/libSystem/init.c:748-751`: the storage cell `const char *__crashreporter_info__;` ("This __crashreporter_info__ symbol is for all non-dylib parts of libSystem") |
| S2 | `Libraries/dyld/libdyld/dyld_process_info.cpp:692, 869-878`: saves `CRGetCrashLogMessage()`, sets a stack buffer with `CRSetCrashLogMessage(buf)`, restores the saved pointer with `CRSetCrashLogMessage(old)` |
| S3 | `Libraries/dyld/dyld/DyldProcessConfig.cpp:1900-1901, 2903`: `CRSetCrashLogMessage2(strdup(crashMsg))` for the DYLD_ environment variables ("have DYLD_ env vars show up in crash log as secondary string; main string is missing symbol/dylib message"), and `CRSetCrashLogMessage(error_string)` |
| S4 | `Libraries/dyld/lsl/Allocator.h:52-53`, `Libraries/dyld/lsl/Allocator.cpp:374`, `Libraries/dyld/dyld/dyldMain.cpp:58`: `<CrashReporterClient.h>` is included when `ENABLE_CRASH_REPORTER` (set to 1 for dyld in `Libraries/dyld/common/Defines.h:168-174`) |
| S5 | `Libraries/libplatform/private/os/crashlog_private.h:79-80, 177-179, 231`: `CRSetCrashLogMessage(msg)` behind `__has_include(<CrashReporterClient.h>)` |
| S6 | `Libraries/objc4/runtime/objc-errors.mm:70, 99`: `char *oldmsg = (char *)CRGetCrashLogMessage();` and `CRSetCrashLogMessage2(message);` |
| S7 | `Libraries/libcxxabi/src/abort_message.cpp:19-49`, `Libraries/libcxx/src/verbose_abort.cpp:20-48`: `CRSetCrashLogMessage(buffer)` with a stack `char buffer[]` |

## Behavior

1. `<CrashReporterClient.h>` declares `void CRSetCrashLogMessage(const char *msg)`,
   `void CRSetCrashLogMessage2(const char *msg)`, `const char *CRGetCrashLogMessage(void)`
   and `extern const char *__crashreporter_info__;` (S1, S2, S3, S6, S7).
2. `__crashreporter_info__` is a `const char *` cell, initially null (S1, BSS).
   `CRSetCrashLogMessage(msg)` stores `msg` in it; `CRGetCrashLogMessage()`
   returns the current value, so a caller can save and restore it (S2).
3. `CRSetCrashLogMessage2(msg)` stores `msg` in a second cell,
   `__crashreporter_info2__`, without changing `__crashreporter_info__` (S3:
   separate secondary string). Nothing in the pinned trees reads the second
   cell; it exists so the call succeeds and the pointer stays valid.
4. Callers pass stack buffers and heap strings; the library never copies or
   frees them (S2, S3, S7).

## State and formats

Two pointer-sized cells in BSS:

```c
const char *__crashreporter_info__;   /* main crash log message */
const char *__crashreporter_info2__;  /* secondary message */
```

## Tests

- `Tests/userland` (Phase 5) links a C program against `libCrashReporterClient.a`
  and asserts: `CRGetCrashLogMessage()` starts null, `CRSetCrashLogMessage(a)`
  then `CRGetCrashLogMessage()` equals `a`, `CRSetCrashLogMessage2(b)` leaves
  `CRGetCrashLogMessage()` equal to `a`, and restoring null returns null.
- The dyld Mach-O check imports `_CRSetCrashLogMessage` only when dyld uses it
  (it is linked in statically, not imported).

## Open points

- `Libraries/libSystem/init.c:750` also defines `__crashreporter_info__` for
  libSystem; no manifest compiles that file yet, so no duplicate definition
  arises today. When libSystem's `init.c` is built into a libSystem piece
  that libdyld links, that definition replaces ours and libCrashReporterClient
  should reference it instead of defining it.
- Apple's crash reporter reads the cells only on macOS; GRAPHYX has no crash
  reporter yet, so the cells are only observable by the library's own API.
