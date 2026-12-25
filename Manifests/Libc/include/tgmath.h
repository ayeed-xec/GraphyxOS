/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */
/*
 * Clean-room <tgmath.h>: the C99 type-generic mathematics macros (ISO/IEC
 * 9899:1999 7.22). The choice is made with C11 _Generic on the argument
 * type; a single complex argument selects the complex function where C99
 * 7.22 defines one (fabs, pow and the trigonometric, hyperbolic, exponential
 * and logarithmic family), everything else selects the real function.
 */

#ifndef _TGMATH_H_
#define _TGMATH_H_

#include <complex.h>
#include <math.h>

/* Suffix paste: the base name `a` with the suffix token `s` (f or l), in two
 * steps so the arguments are expanded before pasting. */
#define __TG_PASTE(a, s) a##s
#define __TG_PASTE2(a, s) __TG_PASTE(a, s)
#define __TG_RF(g) __TG_PASTE2(g, f)
#define __TG_RL(g) __TG_PASTE2(g, l)
#define __TG_CF(g) __TG_PASTE2(g, f)
#define __TG_CL(g) __TG_PASTE2(g, l)

/* Real families: one argument. Complex counterparts exist for the
 * trigonometric, hyperbolic, exponential, logarithmic and power families;
 * `cf` is the complex base name (csin for sin) and `f` the real one. */
#define __TG_REAL1(f, cf, x)                                                                       \
    _Generic((x), float: __TG_RF(f), long double: __TG_RL(f), default: f)(x)

#define __TG_CPLX1(cf, f, x)                                                                       \
    _Generic((x),                                                                                  \
        float complex: __TG_CF(cf),                                                                \
        long double complex: __TG_CL(cf),                                                          \
        float: __TG_RF(f),                                                                         \
        long double: __TG_RL(f),                                                                   \
        double complex: cf,                                                                        \
        default: f)(x)

#define __TG_REAL2(f, x, y)                                                                        \
    _Generic(((x) + (y)), float: __TG_RF(f), long double: __TG_RL(f), default: f)((x), (y))

#define __TG_CPLX2(cf, f, x, y)                                                                    \
    _Generic(((x) + (y)),                                                                          \
        float complex: __TG_CF(cf),                                                                \
        long double complex: __TG_CL(cf),                                                          \
        float: __TG_RF(f),                                                                         \
        long double: __TG_RL(f),                                                                   \
        double complex: cf,                                                                        \
        default: f)((x), (y))

#define __TG_REAL3(f, x, y, z)                                                                     \
    _Generic(((x) + (y) + (z)), float: __TG_RF(f), long double: __TG_RL(f), default: f)((x), (y),  \
                                                                                        (z))

#undef acos
#define acos(x) __TG_CPLX1(cacos, acos, x)
#undef asin
#define asin(x) __TG_CPLX1(casin, asin, x)
#undef atan
#define atan(x) __TG_CPLX1(catan, atan, x)
#undef acosh
#define acosh(x) __TG_CPLX1(cacosh, acosh, x)
#undef asinh
#define asinh(x) __TG_CPLX1(casinh, asinh, x)
#undef atanh
#define atanh(x) __TG_CPLX1(catanh, atanh, x)
#undef cos
#define cos(x) __TG_CPLX1(ccos, cos, x)
#undef sin
#define sin(x) __TG_CPLX1(csin, sin, x)
#undef tan
#define tan(x) __TG_CPLX1(ctan, tan, x)
#undef cosh
#define cosh(x) __TG_CPLX1(ccosh, cosh, x)
#undef sinh
#define sinh(x) __TG_CPLX1(csinh, sinh, x)
#undef tanh
#define tanh(x) __TG_CPLX1(ctanh, tanh, x)
#undef exp
#define exp(x) __TG_CPLX1(cexp, exp, x)
#undef log
#define log(x) __TG_CPLX1(clog, log, x)
#undef sqrt
#define sqrt(x) __TG_CPLX1(csqrt, sqrt, x)

#undef fabs
#define fabs(x)                                                                                    \
    _Generic((x),                                                                                  \
        float complex: cabsf,                                                                      \
        long double complex: cabsl,                                                                \
        double complex: cabs,                                                                      \
        float: fabsf,                                                                              \
        long double: fabsl,                                                                        \
        default: fabs)(x)

#undef pow
#define pow(x, y) __TG_CPLX2(cpow, pow, x, y)

/* Real-only families. */
#undef atan2
#define atan2(x, y) __TG_REAL2(atan2, x, y)
#undef cbrt
#define cbrt(x) __TG_REAL1(cbrt, 0, x)
#undef ceil
#define ceil(x) __TG_REAL1(ceil, 0, x)
#undef copysign
#define copysign(x, y) __TG_REAL2(copysign, x, y)
#undef erf
#define erf(x) __TG_REAL1(erf, 0, x)
#undef erfc
#define erfc(x) __TG_REAL1(erfc, 0, x)
#undef exp2
#define exp2(x) __TG_REAL1(exp2, 0, x)
#undef expm1
#define expm1(x) __TG_REAL1(expm1, 0, x)
#undef fdim
#define fdim(x, y) __TG_REAL2(fdim, x, y)
#undef floor
#define floor(x) __TG_REAL1(floor, 0, x)
#undef fma
#define fma(x, y, z) __TG_REAL3(fma, x, y, z)
#undef fmax
#define fmax(x, y) __TG_REAL2(fmax, x, y)
#undef fmin
#define fmin(x, y) __TG_REAL2(fmin, x, y)
#undef fmod
#define fmod(x, y) __TG_REAL2(fmod, x, y)
#undef frexp
#define frexp(x, e) _Generic((x), float: frexpf, long double: frexpl, default: frexp)((x), (e))
#undef hypot
#define hypot(x, y) __TG_REAL2(hypot, x, y)
#undef ilogb
#define ilogb(x) _Generic((x), float: ilogbf, long double: ilogbl, default: ilogb)(x)
#undef ldexp
#define ldexp(x, e) _Generic((x), float: ldexpf, long double: ldexpl, default: ldexp)((x), (e))
#undef lgamma
#define lgamma(x) __TG_REAL1(lgamma, 0, x)
#undef llrint
#define llrint(x) __TG_REAL1(llrint, 0, x)
#undef llround
#define llround(x) __TG_REAL1(llround, 0, x)
#undef log10
#define log10(x) __TG_REAL1(log10, 0, x)
#undef log1p
#define log1p(x) __TG_REAL1(log1p, 0, x)
#undef log2
#define log2(x) __TG_REAL1(log2, 0, x)
#undef logb
#define logb(x) __TG_REAL1(logb, 0, x)
#undef lrint
#define lrint(x) __TG_REAL1(lrint, 0, x)
#undef lround
#define lround(x) __TG_REAL1(lround, 0, x)
#undef modf
#define modf(x, p) _Generic((x), float: modff, long double: modfl, default: modf)((x), (p))
#undef nan
#define nan(x) _Generic((x), float: nanf, default: nan)(x)
#undef nearbyint
#define nearbyint(x) __TG_REAL1(nearbyint, 0, x)
#undef nextafter
#define nextafter(x, y) __TG_REAL2(nextafter, x, y)
#undef nexttoward
#define nexttoward(x, y) _Generic((x), float: nexttowardf, default: nexttoward)((x), (y))
#undef remainder
#define remainder(x, y) __TG_REAL2(remainder, x, y)
#undef remquo
#define remquo(x, y, q)                                                                            \
    _Generic(((x) + (y)), float: remquof, long double: remquol, default: remquo)((x), (y), (q))
#undef rint
#define rint(x) __TG_REAL1(rint, 0, x)
#undef round
#define round(x) __TG_REAL1(round, 0, x)
#undef scalbln
#define scalbln(x, n)                                                                              \
    _Generic((x), float: scalblnf, long double: scalblnl, default: scalbln)((x), (n))
#undef scalbn
#define scalbn(x, n) _Generic((x), float: scalbnf, long double: scalbnl, default: scalbn)((x), (n))
#undef tgamma
#define tgamma(x) __TG_REAL1(tgamma, 0, x)
#undef trunc
#define trunc(x) __TG_REAL1(trunc, 0, x)

#endif /* _TGMATH_H_ */
