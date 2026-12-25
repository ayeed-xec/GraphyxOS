/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */
/*
 * Small Darwin entry points that Apple's libsystem_m.tbd exports and FreeBSD
 * msun does not: the _FE_DFL_ENV handles, __Libm_version, the __inf/__nan/
 * __fpclassify helpers, the __inline_* function forms, __sincos_stret and the
 * x86 exception-mask getters (ADR-121). The SIMD vector, matrix, _Float16 and
 * $fenv_access_off exports are recorded as a Gap in Docs/spec/libsystem_m-exports.md.
 */

#include <fenv.h>
#include <stdint.h>

extern double sin(double);
extern double cos(double);
extern float sinf(float);
extern float cosf(float);
extern double sinpi(double);
extern double cospi(double);
extern float sinpif(float);
extern float cospif(float);
extern double nextafter(double, double);
extern long double rintl(long double);
extern long double roundl(long double);

const fenv_t *_FE_DFL_ENV = (const fenv_t *)-1;
#if defined(__x86_64__)
const fenv_t *_FE_DFL_DISABLE_SSE_DENORMS_ENV = (const fenv_t *)-1;
#else
const fenv_t *_FE_DFL_DISABLE_DENORMS_ENV = (const fenv_t *)-1;
#endif

/* Version stamp of the msun-derived sources: 1.0.0. */
const int __Libm_version[] = {1, 0, 0, 0};

/* Classifiers and constants Apple's math.h names with a leading __. */
/* 0 FP_NAN, 1 FP_INFINITE, 4 FP_NORMAL, 3 FP_SUBNORMAL, 2 FP_ZERO: the
 * values of Manifests/Libc/include/math.h. msun's own <math.h> names __nan
 * and __isnan differently, so those two take their Mach-O names directly. */
int __fpclassify(double x)
{
    return __builtin_fpclassify(0, 1, 4, 3, 2, x);
}

int darwin_isnan(double x) __asm__("___isnan");
int darwin_isnan(double x)
{
    return __builtin_isnan(x);
}

int isinf(double x)
{
    return __builtin_isinf(x);
}

double darwin_nan(const char *tagp) __asm__("___nan");
double darwin_nan(const char *tagp)
{
    (void)tagp;
    return __builtin_nan("");
}

double __inf(void)
{
    return __builtin_inf();
}

float __inff(void)
{
    return __builtin_inff();
}

long double __infl(void)
{
    return __builtin_infl();
}

int __fegetfltrounds(void)
{
    return fegetround();
}

double nextafterd(double x, double y)
{
    return nextafter(x, y);
}

long rinttol(long double x)
{
    return (long)rintl(x);
}

long roundtol(long double x)
{
    return (long)roundl(x);
}

int matherr(void *x)
{
    (void)x;
    return 0;
}

/* Darwin's paired sin/cos returns (the "stret" variants). */
struct __sincos_stret {
    double __sinval;
    double __cosval;
};

struct __sincosf_stret {
    float __sinval;
    float __cosval;
};

struct __sincos_stret __sincos_stret(double x)
{
    struct __sincos_stret r;

    r.__sinval = sin(x);
    r.__cosval = cos(x);
    return r;
}

struct __sincosf_stret __sincosf_stret(float x)
{
    struct __sincosf_stret r;

    r.__sinval = sinf(x);
    r.__cosval = cosf(x);
    return r;
}

struct __sincos_stret __sincospi_stret(double x)
{
    struct __sincos_stret r;

    r.__sinval = sinpi(x);
    r.__cosval = cospi(x);
    return r;
}

struct __sincosf_stret __sincospif_stret(float x)
{
    struct __sincosf_stret r;

    r.__sinval = sinpif(x);
    r.__cosval = cospif(x);
    return r;
}

#if defined(__x86_64__)
/* x87 control-word and MXCSR exception masks sit in bits 0..5. */
int fegetexcept(void)
{
    uint16_t cw;
    uint32_t mx;

    __asm__ volatile("fnstcw %0" : "=m"(cw));
    __asm__ volatile("stmxcsr %0" : "=m"(mx));
    return (int)(~(uint32_t)(cw | (mx >> 7)) & 0x3f);
}

int fesetexcept(int excepts)
{
    uint16_t cw;
    uint32_t mx;
    uint32_t mask = (uint32_t)excepts & 0x3f;

    __asm__ volatile("fnstcw %0" : "=m"(cw));
    __asm__ volatile("stmxcsr %0" : "=m"(mx));
    cw = (uint16_t)((cw & ~0x3f) | (~mask & 0x3f));
    mx = (mx & ~(0x3fu << 7)) | ((~mask & 0x3f) << 7);
    __asm__ volatile("fldcw %0" : : "m"(cw));
    __asm__ volatile("ldmxcsr %0" : : "m"(mx));
    return 0;
}
#endif
