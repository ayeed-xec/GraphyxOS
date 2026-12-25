/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */
/*
 * Apple-only libsystem_m entry points, clean-room from the exports spec
 * (Docs/spec/libsystem_m-exports.md, ADR-121). Accuracy notes:
 *   __sincos/__sincosf       msun sincos/sincosf kernels (< 1 ulp)
 *   __sincospi/__sincospif   sinpi and cospi evaluated separately (< 1 ulp
 *                            each; two reductions rather than one)
 *   __sinpi/__cospi/__tanpi  msun sinpi/cospi/tanpi kernels (< 1 ulp)
 *   __exp10/__exp10f         msun pow(10, x) / powf(10, x); inherits msun
 *                            pow's < 1 ulp bound
 *   classification helpers   exact IEEE-754 bit tests, no rounding
 */

/* Darwin's <math.h> (staged from Manifests/Libc/include), not FreeBSD's
 * msun/src/math.h, which comes earlier on the include path for msun. */
#include "../../Manifests/Libc/include/math.h"
#include <stdint.h>

#include "fpmath.h"

int __math_errhandling(void)
{
    return (MATH_ERRNO | MATH_ERREXCEPT);
}

void __sincos(double x, double *sinp, double *cosp)
{
    sincos(x, sinp, cosp);
}

void __sincosf(float x, float *sinp, float *cosp)
{
    sincosf(x, sinp, cosp);
}

void __sincospi(double x, double *sinp, double *cosp)
{
    *sinp = sinpi(x);
    *cosp = cospi(x);
}

void __sincospif(float x, float *sinp, float *cosp)
{
    *sinp = sinpif(x);
    *cosp = cospif(x);
}

double __sinpi(double x)
{
    return (sinpi(x));
}

float __sinpif(float x)
{
    return (sinpif(x));
}

double __cospi(double x)
{
    return (cospi(x));
}

float __cospif(float x)
{
    return (cospif(x));
}

double __tanpi(double x)
{
    return (tanpi(x));
}

float __tanpif(float x)
{
    return (tanpif(x));
}

double __exp10(double x)
{
    return (pow(10.0, x));
}

float __exp10f(float x)
{
    return (powf(10.0f, x));
}

int __fpclassifyd(double d)
{
    union IEEEd2bits u;

    u.d = d;
    if (u.bits.exp == 0)
        return (u.bits.manh == 0 && u.bits.manl == 0 ? FP_ZERO : FP_SUBNORMAL);
    if (u.bits.exp == 2047)
        return (u.bits.manh == 0 && u.bits.manl == 0 ? FP_INFINITE : FP_NAN);
    return (FP_NORMAL);
}

int __fpclassifyf(float f)
{
    union IEEEf2bits u;

    u.f = f;
    if (u.bits.exp == 0)
        return (u.bits.man == 0 ? FP_ZERO : FP_SUBNORMAL);
    if (u.bits.exp == 255)
        return (u.bits.man == 0 ? FP_INFINITE : FP_NAN);
    return (FP_NORMAL);
}

int __fpclassifyl(long double e)
{
#if defined(__x86_64__)
    union IEEEl2bits u;

    u.e = e;
    mask_nbit_l(u);
    if (u.bits.exp == 0)
        return ((u.bits.manh | u.bits.manl) == 0 ? FP_ZERO : FP_SUBNORMAL);
    if (u.bits.exp == 32767)
        return ((u.bits.manh | u.bits.manl) == 0 ? FP_INFINITE : FP_NAN);
    return (FP_NORMAL);
#else
    return (__fpclassifyd((double)e));
#endif
}

int __isnormald(double d)
{
    return (__fpclassifyd(d) == FP_NORMAL);
}

int __isfinited(double d)
{
    int c = __fpclassifyd(d);
    return (c != FP_NAN && c != FP_INFINITE);
}

int __isinf(double d)
{
    return (__fpclassifyd(d) == FP_INFINITE);
}

int __isinfd(double d)
{
    return (__fpclassifyd(d) == FP_INFINITE);
}

int __isinff(float f)
{
    return (__fpclassifyf(f) == FP_INFINITE);
}

int __isinfl(long double e)
{
    return (__fpclassifyl(e) == FP_INFINITE);
}

int __isnand(double d)
{
    return (__fpclassifyd(d) == FP_NAN);
}

int __signbitd(double d)
{
    union IEEEd2bits u;

    u.d = d;
    return (u.bits.sign);
}

/*
 * 80-bit powl without FreeBSD's ld80/e_powl.c: that file keeps its scratch
 * state in _Thread_local variables, which on Darwin needs dyld's
 * __tlv_bootstrap (not built yet, ADR-121). Built from the accurately
 * rounded expl() and logl() of msun with the C99 7.12.7 special cases;
 * accuracy note in the exports spec (a few ulp away from 1.0).
 */
#if LDBL_MANT_DIG != 53
long double powl(long double x, long double y)
{
    long double r;
    int yint, yodd;

    if (y == 0.0L)
        return (1.0L);
    if (x == 1.0L)
        return (1.0L);
    if (y == 1.0L)
        return (x);
    if (y == 2.0L)
        return (x * x);
    if (isnan(x) || isnan(y))
        return (x + y);
    if (x == -1.0L && isinf(y))
        return (1.0L);
    yint = (floorl(y) == y);
    yodd = yint && (fmodl(fabsl(y), 2.0L) == 1.0L);
    if (x == 0.0L) {
        if (y < 0.0L)
            return (yodd ? copysignl(HUGE_VALL, x) : HUGE_VALL);
        return (yodd ? x : 0.0L);
    }
    if (isinf(x)) {
        if (x > 0.0L)
            return (y > 0.0L ? HUGE_VALL : 0.0L);
        if (!yint)
            return (nanl(""));
        return (yodd ? (y > 0.0L ? -HUGE_VALL : -0.0L) : (y > 0.0L ? HUGE_VALL : 0.0L));
    }
    if (isinf(y)) {
        if (x > 1.0L)
            return (y > 0.0L ? HUGE_VALL : 0.0L);
        if (x > 0.0L && x < 1.0L)
            return (y > 0.0L ? 0.0L : HUGE_VALL);
        return (1.0L);
    }
    if (x < 0.0L) {
        if (!yint)
            return (nanl(""));
        r = expl(y * logl(-x));
        return (yodd ? -r : r);
    }
    if (y == -1.0L)
        return (1.0L / x);
    return (expl(y * logl(x)));
}
#endif
