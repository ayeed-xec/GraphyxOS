/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */
/*
 * Clean-room C17 <fenv.h> implementation for Darwin's fenv_t layout
 * (Manifests/Libc/include/fenv.h, ADR-121). FreeBSD msun's own fenv.c is not
 * built because FreeBSD's fenv_t and FE_* encodings differ from Darwin's:
 * on x86_64 Darwin's fenv_t stores the x87 control word, x87 status word and
 * MXCSR in its first three words; on arm64 it stores FPCR and FPSR.
 */

#include <fenv.h>
#include <stdint.h>

#if defined(__x86_64__)

static inline uint16_t __x87_getcw(void)
{
    uint16_t cw;
    __asm__ volatile("fnstcw %0" : "=m"(cw));
    return cw;
}

static inline void __x87_setcw(uint16_t cw)
{
    __asm__ volatile("fldcw %0" : : "m"(cw));
}

static inline uint16_t __x87_getsw(void)
{
    uint16_t sw;
    __asm__ volatile("fnstsw %0" : "=am"(sw));
    return sw;
}

static inline uint32_t __sse_getmxcsr(void)
{
    uint32_t mxcsr;
    __asm__ volatile("stmxcsr %0" : "=m"(mxcsr));
    return mxcsr;
}

static inline void __sse_setmxcsr(uint32_t mxcsr)
{
    __asm__ volatile("ldmxcsr %0" : : "m"(mxcsr));
}

/*
 * The 28-byte x87 environment image accepted by fldenv in 64-bit mode:
 * the control word sits at offset 0 and the status word at offset 4 (each
 * 32-bit slot holds the 16-bit register in its low half, 0xffff in the
 * high half); the remaining slots are the tag word and the IP/DP fields.
 */
struct __x87_env {
    uint16_t cw;
    uint16_t cw_hi;
    uint16_t sw;
    uint16_t sw_hi;
    uint16_t tw;
    uint16_t tw_hi;
    uint32_t fip;
    uint32_t fdp;
    uint16_t fcs;
    uint16_t fcs_hi;
    uint16_t fds;
    uint16_t fds_hi;
};

static void __x87_load(uint16_t cw, uint16_t sw)
{
    struct __x87_env env;
    env.cw = cw;
    env.cw_hi = 0xffff;
    env.sw = sw;
    env.sw_hi = 0xffff;
    env.tw = 0xffff;
    env.tw_hi = 0xffff;
    env.fip = 0;
    env.fdp = 0;
    env.fcs = 0;
    env.fcs_hi = 0;
    env.fds = 0;
    env.fds_hi = 0;
    __asm__ volatile("fldenv %0" : : "m"(env));
}

/* x87 control word rounding bits (FE_DOWNWARD/UPWARD/TOWARDZERO map here). */
#define CW_RC_MASK 0x0c00
/* MXCSR rounding bits sit at bits 13..14: the x87 encoding shifted left 3. */
#define MXCSR_RC_MASK 0x6000
#define MXCSR_RC_SHIFT 3

#define FE_DFL_CW 0x037f
#define FE_DFL_MXCSR 0x1f80
#define MXCSR_FLAGS 0x3f
#define MXCSR_EXC_MASK 0x1f80

int feclearexcept(int excepts)
{
    int mask = excepts & FE_ALL_EXCEPT;
    uint16_t sw = __x87_getsw();

    if (mask == 0)
        return (0);
    sw &= (uint16_t) ~(mask & 0x3f);
    __x87_load(__x87_getcw(), sw);
    __sse_setmxcsr(__sse_getmxcsr() & ~(uint32_t)(mask & 0x3f));
    return (0);
}

int fegetexceptflag(fexcept_t *flagp, int excepts)
{
    uint16_t sw = __x87_getsw();
    uint32_t mx = __sse_getmxcsr();

    if (flagp == 0)
        return (-1);
    /* x87 status bits sit at FE_* positions; bit 1 is denormal, not raised
     * by SSE alone, so take the OR of both status sources. */
    *flagp = (fexcept_t)(((sw | mx) & 0x3f) & (uint32_t)excepts);
    return (0);
}

int feraiseexcept(int excepts)
{
    int mask = excepts & FE_ALL_EXCEPT;

    if (mask == 0)
        return (0);
    /* Set the flags directly: the x87 and SSE status words use the same bit
     * positions as FE_* on this architecture. */
    __x87_load(__x87_getcw(), __x87_getsw() | (uint16_t)(mask & 0x3f));
    __sse_setmxcsr(__sse_getmxcsr() | (uint32_t)(mask & 0x3f));
    return (0);
}

int fesetexceptflag(const fexcept_t *flagp, int excepts)
{
    int mask = excepts & FE_ALL_EXCEPT;
    uint16_t sw;
    uint32_t mx;

    if (flagp == 0)
        return (-1);
    sw = __x87_getsw() & (uint16_t) ~(mask & 0x3f);
    mx = __sse_getmxcsr() & ~(uint32_t)(mask & 0x3f);
    sw |= (uint16_t)(*flagp & (fexcept_t)(mask & 0x3f));
    mx |= (uint32_t)(*flagp & (fexcept_t)(mask & 0x3f));
    __x87_load(__x87_getcw(), sw);
    __sse_setmxcsr(mx);
    return (0);
}

int fetestexcept(int excepts)
{
    int mask = excepts & FE_ALL_EXCEPT;
    return ((int)(((__x87_getsw() | __sse_getmxcsr()) & 0x3f) & (uint32_t)mask));
}

int fegetround(void)
{
    return ((int)(__x87_getcw() & CW_RC_MASK));
}

int fesetround(int round)
{
    uint16_t cw;
    uint32_t mx;

    if (round != FE_TONEAREST && round != FE_DOWNWARD && round != FE_UPWARD &&
        round != FE_TOWARDZERO)
        return (-1);
    cw = (uint16_t)((__x87_getcw() & ~CW_RC_MASK) | (uint32_t)round);
    mx = (__sse_getmxcsr() & ~(uint32_t)MXCSR_RC_MASK) |
         (((uint32_t)round << MXCSR_RC_SHIFT) & MXCSR_RC_MASK);
    __x87_setcw(cw);
    __sse_setmxcsr(mx);
    return (0);
}

int fegetenv(fenv_t *envp)
{
    if (envp == 0)
        return (-1);
    envp->__control = __x87_getcw();
    envp->__status = __x87_getsw();
    envp->__mxcsr = __sse_getmxcsr();
    for (int i = 0; i < (int)sizeof(envp->__reserved); i++)
        envp->__reserved[i] = 0;
    return (0);
}

int feholdexcept(fenv_t *envp)
{
    uint16_t cw;
    uint32_t mx;

    if (fegetenv(envp) != 0)
        return (-1);
    cw = (uint16_t)((envp->__control | 0x3f) & 0xffff);
    mx = ((uint32_t)envp->__mxcsr & ~(uint32_t)MXCSR_FLAGS) | MXCSR_EXC_MASK;
    __x87_load(cw, 0);
    __sse_setmxcsr(mx);
    return (0);
}

int fesetenv(const fenv_t *envp)
{
    uint16_t cw;
    uint16_t sw;
    uint32_t mx;

    if (envp == FE_DFL_ENV) {
        __x87_load(FE_DFL_CW, 0);
        __sse_setmxcsr(FE_DFL_MXCSR);
        return (0);
    }
    if (envp == 0)
        return (-1);
    cw = (uint16_t)(envp->__control & 0xffff);
    sw = (uint16_t)(envp->__status & 0xffff);
    mx = (uint32_t)envp->__mxcsr;
    __x87_load(cw, sw);
    __sse_setmxcsr(mx);
    return (0);
}

int feupdateenv(const fenv_t *envp)
{
    uint16_t flags;
    fenv_t current;

    if (fegetenv(&current) != 0)
        return (-1);
    flags = (uint16_t)((current.__status | current.__mxcsr) & 0x3f);
    if (fesetenv(envp) != 0)
        return (-1);
    __x87_load(__x87_getcw(), (uint16_t)(__x87_getsw() | flags));
    __sse_setmxcsr(__sse_getmxcsr() | (uint32_t)flags);
    return (0);
}

#elif defined(__arm64__)

#define FPCR_RMODE 0x00c00000
#define FPCR_EXC_TRAPS 0x00001f00
#define FPSR_FLAGS 0x1f

static inline uint32_t __fpcr_get(void)
{
    uint64_t v;
    __asm__ volatile("mrs %0, fpcr" : "=r"(v));
    return (uint32_t)v;
}

static inline void __fpcr_set(uint32_t v)
{
    __asm__ volatile("msr fpcr, %0" : : "r"((uint64_t)v));
}

static inline uint32_t __fpsr_get(void)
{
    uint64_t v;
    __asm__ volatile("mrs %0, fpsr" : "=r"(v));
    return (uint32_t)v;
}

static inline void __fpsr_set(uint32_t v)
{
    __asm__ volatile("msr fpsr, %0" : : "r"((uint64_t)v));
}

int feclearexcept(int excepts)
{
    uint32_t mask = (uint32_t)(excepts & FE_ALL_EXCEPT);

    __fpsr_set(__fpsr_get() & ~mask);
    return (0);
}

int fegetexceptflag(fexcept_t *flagp, int excepts)
{
    if (flagp == 0)
        return (-1);
    *flagp = (fexcept_t)(__fpsr_get() & (uint32_t)(excepts & FE_ALL_EXCEPT));
    return (0);
}

int feraiseexcept(int excepts)
{
    uint32_t mask = (uint32_t)(excepts & FE_ALL_EXCEPT);

    __fpsr_set(__fpsr_get() | mask);
    return (0);
}

int fesetexceptflag(const fexcept_t *flagp, int excepts)
{
    uint32_t mask = (uint32_t)(excepts & FE_ALL_EXCEPT);
    uint32_t v;

    if (flagp == 0)
        return (-1);
    v = (__fpsr_get() & ~mask) | ((uint32_t)*flagp & mask);
    __fpsr_set(v);
    return (0);
}

int fetestexcept(int excepts)
{
    return ((int)(__fpsr_get() & (uint32_t)(excepts & FE_ALL_EXCEPT)));
}

int fegetround(void)
{
    return ((int)(__fpcr_get() & FPCR_RMODE));
}

int fesetround(int round)
{
    uint32_t fpcr;

    if (round != FE_TONEAREST && round != FE_DOWNWARD && round != FE_UPWARD &&
        round != FE_TOWARDZERO)
        return (-1);
    fpcr = (__fpcr_get() & ~(uint32_t)FPCR_RMODE) | (uint32_t)round;
    __fpcr_set(fpcr);
    return (0);
}

int fegetenv(fenv_t *envp)
{
    if (envp == 0)
        return (-1);
    envp->__fpcr = __fpcr_get();
    envp->__fpsr = __fpsr_get();
    return (0);
}

int feholdexcept(fenv_t *envp)
{
    uint32_t fpcr;

    if (fegetenv(envp) != 0)
        return (-1);
    fpcr = envp->__fpcr & ~(uint32_t)FPCR_EXC_TRAPS;
    __fpcr_set(fpcr);
    __fpsr_set(__fpsr_get() & ~(uint32_t)FPSR_FLAGS);
    return (0);
}

int fesetenv(const fenv_t *envp)
{
    if (envp == FE_DFL_ENV) {
        __fpcr_set(0);
        __fpsr_set(0);
        return (0);
    }
    if (envp == 0)
        return (-1);
    __fpcr_set((uint32_t)envp->__fpcr);
    __fpsr_set((uint32_t)envp->__fpsr);
    return (0);
}

int feupdateenv(const fenv_t *envp)
{
    uint32_t flags = __fpsr_get() & (uint32_t)FPSR_FLAGS;

    if (fesetenv(envp) != 0)
        return (-1);
    __fpsr_set(__fpsr_get() | flags);
    return (0);
}

#else
#error "fenv.c: unsupported architecture"
#endif
