<!-- SPDX-License-Identifier: BSD-2-Clause -->
<!-- Copyright (c) 2026 The GRAPHYX Authors -->

# libsystem_sandbox sources

Clean-room BSD-2-Clause code in `Libraries/libsystem_sandbox` (ADR-149). No
Apple source, `.tbd` file or SDK copy is used. Names and prototypes come
from Apple's `sandbox_init(3)` manual page and the callers in
`Frameworks/Security`, `Services/configd` and `Libraries/Libnotify/tests`;
the failure case follows `__mac_syscall` in `Kernel/xnu/security/mac_base.c`.

Translation units:

- `src/sandbox.c` — the six entry points; every request that would install a
  sandbox or issue an extension fails with `ENOTSUP`, queries return 0.

Headers: `include/sandbox.h` (ours). Links Libc, libsyscall and libmalloc;
`forge check-links` reports no gaps. Expected exports are in
`Docs/spec/libsystem_sandbox-exports.md` (6 names, both targets); the
component test is `Tests/userland/libsystem_sandbox/`.
