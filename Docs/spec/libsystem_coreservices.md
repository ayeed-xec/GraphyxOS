<!-- SPDX-License-Identifier: BSD-2-Clause -->
<!-- Copyright (c) 2026 The GRAPHYX Authors -->

# libsystem_coreservices: per-user directory helper

`libsystem_coreservices.dylib` answers `confstr(3)` and startup code with
the per-user directory paths and the optional user directory suffix, and
enumerates the standard system directories (`sysdir(3)`). Apple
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
| M2 | Apple public manual page `sysdir(3)`: https://keith.github.io/xcode-man-pages/sysdir.3.html |
| P1 | `include/NSSystemDirectories.h` and `gen/NSSystemDirectories.c` of Apple's published Libc-997.90.3: the numeric values, and which domains have which directory |
| P2 | `Frameworks/CoreFoundation/Sources/CoreFoundation/include/CFPriv.h` (`CFSearchPathDirectory`, `CFSearchPathDomainMask`) and `CFSystemDirectories.c`, which passes them to `sysdir` unchanged |
| P3 | Apple Developer Forums, a DTS engineer's comparison of 10.14.6 and 10.15: the system domain of `applicationDirectory` is `/System/Applications` since 10.15: https://developer.apple.com/forums/thread/118366 |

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
6. `sysdir_start_search_path_enumeration(dir, domainMask)` returns the state
   for the first path, or 0 for an unknown directory or a mask with none of the
   four domains. `sysdir_get_next_search_path_enumeration(state, path)` stores
   the next path in `path` (`PATH_MAX` bytes) and returns the state for the
   call after it, or 0 when there is none (M2).
7. Paths come in search order: user (`~`), local, network (`/Network`), system
   (`/System`). `~` is not expanded. A directory that a domain does not have is
   skipped (M2, P1). `SYSDIR_DIRECTORY_ALL_APPLICATIONS` and
   `SYSDIR_DIRECTORY_ALL_LIBRARIES` return all their directories for one domain
   before the next domain (P1).
8. The system's own applications are in `/System/Applications`, with their
   `Utilities` and `Demos` (P3). `/Developer` and
   `/Library/Application Support` have no copy under `/System`: the system
   domain gives the local path, once if both domains are asked for (P1).
9. `NEXT_ROOT` goes before every path but the user's, unless the process has
   changed its uid or gid (M2).
10. `NSStartSearchPathEnumeration` and `NSGetNextSearchPathEnumeration`, the
    names before macOS 10.12, do the same (M2).

## Exports

7 names on both targets: see `Docs/spec/libsystem_coreservices-exports.md`.

## Tests

`Tests/userland/libsystem_coreservices/` builds the dylib for both targets,
checks identity, the Libc link, `forge check-links`, the export list, and a host
compile of `src/dirhelper.c` checking Behavior 2-3 in a temporary home, and
one of `src/sysdir.c` checking Behavior 6-10 with and without `NEXT_ROOT`.
Not verified: running the dylib on target.

## Gaps

11 further names of the 18-name SDK comparison are not declared in the
sources above and are not recorded (count: 11, to be rerun under ADR-13).
`_get_user_dir_suffix` is not included because nothing that is published
declares it. M2 also has `NEXT_ROOT` ignored when the process is signed with
entitlements; only the uid and gid are checked so far.
