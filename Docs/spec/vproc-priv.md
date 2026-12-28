<!-- SPDX-License-Identifier: BSD-2-Clause -->
<!-- Copyright (c) 2026 The GRAPHYX Authors -->

# liblaunch: vproc.h and vproc_priv.h

This spec covers the small part of launchd's `<vproc.h>` and private `<vproc_priv.h>` that
Apple's published programs use: for dyld the `vproc_gsk_t` keys and
`vproc_swap_integer()`, for `nohup` `_vprocmgr_detach_from_console()`. Apple's libxpc has
the functions, and so does ours (`Libraries/libxpc/src/bootstrap.c`, ADR-184, ADR-202);
libdyld links it upward.

## Sources

- **D1** — Apple's open-source launchd, `liblaunch/vproc_priv.h`
  (https://github.com/apple-oss-distributions/launchd/blob/main/liblaunch/vproc_priv.h):
  the `vproc_gsk_t` enumerators and the `vproc_swap_integer()` declaration.
- **D2** — Apple's open-source launchd, `liblaunch/libvproc.c`
  (https://github.com/apple-oss-distributions/launchd/blob/main/liblaunch/libvproc.c):
  `vproc_swap_integer()` sends the request to launchd over the bootstrap
  port (the process's job port when `vp` is not null) and returns `NULL` on
  success, or a non-null `vproc_err_t` value on failure.

- **D3** — the same file, `_vprocmgr_detach_from_console()`: it switches the caller to the
  session named by `VPROCMGR_SESSION_BACKGROUND`, whose bootstrap port becomes the
  caller's, and returns `NULL` on success.
- **D4** — `Commands/shell_cmds/nohup/nohup.c`: it calls the function with flags 0 before it
  runs the command, and gives up when the answer is not `NULL`.

## Interface

- `typedef struct vproc_s *vproc_t;`
- `typedef void *vproc_err_t;`
- `vproc_gsk_t` has the enumerator order of D1; `VPROC_GSK_IS_MANAGED` is the
  sixth value (`5`).
- `vproc_err_t vproc_swap_integer(vproc_t vp, vproc_gsk_t key, int64_t *inval, int64_t *outval);`
  A null `vp` addresses the bootstrap port. On success `*outval` holds the
  key's value when `outval` is not null; the call returns null. On failure
  `*outval` is left alone and the return value is non-null.

- `typedef uint64_t vproc_flags_t;`
- `vproc_err_t _vprocmgr_detach_from_console(vproc_flags_t flags);`
  Asks launchd for the bootstrap port of the user's background session
  (`switch_session` of `bootstrap_protocol.defs`) and takes it in place of the caller's own,
  which programs it then runs inherit. A process without a bootstrap port is in no
  session, so there is nothing to leave and the call succeeds.

dyld's `LibSystemHelpers::isLaunchdOwned()` passes a null `vp`, null `inval`,
`VPROC_GSK_IS_MANAGED` and an `int64_t` out value, and treats a non-zero
answer after the call as "managed by launchd"; a failed call leaves the zero
initialiser and answers false.

## Open points

- launchd itself is not built yet, so the call finds no server and fails,
  which `isLaunchdOwned()` takes as "not managed by launchd".
- dyld itself does not import `_vproc_swap_integer`. `LibSystemHelpers.cpp` is
  built into libdyld only; dyld calls `libSystemHelpers.isLaunchdOwned()`
  through the helper pointer that libSystem fills in at run time, so the
  dyld link never references `_vproc_swap_integer` (ADR-134).

## Probes

- The component tests for libdyld and dyld assert through `forge check-links`
  that `_vproc_swap_integer` is the only undefined symbol of libdyld, that it
  is listed under provider `launchd`, and that dyld has no undefined symbols
  and no gap.
