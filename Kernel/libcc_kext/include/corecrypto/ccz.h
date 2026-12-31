/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * Integers of any size and either sign, which get their memory from a class
 * their owner supplies: CommonCrypto's CCBigNum rests on them.
 *
 * A function that may need memory returns CCERR_OK, or CCERR_MEMORY_ALLOC_FAIL
 * with its results as they were. A result may be any of the operands. Limbs a
 * number no longer uses are wiped, and wiped again by ccz_free().
 *
 * How long a call takes depends on the lengths of the numbers, not on what is
 * in them, except where a comment says so.
 */

#ifndef _CORECRYPTO_CCZ_H_
#define _CORECRYPTO_CCZ_H_

#include <corecrypto/cc.h>
#include <corecrypto/ccn.h>
#include <corecrypto/ccrng.h>

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* Where the limbs live. Sizes are bytes; ccz_alloc() returns NULL when there is
   nothing left. ccz_realloc is part of the layout and is not called. */
struct ccz_class {
    void *ctx;
    void *(*ccz_alloc)(void *ctx, size_t size);
    void *(*ccz_realloc)(void *ctx, size_t oldsize, void *p, size_t newsize);
    void (*ccz_free)(void *ctx, size_t oldsize, void *p);
};

typedef struct ccz {
    struct ccz_class *isa;
    cc_unit *u;   /* the magnitude, NULL while there is no room */
    cc_size n;    /* limbs of it, the top one not zero */
    cc_size room; /* limbs there is memory for */
    int negative; /* never for zero */
} ccz;

#define ccz_size(_isa_) sizeof(struct ccz)

/* r = 0, with no memory yet; and the end of r, which may be used again. */
void ccz_init(struct ccz_class *isa, ccz *r);
void ccz_free(ccz *r);

void ccz_zero(ccz *r);
int ccz_set(ccz *r, const ccz *s);
int ccz_seti(ccz *r, uint64_t v);

/* r = -r. */
void ccz_neg(ccz *r);

bool ccz_is_zero(const ccz *s);
bool ccz_is_negative(const ccz *s);

/* -1, 0 or 1. */
int ccz_cmp(const ccz *s, const ccz *t);
int ccz_cmpi(const ccz *s, uint32_t v);

/* Of the magnitude: bits up to the highest one, and zeros below the lowest;
   both are 0 for 0. */
size_t ccz_bitlen(const ccz *s);
size_t ccz_trailing_zeros(const ccz *s);

/* The magnitude as big-endian bytes: how many it has without leading zeros, and
   its lowest out_size bytes with zeros in front. */
int ccz_read_uint(ccz *r, size_t data_size, const void *data);
size_t ccz_write_uint_size(const ccz *s);
void ccz_write_uint(const ccz *s, size_t out_size, void *out);

/* The bytes the number takes in two's complement, sign bit included. */
size_t ccz_write_int_size(const ccz *s);

/*
 * Digits, for a radix from 2 to 36: letters of either case are read, small ones
 * written, and a minus sign may stand in front. Reading refuses anything else
 * with CCERR_PARAMETER. ccz_write_radix_size() is the exact number of
 * characters, sign included, or 0 when it had no memory to count them; writing
 * takes that number and adds no NUL. The time shows the characters.
 */
int ccz_read_radix(ccz *r, size_t data_size, const char *data, unsigned radix);
size_t ccz_write_radix_size(const ccz *s, unsigned radix);
int ccz_write_radix(const ccz *s, size_t out_size, void *out, unsigned radix);

/* r = a random number below 2^nbits, or the generator's error. */
int ccz_random_bits(ccz *r, size_t nbits, struct ccrng_state *rng);

int ccz_add(ccz *r, const ccz *s, const ccz *t);
int ccz_addi(ccz *r, const ccz *s, uint32_t v);
int ccz_sub(ccz *r, const ccz *s, const ccz *t);
int ccz_subi(ccz *r, const ccz *s, uint32_t v);
int ccz_mul(ccz *r, const ccz *s, const ccz *t);
int ccz_muli(ccz *r, const ccz *s, uint32_t v);

/* The magnitude moves, the sign stays. */
int ccz_lsl(ccz *r, const ccz *s, size_t shift);
int ccz_lsr(ccz *r, const ccz *s, size_t shift);

/* s = q t + r, with q cut toward zero and r of the sign of s. q or r may be
   NULL. CCERR_PARAMETER for t = 0. */
int ccz_divmod(ccz *q, ccz *r, const ccz *s, const ccz *t);

/*
 * The residue in [0, m) of s, of s t and of s^e. CCERR_PARAMETER for an m that
 * is not positive and for an e below zero. With an even m the time of
 * ccz_expmod() shows the bits of e.
 */
int ccz_mod(ccz *r, const ccz *s, const ccz *m);
int ccz_mulmod(ccz *r, const ccz *s, const ccz *t, const ccz *m);
int ccz_expmod(ccz *r, const ccz *s, const ccz *e, const ccz *m);

/*
 * Whether s is prime, by `depth` rounds of Miller-Rabin with random bases, and
 * for numbers below 2^81 with fixed ones that leave no doubt. Without memory or
 * randomness to tell, the answer is false. The time shows how it was found.
 */
bool ccz_is_prime(const ccz *s, unsigned depth);

#endif /* _CORECRYPTO_CCZ_H_ */
