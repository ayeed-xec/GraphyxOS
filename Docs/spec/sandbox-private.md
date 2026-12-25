<!-- SPDX-License-Identifier: BSD-2-Clause -->
<!-- Copyright (c) 2026 The GRAPHYX Authors -->

# dyld: sandbox_check

The private query dyld makes before opening a file or issuing a syscall on
behalf of a process: does the file system sandbox block it? GRAPHYX has no
sandbox subsystem, so nothing is blocked.

## Sources

| ID | Source | What it gives |
| --- | --- | --- |
| D1 | `Libraries/dyld/dyld/DyldDelegates.cpp:57` | the `<sandbox/private.h>` include |
| D2 | `Libraries/dyld/dyld/DyldDelegates.cpp:990-1030` | the call sites: `sandbox_check(pid, kind, filter, path)` tested with `> 0`, and the filter built as `(sandbox_filter_type)(SANDBOX_FILTER_PATH \| SANDBOX_CHECK_NO_REPORT)` and `SANDBOX_FILTER_SYSCALL_NUMBER` |
| D3 | `Libraries/dyld/dyld/DyldDelegates.cpp:685, 707` | dyld reports an error when the result says the sandbox blocked the open |

Apple's `sandbox/private.h` is not published, so the filter values
(`SANDBOX_FILTER_PATH` = 1, `SANDBOX_FILTER_SYSCALL_NUMBER` = 10,
`SANDBOX_CHECK_NO_REPORT` = 1<<8) are GRAPHYX's own and have no ABI weight
here: the implementation ignores the filter.

## Behavior

`sandbox_check(pid, operation, type, ...)` returns a positive number when the
sandbox blocks the operation and zero (or a negative value) when it allows it
(D2). GRAPHYX has no sandbox policy (ADR-135), so a check cannot block
anything: `sandbox_check` returns 0 without reading the extra arguments the
`SANDBOX_FILTER_PATH` and `SANDBOX_FILTER_SYSCALL_NUMBER` filters pass.

What each dyld caller does with the answer:

| Caller | Operation | Effect of a positive answer |
| --- | --- | --- |
| `sandboxBlockedOpen` | `file-read-data` | chooses the "blocked by sandbox" message after an `EPERM` open (`DyldDelegates.cpp:684-685, 722-723`) |
| `sandboxBlockedStat` | `file-read-metadata` | chooses the "blocked by sandbox" message after an `EPERM` stat (`DyldDelegates.cpp:706-707`, `Loader.cpp:1128-1131, 1516-1517`) |
| `sandboxBlockedMmap` | `file-map-executable` | chooses sandbox vs code-signing message after an `EPERM` mmap (`Loader.cpp:1704-1707`) |
| `sandboxBlockedSyscall` | `syscall-unix` | only called by `sandboxBlockedPageInLinking` |
| `sandboxBlockedPageInLinking` | `syscall-unix` for `SYS_map_with_linking_np` | disables kernel page-in linking (`DyldProcessConfig.cpp:538-541, 1351`, `Loader.cpp:2129`) |

The first four are diagnostics only, after the kernel already refused the call;
the last is the only one that changes dyld's behaviour. On GRAPHYX `EPERM`
cannot come from a sandbox, so the answer is 0 and the diagnostics name the
syscall or code signing instead (ADR-135). When a sandbox policy exists, this
must become a real query through the kernel's published interface and fail
closed (`> 0`) if the query fails.

## State and formats

```c
enum sandbox_filter_type {
    SANDBOX_FILTER_NONE = 0,
    SANDBOX_FILTER_PATH = 1,
    SANDBOX_FILTER_SYSCALL_NUMBER = 10,
};
#define SANDBOX_CHECK_NO_REPORT (1 << 8)
int sandbox_check(int pid, const char *operation, enum sandbox_filter_type type, ...);
```

## Tests

- dyld compiles `dyld/DyldDelegates.cpp` against `<sandbox/private.h>`.
- A build of dyld resolves `_sandbox_check` from `libsystem_sandbox.a` with no
  known gap.

## Open points

- When GRAPHYX gains a sandbox, this returns that service's answer instead of
  always allowing (ADR-135 lists the kernel interface and the fail-closed
  contract).
- Apple's libsystem_sandbox is not open source; the header is a clean-room
  model of the calls dyld makes.
