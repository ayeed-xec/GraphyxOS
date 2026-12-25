/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */
/*
 * Non-static forms of the __inline_* helpers that Manifests/Libc/include/math.h
 * spells as static inline. Apple's libsystem_m.tbd exports them as functions
 * (ADR-121). Kept out of darwin_extra.c because <math.h> defines them static.
 */

int __inline_isfinited(double x)
{
    return __builtin_isfinite(x);
}

int __inline_isfinitef(float x)
{
    return __builtin_isfinite(x);
}

int __inline_isfinitel(long double x)
{
    return __builtin_isfinite(x);
}

int __inline_isinfd(double x)
{
    return __builtin_isinf(x);
}

int __inline_isinff(float x)
{
    return __builtin_isinf(x);
}

int __inline_isinfl(long double x)
{
    return __builtin_isinf(x);
}

int __inline_isnand(double x)
{
    return __builtin_isnan(x);
}

int __inline_isnanf(float x)
{
    return __builtin_isnan(x);
}

int __inline_isnanl(long double x)
{
    return __builtin_isnan(x);
}

int __inline_isnormald(double x)
{
    return __builtin_isnormal(x);
}

int __inline_isnormalf(float x)
{
    return __builtin_isnormal(x);
}

int __inline_isnormall(long double x)
{
    return __builtin_isnormal(x);
}

int __inline_signbitd(double x)
{
    return __builtin_signbit(x);
}

int __inline_signbitf(float x)
{
    return __builtin_signbit(x);
}

int __inline_signbitl(long double x)
{
    return __builtin_signbit(x);
}
