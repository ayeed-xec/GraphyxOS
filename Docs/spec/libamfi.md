<!-- SPDX-License-Identifier: BSD-2-Clause -->
<!-- Copyright (c) 2026 The GRAPHYX Authors -->

# dyld: amfi_check_dyld_policy_self

How dyld learns which library-loading policies the platform allows. dyld calls
the query when it is built with `BUILDING_DYLD` and is not on a simulator. The
answer is the kernel's: `Libraries/libamfi` passes the question to the code
signing policy (`Kernel/Extensions/Image4`, ADR-794), which knows the flags of
the process, its entitlements and whether it is part of the system.

## Sources

| ID | Source | What it gives |
| --- | --- | --- |
| D1 | `Libraries/dyld/dyld/DyldDelegates.cpp:84-98, 200-219` | input/output flag names, the `extern "C"` prototype, and the call contract: a nonzero return means no flags |
| D2 | `Libraries/dyld/dyld/DyldProcessConfig.cpp:67-84, 893-903` | the two extra output flags dyld-1378 tests, and every flag's use |
| D3 | `Libraries/dyld/dyld/DyldProcessConfig.cpp:63-65`, `DyldDelegates.cpp:75-77`, `dyldMain.cpp:61`, `DyldRuntimeState.cpp:53` | the `<libamfi.h>` include and the compile guards that need it |
| D4 | `Kernel/xnu/bsd/sys/codesign.h`, `Kernel/xnu/osfmk/kern/cs_blobs.h` | the code-signing flags of a process |
| D5 | `Kernel/xnu/security/mac_policy.h` (`mpo_policy_syscall`), `Kernel/xnu/bsd/kern/syscalls.master` (`__mac_syscall`) | how a process calls a policy by name |
| D6 | `Kernel/Extensions/Image4/include/dyld_policy.h` | the name of the policy, the call number and the structure both sides use |

D1 gives the output flag values 1<<0 to 1<<7. D2 gives 1<<8 and 1<<9. D1
gives `AMFI_DYLD_INPUT_PROC_IN_SIMULATOR` = 1<<0; the other two input flags
(1<<1, 1<<2) are inferred from their order in D1's call site.

## Behavior

`amfi_check_dyld_policy_self(input_flags, output_flags)` returns 0 on success
and stores a mask of `AMFI_DYLD_OUTPUT_*` flags in `*output_flags`; a nonzero
return makes dyld use zero flags (D1).

The function calls `__mac_syscall("Image4", 1, &call)` with `input_flags` in
`call.input_flags` and stores `call.output_flags`. If the call fails (no
policy, a fault), it returns -1 and stores zero: a process whose policy cannot
be asked is allowed nothing.

The kernel answers from one table (`Kernel/Extensions/Image4/src/dyld_policy.c`,
`Docs/design/CODESIGN-ENFORCEMENT.md` section 5):

| process | flags |
| --- | --- |
| not valid | none |
| setuid or setgid, `AMFI_DYLD_INPUT_PROC_HAS_RESTRICT_SEG`, `CS_RESTRICT` | none |
| platform binary | `AT_PATH` |
| library validation or the runtime flag | `AT_PATH`, `EMBEDDED_VARS` |
| the same with `com.apple.security.cs.allow-dyld-environment-variables` | also `PATH_VARS`, `PRINT_VARS`, `FALLBACK_PATHS`, `DEVELOPMENT_VARS` |
| any other accepted program | all ten |

What dyld does without a flag:

- it prunes `DYLD_*` from the environment unless `PRINT_VARS`, `PATH_VARS` or
  `CUSTOM_SHARED_CACHE` is set (`DyldProcessConfig.cpp:950-955`), so the
  children of such a process do not see them either;
- `DYLD_INSERT_LIBRARIES` and the path variables need `PATH_VARS`;
- without `FALLBACK_PATHS` it uses the restricted fallback list (`/usr/lib`,
  `/System/Library/Frameworks`);
- without `FAILED_LIBRARY_INSERTION` a library that cannot be inserted stops
  the program, and without `LIBRARY_INTERPOSING` nothing is interposed.

Zero flags is also what `SyscallDelegate::amfiFlags` uses when the query
fails (`DyldDelegates.cpp:212-214`).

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
- `Tests/host/libamfi` (Linux host) checks that the input flags reach the
  call unchanged, that each output flag comes back as the policy gave it, and
  that a failing call allows nothing.
- `Tests/host/image4` checks the table, with a case for each flag.
- `Tests/boot/smoke-codesign.sh` starts programs with `DYLD_INSERT_LIBRARIES`
  under each kind of signature.

## Open points

- The values of the two input flags 1<<1 and 1<<2 are inferred (no published
  header is in the pinned trees); 1<<1 is used as the `__RESTRICT` flag.
- What macOS answers for a program of the system: R261 (`pending-probe`,
  `security/codesign:system-program-variables`).
- Apple's libamfi is not open source; this is a clean-room model of the
  contract dyld relies on.
