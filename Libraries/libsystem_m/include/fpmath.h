/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */
/*
 * Clean-room <fpmath.h> for msun (Docs/spec/libsystem_m-fpmath.md): the
 * IEEE-754 binary32/binary64 bit-field unions and the per-architecture
 * long double union.
 */

#ifndef _FPMATH_H_
#define _FPMATH_H_

#include "_fpmath.h"
#include <sys/endian.h>

#ifndef _BYTE_ORDER
#define _BYTE_ORDER __DARWIN_BYTE_ORDER
#endif
#ifndef _LITTLE_ENDIAN
#define _LITTLE_ENDIAN __DARWIN_LITTLE_ENDIAN
#endif

union IEEEf2bits {
    float f;
    struct {
#if _BYTE_ORDER == _LITTLE_ENDIAN
        unsigned int man : 23;
        unsigned int exp : 8;
        unsigned int sign : 1;
#else
        unsigned int sign : 1;
        unsigned int exp : 8;
        unsigned int man : 23;
#endif
    } bits;
};

#define DBL_MANH_SIZE 20
#define DBL_MANL_SIZE 32

union IEEEd2bits {
    double d;
    struct {
#if _BYTE_ORDER == _LITTLE_ENDIAN
        unsigned int manl : 32;
        unsigned int manh : 20;
        unsigned int exp : 11;
        unsigned int sign : 1;
#else
        unsigned int sign : 1;
        unsigned int exp : 11;
        unsigned int manh : 20;
        unsigned int manl : 32;
#endif
    } bits;
};

#endif /* _FPMATH_H_ */
