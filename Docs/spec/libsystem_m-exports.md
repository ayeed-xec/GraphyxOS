<!-- SPDX-License-Identifier: BSD-2-Clause -->
<!-- Copyright (c) 2026 The GRAPHYX Authors -->

# libsystem_m exports

Expected symbol list for `libsystem_m.dylib` from the pinned tree
`Libraries/msun` (FreeBSD release/14.5.0, commit 4099b5c82880) plus the
clean-room Darwin layer in `Libraries/libsystem_m` (ADR-121). The list was
recorded from the built dylib with `llvm-nm -gUj` and is the contract the
component test enforces; Mach-O names carry a leading underscore. The built
dylib has **397** exports on `x86_64-graphyx` and **376** on
`arm64-graphyx` (measured with `llvm-nm -gUj`). Both targets export the
**375** symbols listed under Both targets; `x86_64-graphyx` additionally
exports 22 x86_64-only symbols (the 80-bit long double tables and kernels,
`fegetexcept`/`fesetexcept` and `__FE_DFL_DISABLE_SSE_DENORMS_ENV`), and
`arm64-graphyx` exports one arm64-only symbol, `__FE_DFL_DISABLE_DENORMS_ENV`.

Besides Apple's public API the dylib also exports the FreeBSD msun internals the
sources define (`___ieee754_rem_pio2`, the `__kernel_*` helpers, the
`__ldexp_*`/`__frexp_*` shared objects); they are internal to this tree and not
a stability promise. Apple's `libsystem_m.tbd` (macOS 26.5) lists
**846** symbols for `x86_64-macos` and **444** for
`arm64e-macos`; the ones this dylib does not export are recorded under Gap.

## Exports

Both targets:
  `__FE_DFL_ENV`, `___Libm_version`, `___cospi`, `___cospif`, `___exp10`,
  `___exp10f`, `___fegetfltrounds`, `___fpclassify`, `___fpclassifyd`,
  `___fpclassifyf`, `___fpclassifyl`, `___ieee754_rem_pio2`,
  `___ieee754_rem_pio2f`, `___inf`, `___inff`, `___infl`,
  `___inline_isfinited`, `___inline_isfinitef`, `___inline_isfinitel`,
  `___inline_isinfd`, `___inline_isinff`, `___inline_isinfl`,
  `___inline_isnand`, `___inline_isnanf`, `___inline_isnanl`,
  `___inline_isnormald`, `___inline_isnormalf`, `___inline_isnormall`,
  `___inline_signbitd`, `___inline_signbitf`, `___inline_signbitl`,
  `___isfinite`, `___isfinited`, `___isfinitef`, `___isfinitel`, `___isinf`,
  `___isinfd`, `___isinff`, `___isinfl`, `___isnan`, `___isnand`, `___isnanf`,
  `___isnanl`, `___isnormal`, `___isnormald`, `___isnormalf`, `___isnormall`,
  `___kernel_cos`, `___kernel_cosdf`, `___kernel_rem_pio2`, `___kernel_sin`,
  `___kernel_sindf`, `___kernel_tan`, `___kernel_tandf`, `___ldexp_cexp`,
  `___ldexp_cexpf`, `___ldexp_exp`, `___ldexp_expf`, `___math_errhandling`,
  `___nan`, `___signbit`, `___signbitd`, `___signbitf`, `___signbitl`,
  `___sincos`, `___sincos_stret`, `___sincosf`, `___sincosf_stret`,
  `___sincospi`, `___sincospi_stret`, `___sincospif`, `___sincospif_stret`,
  `___sinpi`, `___sinpif`, `___tanpi`, `___tanpif`, `__scan_nan`, `_acos`,
  `_acosf`, `_acosh`, `_acoshf`, `_acoshl`, `_acosl`, `_asin`, `_asinf`,
  `_asinh`, `_asinhf`, `_asinhl`, `_asinl`, `_atan`, `_atan2`, `_atan2f`,
  `_atan2l`, `_atanf`, `_atanh`, `_atanhf`, `_atanhl`, `_atanl`, `_cabs`,
  `_cabsf`, `_cabsl`, `_cacos`, `_cacosf`, `_cacosh`, `_cacoshf`, `_cacoshl`,
  `_cacosl`, `_carg`, `_cargf`, `_cargl`, `_casin`, `_casinf`, `_casinh`,
  `_casinhf`, `_casinhl`, `_casinl`, `_catan`, `_catanf`, `_catanh`,
  `_catanhf`, `_catanhl`, `_catanl`, `_cbrt`, `_cbrtf`, `_cbrtl`, `_ccos`,
  `_ccosf`, `_ccosh`, `_ccoshf`, `_ccoshl`, `_ccosl`, `_ceil`, `_ceilf`,
  `_ceill`, `_cexp`, `_cexpf`, `_cexpl`, `_cimag`, `_cimagf`, `_cimagl`,
  `_clog`, `_clogf`, `_clogl`, `_conj`, `_conjf`, `_conjl`, `_copysign`,
  `_copysignf`, `_copysignl`, `_cos`, `_cosf`, `_cosh`, `_coshf`, `_coshl`,
  `_cosl`, `_cospi`, `_cospif`, `_cospil`, `_cpow`, `_cpowf`, `_cpowl`,
  `_cproj`, `_cprojf`, `_cprojl`, `_creal`, `_crealf`, `_creall`, `_csin`,
  `_csinf`, `_csinh`, `_csinhf`, `_csinhl`, `_csinl`, `_csqrt`, `_csqrtf`,
  `_csqrtl`, `_ctan`, `_ctanf`, `_ctanh`, `_ctanhf`, `_ctanhl`, `_ctanl`,
  `_drem`, `_dremf`, `_erf`, `_erfc`, `_erfcf`, `_erfcl`, `_erff`, `_erfl`,
  `_exp`, `_exp2`, `_exp2f`, `_exp2l`, `_expf`, `_expl`, `_expm1`, `_expm1f`,
  `_expm1l`, `_fabs`, `_fabsf`, `_fabsl`, `_fdim`, `_fdimf`, `_fdiml`,
  `_feclearexcept`, `_fegetenv`, `_fegetexceptflag`, `_fegetround`,
  `_feholdexcept`, `_feraiseexcept`, `_fesetenv`, `_fesetexceptflag`,
  `_fesetround`, `_fetestexcept`, `_feupdateenv`, `_finite`, `_finitef`,
  `_floor`, `_floorf`, `_floorl`, `_fma`, `_fmaf`, `_fmal`, `_fmax`, `_fmaxf`,
  `_fmaxl`, `_fmin`, `_fminf`, `_fminl`, `_fmod`, `_fmodf`, `_fmodl`,
  `_frexp`, `_frexpf`, `_frexpl`, `_gamma`, `_gamma_r`, `_gammaf`,
  `_gammaf_r`, `_hypot`, `_hypotf`, `_hypotl`, `_ilogb`, `_ilogbf`, `_ilogbl`,
  `_isinf`, `_isnan`, `_isnanf`, `_j0`, `_j0f`, `_j1`, `_j1f`, `_jn`, `_jnf`,
  `_ldexp`, `_ldexpf`, `_ldexpl`, `_lgamma`, `_lgamma_r`, `_lgammaf`,
  `_lgammaf_r`, `_lgammal`, `_lgammal_r`, `_llrint`, `_llrintf`, `_llrintl`,
  `_llround`, `_llroundf`, `_llroundl`, `_log`, `_log10`, `_log10f`,
  `_log10l`, `_log1p`, `_log1pf`, `_log1pl`, `_log2`, `_log2f`, `_log2l`,
  `_logb`, `_logbf`, `_logbl`, `_logf`, `_logl`, `_lrint`, `_lrintf`,
  `_lrintl`, `_lround`, `_lroundf`, `_lroundl`, `_matherr`, `_modf`, `_modff`,
  `_modfl`, `_nan`, `_nanf`, `_nanl`, `_nearbyint`, `_nearbyintf`,
  `_nearbyintl`, `_nextafter`, `_nextafterd`, `_nextafterf`, `_nextafterl`,
  `_nexttoward`, `_nexttowardf`, `_nexttowardl`, `_pow`, `_powf`, `_powl`,
  `_remainder`, `_remainderf`, `_remainderl`, `_remquo`, `_remquof`,
  `_remquol`, `_rint`, `_rintf`, `_rintl`, `_rinttol`, `_round`, `_roundf`,
  `_roundl`, `_roundtol`, `_rsqrt`, `_rsqrtf`, `_rsqrtl`, `_scalb`, `_scalbf`,
  `_scalbln`, `_scalblnf`, `_scalblnl`, `_scalbn`, `_scalbnf`, `_scalbnl`,
  `_signgam`, `_significand`, `_significandf`, `_sin`, `_sincos`, `_sincosf`,
  `_sincosl`, `_sinf`, `_sinh`, `_sinhf`, `_sinhl`, `_sinl`, `_sinpi`,
  `_sinpif`, `_sinpil`, `_sqrt`, `_sqrtf`, `_sqrtl`, `_tan`, `_tanf`, `_tanh`,
  `_tanhf`, `_tanhl`, `_tanl`, `_tanpi`, `_tanpif`, `_tanpil`, `_tgamma`,
  `_tgammaf`, `_tgammal`, `_trunc`, `_truncf`, `_truncl`, `_y0`, `_y0f`,
  `_y1`, `_y1f`, `_yn`, `_ynf`

x86_64 only:
  `__FE_DFL_DISABLE_SSE_DENORMS_ENV`, `__ItL_aT`, `__ItL_atanhi`,
  `__ItL_atanlo`, `__ItL_pS0`, `__ItL_pS1`, `__ItL_pS2`, `__ItL_pS3`,
  `__ItL_pS4`, `__ItL_pS5`, `__ItL_pS6`, `__ItL_pi_lo`, `__ItL_qS1`,
  `__ItL_qS2`, `__ItL_qS3`, `__ItL_qS4`, `__ItL_qS5`, `___kernel_cosl`,
  `___kernel_sinl`, `___kernel_tanl`, `_fegetexcept`, `_fesetexcept`

arm64 only:
  `__FE_DFL_DISABLE_DENORMS_ENV`

## Gap

Apple's `libsystem_m.tbd` (macOS 26.5) lists 846 symbols for
`x86_64-macos` and 444 for `arm64e-macos`. This dylib does not
export 511 of the x86_64 ones and 129 of
the arm64 ones, in these families:

- `$fenv_access_off` variants (238, x86_64 only):
  Apple's clang emits `_acos$fenv_access_off` and similar when
  `FENV_ACCESS` is on; msun has no such variants and GRAPHYX does not
  build them.
- `__simd_*` vector math (234 on x86_64,
  94 on arm64): Apple's SIMD vector ABI
  (2/4/8-wide doubles and floats, 16-wide half); not implemented.
- `__cos_*`/`__sin_*` vector forms (8 on x86_64,
  4 on arm64): same SIMD ABI.
- `matrix_identity_*` and `__invert_*` (18 on
  both targets): depend on Apple's `<simd/matrix.h>` vector types.
- `_Float16` helpers (13 on both targets, such as
  `__sqrtf16`, `__fmaf16`): require the `_Float16` ABI Apple's runtime uses.

Every other symbol in both tbd files is exported. The dylib has one undefined
import per target, `_memset` on x86_64 and `_bzero` on arm64, both supplied by
the declared sibling `libsystem_platform.dylib` (the only `LC_LOAD_DYLIB`).
