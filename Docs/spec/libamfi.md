<!-- SPDX-License-Identifier: BSD-2-Clause -->
<!-- Copyright (c) 2026 The GRAPHYX Authors -->

# dyld: amfi_check_dyld_policy_self

How dyld learns which library-loading policies the platform allows, and what
GRAPHYX's replacement for Apple's AMFI answers. dyld calls the query when it is
built with `BUILDING_DYLD` and is not on a simulator; GRAPHYX has no AMFI
service, so an unrestricted process allows every policy and a restricted one
allows only what cannot redirect a library load.

## Sources

| ID | Source | What it gives |
| --- | --- | --- |
| D1 | `Libraries/dyld/dyld/DyldDelegates.cpp:84-98, 200-219` | input/output flag names, the `extern "C"` prototype, and the call contract: a nonzero return means no flags |
| D2 | `Libraries/dyld/dyld/DyldProcessConfig.cpp:67-84, 893-903` | the two extra output flags dyld-1378 tests, and every flag's use |
| D3 | `Libraries/dyld/dyld/DyldProcessConfig.cpp:63-65`, `DyldDelegates.cpp:75-77`, `dyldMain.cpp:61`, `DyldRuntimeState.cpp:53` | the `<libamfi.h>` include and the compile guards that need it |
| D4 | `Kernel/xnu/bsd/sys/codesign.h:41, 72`, `Kernel/xnu/osfmk/kern/cs_blobs.h:47` | `csops(CS_OPS_STATUS)` returns the process's code-signing flags; `CS_RESTRICT` = 0x800 tells dyld to treat the process as restricted |
| D5 | `Kernel/xnu/bsd/kern/kern_cs.c:1739-1742`, `Kernel/xnu/bsd/kern/kern_exec.c:8627` | restricted means `CS_RESTRICT` or `issetugid`; setuid/setgid processes are treated as restricted |
| D6 | `Libraries/libmalloc/src/malloc_common.c:195`, `Libraries/Libc/include/unistd.h:835` | how GRAPHYX code calls `csops` and `issetugid` |

D1 gives the output flag values 1<<0 to 1<<7. D2 gives 1<<8 and 1<<9. D1
gives `AMFI_DYLD_INPUT_PROC_IN_SIMULATOR` = 1<<0; the other two input flags
(1<<1, 1<<2) are inferred from their order in D1's call site.

## Behavior

`amfi_check_dyld_policy_self(input_flags, output_flags)` returns 0 on success
and stores a mask of `AMFI_DYLD_OUTPUT_*` flags in `*output_flags`; a nonzero
return makes dyld use zero flags (D1).

The process is restricted when any of these holds:

- `input_flags` has `AMFI_DYLD_INPUT_PROC_HAS_RESTRICT_SEG` (the main
  executable has a `__RESTRICT` segment; D1 sets this bit);
- `issetugid()` is nonzero (setuid or setgid; D5, D6);
- `csops(getpid(), CS_OPS_STATUS, &flags, sizeof(flags))` succeeds and `flags`
  has `CS_RESTRICT` (D4, D5).

If `csops` fails, the query fails closed: the function returns -1 and stores
zero in `*output_flags` when `output_flags` is not null. It fails closed for a
restricted process too, because a process whose status cannot be read is not
treated as unrestricted.

For an unrestricted process the result is every `ALLOW_*` bit: at-path
libraries, `DYLD_LIBRARY_PATH`-style variables, custom shared cache, classic
fallback paths, `DYLD_PRINT_*`, failed library insertion, library interposing,
embedded env vars, development env vars and libSystem overrides (D2 names each
flag).

For a restricted process the answer is zero flags. dyld then withholds path
variables, insertion failures, interposing, the custom shared cache, embedded
env vars, development env vars and libSystem overrides, and it also:

- prunes `DYLD_*` from the environment: dyld skips `pruneEnvVars` when
  `PRINT_VARS`, `PATH_VARS` or `CUSTOM_SHARED_CACHE` is set
  (`DyldProcessConfig.cpp:950-955`), so `ALLOW_PRINT_VARS` must be clear for
  the pruning the restricted case exists to provide;
- uses the restricted fallback path list (`/usr/lib`,
  `/System/Library/Frameworks`) instead of the classic list, which adds
  writable locations such as `/usr/local/lib`;
- does not expand `@` paths in embedded `LC_DYLD_ENVIRONMENT` entries
  (`ALLOW_AT_PATH`), which are already disabled without `ALLOW_EMBEDDED_VARS`.

Returning zero flags also matches `SyscallDelegate::amfiFlags`, which uses
zero when the query fails (`DyldDelegates.cpp:212-214`).

`output_flags` may be null; nothing is written then.

## State and formats

```c
int amfi_check_dyld_policy_self(uint64_t input_flags, uint64_t *output_flags);
```

Output flags are `1 << 0` through `1 << 9` as listed in
`Libraries/libamfi/include/libamfi.h`.

## Tests

- dyld and libdyld compile against `<libamfi.h>`.
- A build of dyld resolves `_amfi_check_dyld_policy_self` from `libamfi.a`
  with no known gap.
- `Tests/host/libamfi` (Linux host) checks an unrestricted process, each
  restriction source (issetugid, `__RESTRICT` input flag, `CS_RESTRICT`), and
  a failing `csops` query failing closed.

## Open points

- When GRAPHYX gains a code-signing or policy service, this implementation
  should consult it instead of computing the restricted mask locally.
- The values of the two input flags 1<<1 and 1<<2 are inferred (no published
  header is in the pinned trees); 1<<1 is used as the `__RESTRICT` flag.
- Apple's libamfi is not open source; this is a clean-room model of the
  contract dyld relies on.
