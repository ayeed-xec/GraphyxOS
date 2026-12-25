/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */
/*
 * Clean-room IEEE-754 bit-layout unions for msun (Docs/spec/libsystem_m-fpmath.md).
 * x86_64: 80-bit extended long double. arm64: long double is binary64, as
 * on Apple's arm64 ABI.
 */

#ifndef __ARCH_FPMATH_H_
#define __ARCH_FPMATH_H_

#if defined(__x86_64__)

union IEEEl2bits {
    long double e;
    struct {
        unsigned int manl : 32;
        unsigned int manh : 32;
        unsigned int exp : 15;
        unsigned int sign : 1;
        unsigned int junkl : 16;
        unsigned int junkh : 32;
    } bits;
    struct {
        unsigned long man : 64;
        unsigned int expsign : 16;
        unsigned long junk : 48;
    } xbits;
};

#define LDBL_NBIT 0x80000000
#define mask_nbit_l(u) ((u).bits.manh &= ~LDBL_NBIT)
#define LDBL_MANH_SIZE 32
#define LDBL_MANL_SIZE 32

#elif defined(__arm64__)

union IEEEl2bits {
    long double e;
    struct {
        unsigned int manl : 32;
        unsigned int manh : 20;
        unsigned int exp : 11;
        unsigned int sign : 1;
    } bits;
};

#define LDBL_NBIT 0
#define LDBL_IMPLICIT_NBIT
#define mask_nbit_l(u) ((void)0)
#define LDBL_MANH_SIZE 20
#define LDBL_MANL_SIZE 32

#else
#error "_fpmath.h: unsupported architecture"
#endif

#define LDBL_TO_ARRAY32(u, a)                                                                      \
    do {                                                                                           \
        (a)[0] = (uint32_t)(u).bits.manl;                                                          \
        (a)[1] = (uint32_t)(u).bits.manh;                                                          \
    } while (0)

#endif /* __ARCH_FPMATH_H_ */
