<!-- SPDX-License-Identifier: BSD-2-Clause -->
<!-- Copyright (c) 2026 The GRAPHYX Authors -->

# libsystem_coreservices sources

Clean-room BSD-2-Clause code in `Libraries/libsystem_coreservices` (ADR-150).
No Apple source, `.tbd` file or SDK copy is used. Names and prototypes come
from `Libraries/libSystem/init.c:133,276`, `Libraries/Libc/gen/confstr.c`
(`dirhelper_which_t`, `DIRHELPER_USER_LOCAL*`), the `_set_user_dir_suffix`
callers in `Frameworks/Security` (`trust/acme/main-acme.m:145`,
`supd/main.m:89,142`, `trustd/trustd.c`) and Apple's `dirhelper(8)` manual
page.

Translation units:

- `src/dirhelper.c` — `_dirhelper` (per-user directories under
  `$HOME/.dirhelper/{0,T,C}`, created with mode 0700 on demand),
  `_set_user_dir_suffix` and `_libcoreservices_fork_child`.

Headers: `include/dirhelper_priv.h` (ours), exported by
`Manifests/libsystem_coreservices-headers`; Libc's `confstr.c` includes it
and declares that component as a dependency. Links Libc, libsyscall,
libmalloc and libplatform (`memcpy`, `strlen`, `strcmp`, `strchr`);
`forge check-links` reports no gaps. Expected exports are in
`Docs/spec/libsystem_coreservices-exports.md` (3 names, both targets); the
component test is `Tests/userland/libsystem_coreservices/`.
