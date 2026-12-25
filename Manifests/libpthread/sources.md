<!-- SPDX-License-Identifier: BSD-2-Clause -->
<!-- Copyright (c) 2026 The GRAPHYX Authors -->

# libpthread source coverage

Pinned tree: `Libraries/libpthread` (libpthread-539.100.4, commit
`1f4f5265b319111142f1bf3a27d4484ef5a98314`, APSL-2.0). The manifest builds
13 C and assembly files into `libsystem_pthread.dylib` on both targets:

- Core pthreads: `src/pthread.c`, `src/pthread_asm.s`,
  `src/pthread_atfork.c`, `src/pthread_cancelable.c`,
  `src/variants/pthread_cancelable_cancel.c`, `src/pthread_cond.c`,
  `src/pthread_cwd.c`, `src/pthread_dependency.c`, `src/pthread_mutex.c`,
  `src/pthread_rwlock.c`, `src/pthread_tsd.c` and `src/qos.c`.
- Resolver: `src/resolver/resolver.c`.

The manifest stages six generated or local headers: the XNU external
`architecture/i386/asm_help.h` and `architecture/i386/reg_help.h`, the
XNU `arm64/machine_machdep.h`, the clean-room `pthread_internal_prefix.h`
and `pthread_self_restrict_impl.h` (declarations the pinned headers omit
and the os/thread_self_restrict API no-op, ADR-102), and
`mach-o/getsect.h` from libSystem-headers.

Not built (57 files in the pinned tree):

- `kern/kern_init.c`, `kern/kern_support.c`, `kern/kern_synch.c`: the
  kernel-side pthread kmod (module start/stop, psynch wait queues), not
  part of the userspace dylib.
- `tests/`: 54 upstream test programs and their Makefile, not linked into
  the dylib.
