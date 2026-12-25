<!-- SPDX-License-Identifier: BSD-2-Clause -->
<!-- Copyright (c) 2026 The GRAPHYX Authors -->

# libsystem_m source coverage

Pinned tree: `Libraries/msun` (freebsd/freebsd-src `release/14.5.0`, commit
`4099b5c828800776fda3eccd6537ceed638a2a8b`, `lib/msun`; `Manifests/msun/PROVENANCE`,
`VENDORS` name `msun`). The tree holds 473 files
(`git ls-files Libraries/msun | wc -l`), kept pristine; the manifest selects the
sources per target (`Manifests/libsystem_m/manifest.toml`).

Counts from the manifest and the tree:

| set | x86_64 | arm64 |
|---|---|---|
| msun common (`src/` 191, `bsdsrc/b_tgamma.c` 1) | 192 | 192 |
| msun `ld80/` long double (15 of 18 `.c`) | 15 | 0 |
| msun `src/` long double (`*l.c`, 40) | 40 | 0 |
| clean-room `Libraries/libsystem_m` (`fenv.c`, `darwin_math.c`, `darwin_complex.c`, `darwin_extra.c`, `darwin_inline.c`) | 5 | 5 |
| **total C sources built** | **252** | **197** |

Every `msun/src/*.c` (231) is built by one target or the other: 191 on both, 40
long double ones on x86_64 only (arm64 has no 80-bit long double; IEEE
quadmath is not part of either target's ABI). `src/` also holds 10 headers
(used through the include path). All 473 tree files are committed, including the
unselected ones below.

## Excluded, with reason (ADR-122)

- `ld128/` (21 files): 128-bit long double. x86_64 is 80-bit `ld80`; arm64 long
  double is double. No target uses it.
- `ld80/` (3 of 18 `.c` not built): `b_expl.c`, `b_logl.c` (the old `expl`/
  `logl` are built from `src/e_expl.c` and `src/e_logl.c`) and `e_powl.c`
  (FreeBSD's ld80 `powl` calls `__tlv_bootstrap` for thread-local errno; the
  clean-room `darwin_math.c` supplies a `powl` built from `logl`/`expl`).
  The 5 `ld80/*.h` headers are included by the compiled long double sources.
- `bsdsrc/` (2 of 3 `.c` not built): `b_exp.c`, `b_log.c` (old bsdsrc
  `exp`/`log`; `src/` versions are built).
- `amd64/` (26), `i387/` (54), `arm/` (7), `aarch64/` (3), `powerpc/` (4),
  `riscv/` (4): FreeBSD's per-architecture fenv, asm and endian helpers.
  GRAPHYX supplies the Darwin fenv in the clean-room `Libraries/libsystem_m/fenv.c`
  and builds only C, so these are not compiled.
- `tests/` (22): upstream test programs, not library sources.
- `man/` (60), `Makefile`, `Makefile.depend`, `Symbol.map`: documentation and
  FreeBSD build metadata.

## Clean-room layer (`Libraries/libsystem_m`)

- `fenv.c`: the C17 `<fenv.h>` interface against the x86_64 x87/MXCSR state and
  arm64 FPCR/FPSR, including the Darwin `fegetenv`/`fesetenv` encodings.
- `darwin_math.c`: Darwin entry points msun does not define on their own:
  `__math_errhandling`, the `__sincos*` pointer forms, `__sinpi*`/`__cospi*`/
  `__tanpi*`, `__exp10*`, `__fpclassify(d/f/l)`, `__isnormal*`, `__isfinite*`,
  `__isinf*`, `__isnan*`, `__signbit*`, `ldexp` (double, from `scalbn`), and
  `powl` (see above).
- `darwin_complex.c`: the long double complex functions (`csinl`, `ccosl`,
  `ctanl`, `csinhl`, `ccoshl`, `ctanhl`) written for x86_64's 80-bit long
  double, which msun does not publish.
- `darwin_extra.c`, `darwin_inline.c`: the small `libsystem_m.tbd` exports msun
  lacks: `_FE_DFL_ENV`, `__FE_DFL_DISABLE_*_DENORMS_ENV`, `__Libm_version`,
  `__fpclassify`, `__isnan`, `isinf`, `__nan`, `__inf*`, `nextafterd`,
  `rinttol`, `roundtol`, `matherr`, `__fegetfltrounds`, the `__inline_*`
  function forms, the `__sincos*_stret` pairs and (x86_64) `fegetexcept`/
  `fesetexcept`.

The public headers installed with Libc (`Manifests/Libc/include/{math.h,fenv.h,
complex.h,tgmath.h}`) are staged into this component's sysroot by the
`[[generate]]` steps. Apple's `libsystem_m.tbd` symbols still not exported
(SIMD vector, matrix, `_Float16`, `$fenv_access_off` families) are listed in
`Docs/spec/libsystem_m-exports.md` under Gap (ADR-121).

The manifest links against `libplatform` only; the undefined imports are
`_memset` (x86_64) and `_bzero` (arm64), both exported by
`libsystem_platform.dylib`. `forge check-links` passes on both targets with no
gaps, and Libc's former `libsystem_m` gaps (`_fegetenv`, `_fegetround`,
`_fesetenv`, `_fma`) are closed: Libc now declares `libsystem_m` in its
`deps.internal` (ADR-123).
