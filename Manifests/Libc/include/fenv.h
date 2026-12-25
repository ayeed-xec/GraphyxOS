/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */
/*
 * Clean-room <fenv.h>: the C17 floating-point environment interface, with
 * the exception and rounding encodings of the two GRAPHYX targets.
 */

#ifndef _FENV_H_
#define _FENV_H_

#include <sys/cdefs.h>

__BEGIN_DECLS

typedef unsigned int fexcept_t;

#if defined(__arm64__)
typedef struct {
    unsigned int __fpcr;
    unsigned int __fpsr;
} fenv_t;

#define FE_INVALID 0x01
#define FE_DIVBYZERO 0x02
#define FE_OVERFLOW 0x04
#define FE_UNDERFLOW 0x08
#define FE_INEXACT 0x10
#define FE_TONEAREST 0x000000
#define FE_UPWARD 0x400000
#define FE_DOWNWARD 0x800000
#define FE_TOWARDZERO 0xc00000
#elif defined(__x86_64__)
typedef struct {
    unsigned int __control;
    unsigned int __status;
    unsigned int __mxcsr;
    char __reserved[116];
} fenv_t;

#define FE_INVALID 0x01
#define FE_DENORMAL 0x02
#define FE_DIVBYZERO 0x04
#define FE_OVERFLOW 0x08
#define FE_UNDERFLOW 0x10
#define FE_INEXACT 0x20
#define FE_TONEAREST 0x0000
#define FE_DOWNWARD 0x0400
#define FE_UPWARD 0x0800
#define FE_TOWARDZERO 0x0c00
#else
#error "fenv.h: unsupported architecture"
#endif

#define FE_ALL_EXCEPT (FE_INEXACT | FE_DIVBYZERO | FE_UNDERFLOW | FE_OVERFLOW | FE_INVALID)
#define FE_DFL_ENV ((const fenv_t *)-1)

int feclearexcept(int);
int fegetexceptflag(fexcept_t *, int);
int feraiseexcept(int);
int fesetexceptflag(const fexcept_t *, int);
int fetestexcept(int);
int fegetround(void);
int fesetround(int);
int fegetenv(fenv_t *);
int feholdexcept(fenv_t *);
int fesetenv(const fenv_t *);
int feupdateenv(const fenv_t *);

__END_DECLS

#endif /* _FENV_H_ */
