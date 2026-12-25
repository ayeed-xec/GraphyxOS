<!-- SPDX-License-Identifier: BSD-2-Clause -->
<!-- Copyright (c) 2026 The GRAPHYX Authors -->

# libsystem_sandbox: process sandbox entry points

`libsystem_sandbox.dylib` is the libSystem member that installs a process
sandbox and asks whether an operation is permitted inside one. Apple does
not publish it standalone; our copy is clean-room BSD-2-Clause code in
`Libraries/libsystem_sandbox` (ADR-149).

## Sources

| Id | Source |
|---|---|
| M1 | Apple public manual page `sandbox_init(3)`: https://keith.github.io/xcode-man-pages/sandbox_init.3.html |
| C1 | `Frameworks/Security/trust/acme/main-acme.m:178` (`sandbox_init_with_parameters`, `SANDBOX_NAMED`) |
| C2 | `Frameworks/Security/trust/trustd/trustd.c:1049` (`sandbox_init_with_parameters`) |
| C3 | `Frameworks/Security/trust/trustd/trustdFileHelper/main.m:84` (`sandbox_init_with_parameters`) |
| C4 | `Frameworks/Security/OSX/libsecurity_codesigning/CodeSigningHelper/main.c:192` (`sandbox_init`, `sandbox_free_error`) |
| C5 | `Frameworks/Security/OSX/libsecurity_keychain/xpc/main.c:265` (`sandbox_extension_issue_file`, `SANDBOX_EXTENSION_CANONICAL`) |
| C6 | `Libraries/Libnotify/tests/notify_loopback_test_helper.c:49-50`, `notify_shm_deny_test_helper.c:46,55` |
| C7 | `Services/configd/SystemConfiguration.fproj/SCPOpen.c:419` (`sandbox_check`), `Frameworks/Security/OSX/authd/main.c` (`sandbox_check_by_audit_token`) |
| K1 | `Kernel/xnu/security/mac_base.c:1563-1596` (`__mac_syscall`, syscall 381): returns `ENOPOLICY` when no MAC policy named in the request is registered |

## Behavior

1. `sandbox_init(profile, flags, errorbuf)` and
   `sandbox_init_with_parameters(profile, flags, parameters, errorbuf)` never
   report success on this kernel: there is no sandbox policy (K1), so they
   cannot apply a sandbox. They set `errno = ENOTSUP`, store a
   `malloc`-allocated message in `*errorbuf` when `errorbuf` is not NULL,
   and return `-1` (M1, ADR-149).
2. `sandbox_free_error(errorbuf)` frees a message returned by (1) and does
   nothing for NULL.
3. `sandbox_extension_issue_file(extension_class, path, flags)` returns NULL
   with `errno = ENOTSUP`, because no sandbox exists to issue a token for
   (C5, ADR-149).
4. `sandbox_check(pid, operation, type, ...)` and
   `sandbox_check_by_audit_token(audit_token, operation, type, ...)` return
   `0` (permitted): no sandbox policy denies anything on this kernel, which
   is the answer an unsandboxed process gets on macOS (C7, ADR-149).
5. The `type` argument is declared `int` here; the `SANDBOX_FILTER_*` and
   `SANDBOX_CHECK_*` constants are not defined because their values do not
   appear in the allowed sources.

## Exports

6 names on both targets: see `Docs/spec/libsystem_sandbox-exports.md`.

## Tests

`Tests/userland/libsystem_sandbox/` builds the library for both targets
and checks the install identity, the Libc link, `forge check-links`, the export
list, and a host compile of `src/sandbox.c` checking each return value and
`errno` in Behavior 1-4. Not verified: running the dylib on target.

## Gaps

The other 160 names of the 166-name SDK comparison are not declared in the
sources above and are not recorded (count: 160, to be rerun under ADR-13).
