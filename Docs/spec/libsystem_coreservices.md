<!-- SPDX-License-Identifier: BSD-2-Clause -->
<!-- Copyright (c) 2026 The GRAPHYX Authors -->

# libsystem_coreservices: per-user directory helper

`libsystem_coreservices.dylib` answers `confstr(3)` and startup code with
the per-user directory paths and the optional user directory suffix. Apple
does not publish it; our copy is clean-room BSD-2-Clause code in
`Libraries/libsystem_coreservices` (ADR-150).

## Sources

| Id | Source |
|---|---|
| M1 | Apple public manual page `dirhelper(8)`: https://keith.github.io/xcode-man-pages/dirhelper.8.html |
| C1 | `Libraries/libSystem/init.c:133` (`extern char *_dirhelper(int, char *, size_t);`), `:276` (`.dirhelper = _dirhelper`) and `_libcoreservices_fork_child` on fork |
| C2 | `Libraries/Libc/gen/confstr.c` (`dirhelper_which_t`, `DIRHELPER_USER_LOCAL` 0, `DIRHELPER_USER_LOCAL_TEMP` 1, `DIRHELPER_USER_LOCAL_CACHE` 2, the three calls and their errno handling) |
| C3 | `Frameworks/Security/trust/acme/main-acme.m:145-146`, `Frameworks/Security/supd/main.m:89,142`, `trustd/trustd.c` (`_set_user_dir_suffix` returns bool, then `confstr(_CS_DARWIN_USER_TEMP_DIR)`) |
| C4 | `Frameworks/Security/trust/acme/main-acme.m:25`, `trustd/trustdFileHelper/main.m:17`, `supd/supd.m:48` (`#include <dirhelper_priv.h>`) |

## Behavior

1. The per-user base is `$HOME/.dirhelper` (`$HOME` unset or empty:
   `ENOENT`). There is no dirhelper daemon; the directories are created on
   demand with mode 0700.
2. `_dirhelper(which, path, pathlen)`:
   - `DIRHELPER_USER_LOCAL` (0) returns `<base>/0`;
   - `DIRHELPER_USER_LOCAL_TEMP` (1) returns `<base>/T`, or
     `<base>/T/<suffix>` after `_set_user_dir_suffix`;
   - `DIRHELPER_USER_LOCAL_CACHE` (2) returns `<base>/C`, or
     `<base>/C/<suffix>` after `_set_user_dir_suffix`;
   - creates the path, copies it into `path`, and returns `path`;
   - returns NULL with `errno` `EINVAL` (bad `which` or NULL/zero path),
     `ENOENT` (no home directory), `ENAMETOOLONG`, `ERANGE` (buffer too
     small) or the `mkdir` error.
3. `_set_user_dir_suffix(suffix)` rejects NULL, empty, `"."`, `".."` and any
   suffix containing `/` or 128 bytes or more, returning false with
   `errno = EINVAL`; otherwise stores the suffix and returns true.
4. `_libcoreservices_fork_child()` is a no-op: the module holds no locks.
5. The 15 names whose names appear only in the SDK comparison are not
   included.

## Exports

3 names on both targets: see `Docs/spec/libsystem_coreservices-exports.md`.

## Tests

`Tests/userland/libsystem_coreservices/` builds the dylib for both targets,
checks identity, the Libc link, `forge check-links`, the export list, and a host
compile of `src/dirhelper.c` checking Behavior 2-3 in a temporary home.
Not verified: running the dylib on target.

## Gaps

15 further names of the 18-name SDK comparison are not declared in the
sources above and are not recorded (count: 15, to be rerun under ADR-13).
`_get_user_dir_suffix` and the `<sysdir.h>` functions
`sysdir_start_search_path_enumeration` / `sysdir_get_next_search_path_enumeration`
(called by `Frameworks/CoreFoundation/CFSystemDirectories.c:50`) are not
included because their header `dirhelper_priv.h` (`CoreServicesSPI.h`) and
`sysdir.h` are absent from the tree and their constant values are not in
the sources above.
