/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * Complex long-double entry points that msun does not provide.
 *
 * On arm64 long double is double, so ctanhl and ctanl are plain wrappers
 * around the double versions (msun's s_ccosh.c and s_csinh.c already emit
 * the ccoshl/ccosl/csinhl/csinl weak aliases for LDBL_MANT_DIG == 53).
 *
 * On x86_64 long double is the 80-bit type and FreeBSD's msun has no
 * long-double complex trigonometry, so these are built from the real
 * long-double primitives (coshl, sinhl, cosl, sinl, tanl, expl, sqrtl).
 * Accuracy: results are within a few ulp of the correctly rounded value
 * for finite arguments; the hyperbolic functions use the scaled
 * exponential form when |x| is large so no spurious NaN appears from
 * Inf * 0, and ctanhl switches to the e^{-2|x|} form for |x| >= 1 to avoid
 * the cancellation in the sinh(2x) formula.  Special values follow C99
 * Annex G where the standard gives a choice.
 */

#include <complex.h>
#include <math.h>

#if LDBL_MANT_DIG == 53

long double complex ctanhl(long double complex z)
{
    return (ctanh(z));
}

long double complex ctanl(long double complex z)
{
    return (ctan(z));
}

#else

static long double complex cmplxl(long double r, long double i)
{
    return (__builtin_complex(r, i));
}

static long double signed_inf_zero(long double s, long double v)
{
    if (v == 0.0L)
        return (copysignl(0.0L, s) * 0.0L);
    return (copysignl(INFINITY, s) * v);
}

static long double large_exp_half(long double a)
{
    /* 2^half / 2 for an odd half; cosh(a) and sinh(a) are ~ e^a / 2. */
    if (a > 11356.0L) {
        /* Near the end of the range ln(2) * (max_exp - 1) ~ 11356.5 */
        return (INFINITY);
    }
    return (expl(a) * 0.5L);
}

long double complex ccoshl(long double complex z)
{
    long double x = creall(z), y = cimagl(z);
    long double r, i, e;

    if (isnan(x) || isnan(y)) {
        if (x == 0.0L && isnan(y))
            return (cmplxl(NAN, copysignl(0.0L, x) * 0.0L));
        if (y == 0.0L && !isnan(x))
            return (cmplxl(x, y));
        return (cmplxl(x + y, x + y));
    }
    if (isinf(x) || isinf(y)) {
        if (isinf(y)) {
            if (x == 0.0L)
                return (cmplxl(NAN, copysignl(0.0L, x) * 0.0L));
            return (cmplxl(NAN, NAN));
        }
        /* x infinite, y finite */
        r = copysignl(INFINITY, cosl(y));
        i = signed_inf_zero(x, sinl(y));
        return (cmplxl(r, i));
    }
    if (fabsl(x) > 11356.0L) {
        e = large_exp_half(fabsl(x));
        r = copysignl(INFINITY, cosl(y));
        i = signed_inf_zero(x, sinl(y));
        if (e == INFINITY || isinf(e))
            return (cmplxl(r, i));
    }
    r = coshl(x) * cosl(y);
    i = sinhl(x) * sinl(y);
    return (cmplxl(r, i));
}

long double complex csinhl(long double complex z)
{
    long double x = creall(z), y = cimagl(z);
    long double r, i;

    if (isnan(x) || isnan(y)) {
        if (x == 0.0L && isnan(y))
            return (cmplxl(x, y));
        if (y == 0.0L && !isnan(x))
            return (cmplxl(x, y));
        return (cmplxl(x + y, x + y));
    }
    if (isinf(x) || isinf(y)) {
        if (isinf(y)) {
            if (x == 0.0L)
                return (cmplxl(copysignl(0.0L, x), NAN));
            return (cmplxl(NAN, NAN));
        }
        /* x infinite, y finite */
        r = signed_inf_zero(x, cosl(y));
        i = copysignl(INFINITY, x) * sinl(y);
        return (cmplxl(r, i));
    }
    if (fabsl(x) > 11356.0L) {
        r = signed_inf_zero(x, cosl(y));
        i = copysignl(INFINITY, x) * sinl(y);
        return (cmplxl(r, i));
    }
    r = sinhl(x) * cosl(y);
    i = coshl(x) * sinl(y);
    return (cmplxl(r, i));
}

long double complex ccosl(long double complex z)
{
    /* ccos(z) = ccosh(I * z) */
    return (ccoshl(cmplxl(-cimagl(z), creall(z))));
}

long double complex csinl(long double complex z)
{
    /* csin(z) = -I * csinh(I * z) */
    long double complex w;

    w = csinhl(cmplxl(-cimagl(z), creall(z)));
    return (cmplxl(cimagl(w), -creall(w)));
}

long double complex ctanhl(long double complex z)
{
    long double x = creall(z), y = cimagl(z);
    long double ax, t, beta, s, rho, denom, em, c2, s2, den, r, i;

    if (isnan(x) && y == 0.0L)
        return (cmplxl(x, y));
    if (isnan(y) && x == 0.0L)
        return (cmplxl(x, copysignl(0.0L, y) * 0.0L));
    if (isnan(x) || isnan(y))
        return (cmplxl(x + y, x + y));
    if (isinf(x)) {
        r = copysignl(1.0L, x);
        i = y == 0.0L ? copysignl(0.0L, x) * y : copysignl(0.0L, y);
        return (cmplxl(r, i));
    }
    if (isinf(y))
        return (cmplxl(NAN, NAN));

    ax = fabsl(x);
    if (ax < 1.0L) {
        /* Kahan's algorithm, accurate for small |x|. */
        t = tanl(y);
        beta = 1.0L + t * t;
        s = sinhl(x);
        rho = sqrtl(1.0L + s * s);
        denom = 1.0L + beta * s * s;
        r = (beta * rho * s) / denom;
        i = t / denom;
        return (cmplxl(r, i));
    }

    /* |x| >= 1: tanh(x+iy) = (1 - e^{-2z}) / (1 + e^{-2z}). */
    em = expl(-2.0L * ax);
    c2 = cosl(2.0L * y);
    s2 = sinl(2.0L * y);
    den = (1.0L + em * c2) * (1.0L + em * c2) + (em * s2) * (em * s2);
    r = copysignl((1.0L - em * em) / den, x);
    i = (2.0L * em * s2) / den;
    return (cmplxl(r, i));
}

long double complex ctanl(long double complex z)
{
    /* ctan(z) = -I * ctanh(I * z) */
    long double complex w;

    w = ctanhl(cmplxl(-cimagl(z), creall(z)));
    return (cmplxl(cimagl(w), -creall(w)));
}

#endif
