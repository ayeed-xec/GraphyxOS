/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */
/*
 * Clean-room <math.h>: the C17 mathematics interface (ISO/IEC 9899:2018
 * 7.12) and the XSI additions of POSIX, restated in the Libc component so Libc's own sources
 * compile before libsystem_m is built. No implementation lives here; the functions are exported by
 * libsystem_m.
 */

#ifndef _MATH_H_
#define _MATH_H_

#include <sys/cdefs.h>

__BEGIN_DECLS

#define HUGE_VAL (__builtin_huge_val())
#define HUGE_VALF (__builtin_huge_valf())
#define HUGE_VALL (__builtin_huge_vall())
#define INFINITY (__builtin_inff())
#define NAN (__builtin_nanf(""))

#define FP_NAN 0
#define FP_INFINITE 1
#define FP_ZERO 2
#define FP_SUBNORMAL 3
#define FP_NORMAL 4
/* BSD's gdtoa names the "no exponent range limit" class; fpclassify here
 * never returns it, the switch arms only need the name. */
#define FP_SUPERNORMAL 6

#define fpclassify(x)                                                                              \
    __builtin_fpclassify(FP_NAN, FP_INFINITE, FP_NORMAL, FP_SUBNORMAL, FP_ZERO, (x))
#define isfinite(x) __builtin_isfinite(x)
#define isinf(x) __builtin_isinf(x)
#define isnan(x) __builtin_isnan(x)
#define isnormal(x) __builtin_isnormal(x)
#define signbit(x) __builtin_signbit(x)

/* Darwin's classification helpers are real entry points of libsystem_m. */
extern int __fpclassifyd(double);
extern int __fpclassifyf(float);
extern int __fpclassifyl(long double);
extern int __isnormald(double);
extern int __isnormalf(float);
extern int __isnormall(long double);
extern int __isfinited(double);
extern int __isfinitef(float);
extern int __isfinitel(long double);
extern int __isinfd(double);
extern int __isinff(float);
extern int __isinfl(long double);
extern int __isnand(double);
extern int __isnanf(float);
extern int __isnanl(long double);
extern int __signbitd(double);
extern int __signbitf(float);
extern int __signbitl(long double);

/* Apple's inline classification spellings (<math.h> on macOS). */
static __inline int __inline_isfinited(double __x)
{
    return (__builtin_isfinite(__x));
}
static __inline int __inline_isfinitef(float __x)
{
    return (__builtin_isfinite(__x));
}
static __inline int __inline_isfinitel(long double __x)
{
    return (__builtin_isfinite(__x));
}
static __inline int __inline_isinfd(double __x)
{
    return (__builtin_isinf(__x));
}
static __inline int __inline_isinff(float __x)
{
    return (__builtin_isinf(__x));
}
static __inline int __inline_isinfl(long double __x)
{
    return (__builtin_isinf(__x));
}
static __inline int __inline_isnand(double __x)
{
    return (__builtin_isnan(__x));
}
static __inline int __inline_isnanf(float __x)
{
    return (__builtin_isnan(__x));
}
static __inline int __inline_isnanl(long double __x)
{
    return (__builtin_isnan(__x));
}
static __inline int __inline_isnormald(double __x)
{
    return (__builtin_isnormal(__x));
}
static __inline int __inline_isnormalf(float __x)
{
    return (__builtin_isnormal(__x));
}
static __inline int __inline_isnormall(long double __x)
{
    return (__builtin_isnormal(__x));
}
static __inline int __inline_signbitd(double __x)
{
    return (__builtin_signbit(__x));
}
static __inline int __inline_signbitf(float __x)
{
    return (__builtin_signbit(__x));
}
static __inline int __inline_signbitl(long double __x)
{
    return (__builtin_signbit(__x));
}

double acos(double);
float acosf(float);
double asin(double);
float asinf(float);
double atan(double);
float atanf(float);
double atan2(double, double);
float atan2f(float, float);
double cos(double);
float cosf(float);
double sin(double);
float sinf(float);
double tan(double);
float tanf(float);
double acosh(double);
float acoshf(float);
double asinh(double);
float asinhf(float);
double atanh(double);
float atanhf(float);
double cosh(double);
float coshf(float);
double sinh(double);
float sinhf(float);
double tanh(double);
float tanhf(float);

double exp(double);
float expf(float);
double exp2(double);
float exp2f(float);
double expm1(double);
float expm1f(float);
double frexp(double, int *);
float frexpf(float, int *);
int ilogb(double);
int ilogbf(float);
double ldexp(double, int);
float ldexpf(float, int);
double log(double);
float logf(float);
double log10(double);
float log10f(float);
double log1p(double);
float log1pf(float);
double log2(double);
float log2f(float);
double logb(double);
float logbf(float);
double modf(double, double *);
float modff(float, float *);
double scalbn(double, int);
float scalbnf(float, int);
double scalbln(double, long);
float scalblnf(float, long);

double cbrt(double);
float cbrtf(float);
double fabs(double);
float fabsf(float);
double hypot(double, double);
float hypotf(float, float);
double pow(double, double);
float powf(float, float);
double sqrt(double);
float sqrtf(float);

double erf(double);
float erff(float);
double erfc(double);
float erfcf(float);
double lgamma(double);
float lgammaf(float);
double tgamma(double);
float tgammaf(float);

double ceil(double);
float ceilf(float);
double floor(double);
float floorf(float);
double nearbyint(double);
float nearbyintf(float);
double rint(double);
float rintf(float);
long lrint(double);
long lrintf(float);
long long llrint(double);
long long llrintf(float);
double round(double);
float roundf(float);
long lround(double);
long lroundf(float);
long long llround(double);
long long llroundf(float);
double trunc(double);
float truncf(float);

double fmod(double, double);
float fmodf(float, float);
double remainder(double, double);
float remainderf(float, float);
double remquo(double, double, int *);
float remquof(float, float, int *);

double copysign(double, double);
float copysignf(float, float);
double nan(const char *);
float nanf(const char *);
double nextafter(double, double);
float nextafterf(float, float);
double nexttoward(double, long double);
float nexttowardf(float, long double);
double fdim(double, double);
float fdimf(float, float);
double fmax(double, double);
float fmaxf(float, float);
double fmin(double, double);
float fminf(float, float);
double fma(double, double, double);
float fmaf(float, float, float);

long double acosl(long double);
long double asinl(long double);
long double atanl(long double);
long double atan2l(long double, long double);
long double cosl(long double);
long double sinl(long double);
long double tanl(long double);
long double coshl(long double);
long double sinhl(long double);
long double tanhl(long double);
long double acoshl(long double);
long double asinhl(long double);
long double atanhl(long double);
long double expl(long double);
long double exp2l(long double);
long double expm1l(long double);
long double frexpl(long double, int *);
int ilogbl(long double);
long double ldexpl(long double, int);
long double logl(long double);
long double log10l(long double);
long double log1pl(long double);
long double log2l(long double);
long double logbl(long double);
long double erfl(long double);
long double erfcl(long double);
long double lgammal(long double);
long double tgammal(long double);
long double modfl(long double, long double *);
long double scalbnl(long double, int);
long double scalblnl(long double, long);
long double cbrtl(long double);
long double fabsl(long double);
long double hypotl(long double, long double);
long double powl(long double, long double);
long double sqrtl(long double);
long double ceill(long double);
long double floorl(long double);
long double nearbyintl(long double);
long double rintl(long double);
long lrintl(long double);
long long llrintl(long double);
long double roundl(long double);
long lroundl(long double);
long long llroundl(long double);
long double truncl(long double);
long double fmodl(long double, long double);
long double remainderl(long double, long double);
long double remquol(long double, long double, int *);
long double copysignl(long double, long double);
long double nanl(const char *);
long double nextafterl(long double, long double);
long double nexttowardl(long double, long double);
long double fdiml(long double, long double);
long double fmaxl(long double, long double);
long double fminl(long double, long double);
long double fmal(long double, long double, long double);

/* C23 / FreeBSD msun extras and Apple's double-width entry points. */
double sinpi(double);
float sinpif(float);
long double sinpil(long double);
double cospi(double);
float cospif(float);
long double cospil(long double);
double tanpi(double);
float tanpif(float);
long double tanpil(long double);
void sincos(double, double *, double *);
void sincosf(float, float *, float *);
void sincosl(long double, long double *, long double *);
void sincospi(double, double *, double *);
void sincospif(float, float *, float *);
void sincospil(long double, long double *, long double *);
double __sinpi(double);
float __sinpif(float);
double __cospi(double);
float __cospif(float);
double __tanpi(double);
float __tanpif(float);
void __sincos(double, double *, double *);
void __sincosf(float, float *, float *);
void __sincospi(double, double *, double *);
void __sincospif(float, float *, float *);
double __exp10(double);
float __exp10f(float);
int __math_errhandling(void);
long double exp10l(long double);

/* The XSI constants and functions of POSIX.1. A program that asks for strict
 * ANSI C or an older POSIX does not see these names. */
#if __DARWIN_C_LEVEL >= 199506L
#define M_E 2.71828182845904523536
#define M_LOG2E 1.44269504088896340736
#define M_LOG10E 0.434294481903251827651
#define M_LN2 0.693147180559945309417
#define M_LN10 2.30258509299404568402
#define M_PI 3.14159265358979323846
#define M_PI_2 1.57079632679489661923
#define M_PI_4 0.785398163397448309616
#define M_1_PI 0.318309886183790671538
#define M_2_PI 0.636619772367581343076
#define M_2_SQRTPI 1.12837916709551257390
#define M_SQRT2 1.41421356237309504880
#define M_SQRT1_2 0.707106781186547524401

double j0(double);
double j1(double);
double jn(int, double);
double y0(double);
double y1(double);
double yn(int, double);
double scalb(double, double);
#endif

/* Error handling modes (C99 7.12.1); Darwin reports both modes. */
#define MATH_ERRNO 1
#define MATH_ERREXCEPT 2
extern int __math_errhandling(void);
#define math_errhandling (__math_errhandling())

#define FP_ILOGBNAN 0x80000000
#define FP_ILOGB0 FP_ILOGBNAN
#define MAXFLOAT ((float)3.40282346638528860e+38)

/* The constants of POSIX.1-2024 <math.h>, as doubles. */
#if !defined(_POSIX_C_SOURCE) || defined(_DARWIN_C_SOURCE) || defined(_XOPEN_SOURCE)
#define M_E 2.71828182845904523536
#define M_LOG2E 1.44269504088896340736
#define M_LOG10E 0.43429448190325182765
#define M_LN2 0.69314718055994530942
#define M_LN10 2.30258509299404568402
#define M_PI 3.14159265358979323846
#define M_PI_2 1.57079632679489661923
#define M_PI_4 0.78539816339744830962
#define M_1_PI 0.31830988618379067154
#define M_2_PI 0.63661977236758134308
#define M_2_SQRTPI 1.12837916709551257390
#define M_SQRT2 1.41421356237309504880
#define M_SQRT1_2 0.70710678118654752440
#endif

extern int signgam;

#define isgreater(x, y) __builtin_isgreater((x), (y))
#define isgreaterequal(x, y) __builtin_isgreaterequal((x), (y))
#define isless(x, y) __builtin_isless((x), (y))
#define islessequal(x, y) __builtin_islessequal((x), (y))
#define islessgreater(x, y) __builtin_islessgreater((x), (y))
#define isunordered(x, y) __builtin_isunordered((x), (y))

__END_DECLS

#endif /* _MATH_H_ */
