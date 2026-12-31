/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * One step of a long addition and of a long subtraction. The compilers turn a
 * chain of them into adc and sbb. MemorySanitizer takes the overflow builtins
 * for a branch on their operands, so it gets the same sums in 128 bits, whose
 * shadow it can follow.
 */
#ifndef CARRY_H
#define CARRY_H

#include <stdint.h>

#if defined(__has_feature)
#if __has_feature(memory_sanitizer)
#define CARRY_WIDE 1
#endif
#endif

static inline uint64_t adc(uint64_t a, uint64_t b, uint64_t *carry)
{
#ifdef CARRY_WIDE
    const unsigned __int128 s = (unsigned __int128)a + b + *carry;

    *carry = (uint64_t)(s >> 64);
    return (uint64_t)s;
#else
    uint64_t s;
    const uint64_t c1 = (uint64_t)__builtin_add_overflow(a, b, &s);
    const uint64_t c2 = (uint64_t)__builtin_add_overflow(s, *carry, &s);

    *carry = c1 | c2;
    return s;
#endif
}

static inline uint64_t sbb(uint64_t a, uint64_t b, uint64_t *borrow)
{
#ifdef CARRY_WIDE
    const unsigned __int128 d = (unsigned __int128)a - b - *borrow;

    *borrow = (uint64_t)(d >> 64) & 1;
    return (uint64_t)d;
#else
    uint64_t d;
    const uint64_t b1 = (uint64_t)__builtin_sub_overflow(a, b, &d);
    const uint64_t b2 = (uint64_t)__builtin_sub_overflow(d, *borrow, &d);

    *borrow = b1 | b2;
    return d;
#endif
}

#endif /* CARRY_H */
