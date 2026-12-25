<!-- SPDX-License-Identifier: BSD-2-Clause -->
<!-- Copyright (c) 2026 The GRAPHYX Authors -->

# liblaunch: vproc_priv.h

This spec covers the small part of launchd's private `<vproc_priv.h>` that
dyld includes: the `vproc_gsk_t` keys and `vproc_swap_integer()`. The library
that implements it (`liblaunch`) is not part of GRAPHYX yet, so the function
is a known link gap for libdyld only, recorded in
`Manifests/known-gaps.toml` with provider `launchd` (ADR-110, ADR-111).

## Sources

- **D1** — Apple's open-source launchd, `liblaunch/vproc_priv.h`
  (https://github.com/apple-oss-distributions/launchd/blob/main/liblaunch/vproc_priv.h):
  the `vproc_gsk_t` enumerators and the `vproc_swap_integer()` declaration.
- **D2** — Apple's open-source launchd, `liblaunch/libvproc.c`
  (https://github.com/apple-oss-distributions/launchd/blob/main/liblaunch/libvproc.c):
  `vproc_swap_integer()` sends the request to launchd over the bootstrap
  port (the process's job port when `vp` is not null) and returns `NULL` on
  success, or a non-null `vproc_err_t` value on failure.

## Interface

- `typedef struct vproc_s *vproc_t;`
- `typedef void *vproc_err_t;`
- `vproc_gsk_t` has the enumerator order of D1; `VPROC_GSK_IS_MANAGED` is the
  sixth value (`5`).
- `vproc_err_t vproc_swap_integer(vproc_t vp, vproc_gsk_t key, int64_t *inval, int64_t *outval);`
  A null `vp` addresses the bootstrap port. On success `*outval` holds the
  key's value when `outval` is not null; the call returns null. On failure
  `*outval` is left alone and the return value is non-null.

dyld's `LibSystemHelpers::isLaunchdOwned()` passes a null `vp`, null `inval`,
`VPROC_GSK_IS_MANAGED` and an `int64_t` out value, and treats a non-zero
answer after the call as "managed by launchd"; a failed call leaves the zero
initialiser and answers false.

## Open points

- `liblaunch` (launchd's vproc client) is not built yet. libdyld links with
  `_vproc_swap_integer` left undefined as a known gap; calling
  `isLaunchdOwned()` needs liblaunch loaded before it can succeed.
- dyld itself has no `_vproc_swap_integer` gap. `LibSystemHelpers.cpp` is
  built into libdyld only; dyld calls `libSystemHelpers.isLaunchdOwned()`
  through the helper pointer that libSystem fills in at run time, so the
  dyld link never references `_vproc_swap_integer` (ADR-134).

## Probes

- The component tests for libdyld and dyld assert through `forge check-links`
  that `_vproc_swap_integer` is the only undefined symbol of libdyld, that it
  is listed under provider `launchd`, and that dyld has no undefined symbols
  and no gap.
