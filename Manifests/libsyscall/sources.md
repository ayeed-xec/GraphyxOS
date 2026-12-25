<!-- SPDX-License-Identifier: BSD-2-Clause -->
<!-- Copyright (c) 2026 The GRAPHYX Authors -->

# libsyscall source coverage

Pinned tree: `Kernel/xnu/libsyscall` (xnu-12377.121.6, APSL-2.0). The
manifest builds 170 sources into `libsystem_kernel.dylib` on both targets:
143 `.c`, 20 `.defs` (MIG definition files) and 7 `.s`. By directory:

- `custom/`: 1 C source (`custom/errno.c`).
- `mach/`: 51 C and `.defs` sources, plus `mach/servers/` 1.
- `os/`: 4 sources.
- `wrappers/`: 56 sources; `wrappers/cancelable/` 9;
  `wrappers/legacy/` 22; `wrappers/libproc/` 2;
  `wrappers/skywalk/` 8; `wrappers/spawn/` 2;
  `wrappers/string/` 8; `wrappers/unix03/` 6.

Generated and staged inputs: the MIG internal headers from the project's
"Generate MIG Headers" phase (`forge mig`), the system-call stubs generated
from the kernel's `syscalls.master` (`forge syscalls stubs`, one `stubs.S`),
the Mach traps and exc server side, and the staged XNU headers
`architecture/i386/asm_help.h`, `architecture/i386/reg_help.h`,
`arm64/machine_machdep.h` and `ptrcheck.h`.

Not built (19 files in the pinned tree):

- `custom/` assembly sources (`__fork.s`, `__getpid.s`, `__gettimeofday.s`,
  `__kdebug_trace_string.s`, `__lseek.s`, `__pipe.s`, `__ptrace.s`,
  `__sigaltstack.s`, `__sigreturn.s`, `__syscall.s`, `__thread_selfid.s`,
  `__thread_selfusage.s`, `__vfork.s`, `custom.s`) and `custom/dummy.c`:
  the syscall stubs come from the generated `stubs.S` (ADR-91).
- `mach/ledger.defs`: not listed in the `LIBsyscall_Dynamic` target's
  sources in the pinned project.
- `wrappers/select-base.c`, `wrappers/sigsuspend-base.c` and
  `wrappers/cancelable/fcntl-base.c`: source fragments included by the
  cancelable/legacy wrappers, not separate translation units.
