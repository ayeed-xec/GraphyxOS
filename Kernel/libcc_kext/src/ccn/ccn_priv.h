/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * The number engine behind RSA, Diffie-Hellman, the generic curves, prime
 * testing and ccz: multiplication, division, inverses and Montgomery
 * arithmetic over limbs.
 *
 * Nothing allocates. A function that needs room takes `ws`, whose size in
 * limbs the macro beside it gives; what is left there may be secret, and the
 * caller that owns the space wipes it. Lengths are public. Values are not:
 * unless a name ends in `_vartime`, no branch and no index depends on one.
 */

#ifndef LIBCC_KEXT_CCN_PRIV_H
#define LIBCC_KEXT_CCN_PRIV_H

#include <corecrypto/cc_priv.h>
#include <corecrypto/ccn.h>
#include <corecrypto/ccrand.h>
#include <corecrypto/cczp.h>

/*
 * What anyone may know although it was computed from a secret: that a key is
 * usable, how long a prime is. MemorySanitizer follows secrets through the
 * library (Tests/host/libcc_kext_msan) and stops at a branch on one; this is
 * how the code says that a branch is meant. It does nothing in other builds.
 */
#if defined(__has_feature)
#if __has_feature(memory_sanitizer)
#include <sanitizer/msan_interface.h>
#define cc_declassify(_len_, _p_) __msan_unpoison((_p_), (_len_))
#endif
#endif
#ifndef cc_declassify
#define cc_declassify(_len_, _p_) ((void)(_p_))
#endif

/* Working space of a length known only when it runs, so that a short key does
   not take the stack of a long one. */
#define ccn_ws_decl(_n_, _name_) cc_ctx_decl_vla(cc_unit, ccn_sizeof_n(_n_), _name_)

/* All ones when v is not zero, and when it is. */
static inline cc_unit ccn_mask_nonzero(cc_unit v)
{
    return 0 - ((v | (0 - v)) >> 63);
}

static inline cc_unit ccn_mask_zero(cc_unit v)
{
    return ~ccn_mask_nonzero(v);
}

/* r = mask ? a : b, for a mask of all ones or zero. */
static inline void ccn_select(cc_size n, cc_unit *r, cc_unit mask, const cc_unit *a,
                              const cc_unit *b)
{
    for (cc_size i = 0; i < n; i++) {
        r[i] = b[i] ^ ((a[i] ^ b[i]) & mask);
    }
}

/* a += b & mask, a -= b & mask; the carry or borrow comes back. */
cc_unit ccn_add_masked(cc_size n, cc_unit *a, const cc_unit *b, cc_unit mask);
cc_unit ccn_sub_masked(cc_size n, cc_unit *a, const cc_unit *b, cc_unit mask);

/* s >>= 1 with `top` coming in, where the mask says so. */
void ccn_shr1_masked(cc_size n, cc_unit *s, cc_unit top, cc_unit mask);

/* The number of zero bits below the lowest one set in s, which is not 0. */
size_t ccn_trailing_zeros(cc_size n, const cc_unit *s);

/* s >>= shift, with the work of every shift there could be. */
void ccn_shr(cc_size n, cc_unit *s, size_t shift);

/* r[0..n) += a * b, returning the limb that belongs at r[n]. */
cc_unit ccn_addmul1(cc_size n, cc_unit *r, const cc_unit *a, cc_unit b);

/* r[0..na+nb) = a * b, and r[0..2n) = a^2. r overlaps neither. */
void ccn_mul(cc_size na, cc_unit *r, const cc_unit *a, cc_size nb, const cc_unit *b);
void ccn_sqr(cc_size n, cc_unit *r, const cc_unit *a);

/* a = q d + r. q takes na limbs and r takes nd; either may be NULL. The top
   limb of d is not zero, and that is all the time tells of d. */
#define CCN_DIVMOD_WS(_na_, _nd_) ((_na_) + 1 + (_nd_))
void ccn_divmod(cc_size na, cc_unit *q, const cc_unit *a, cc_size nd, cc_unit *r, const cc_unit *d,
                cc_unit *ws);

/* q = a / d for a d of any size but zero, a bit at a time. */
#define CCN_DIV_SLOW_WS(_nd_) (2 * (_nd_) + 2)
void ccn_div_slow(cc_size na, cc_unit *q, const cc_unit *a, cc_size nd, const cc_unit *d,
                  cc_unit *ws);

/* r = gcd(a, b); neither may be zero. */
#define CCN_GCD_WS(_n_) (2 * (_n_))
void ccn_gcd(cc_size n, cc_unit *r, const cc_unit *a, const cc_unit *b, cc_unit *ws);

/* r = a^-1 mod m for a < m, one of them odd, both n limbs. CCERR_PARAMETER when
   there is none, which is all the time tells. */
#define CCN_INVMOD_WS(_n_) (6 * (_n_))
int ccn_invmod(cc_size n, cc_unit *r, const cc_unit *a, const cc_unit *m, cc_unit *ws);

/* a^-1 mod 2^64 for an odd a. */
static inline cc_unit ccn_inv64(cc_unit a)
{
    cc_unit x = (3 * a) ^ 2;

    for (int i = 0; i < 4; i++) {
        x *= 2 - a * x;
    }
    return x;
}

/*
 * Montgomery arithmetic. `zp` has been through cczp_init(). Values are below
 * the modulus and n limbs; "plain" ones are themselves, the others are times
 * R = 2^(64 n).
 */

/* t[0..2n) -> r = t / R mod p, for t < p R. t is destroyed. */
void cczp_redc(cczp_const_t zp, cc_unit *r, cc_unit *t);

#define CCZP_MUL_WS(_n_) (2 * (_n_))
void cczp_mul_ws(cczp_const_t zp, cc_unit *r, const cc_unit *a, const cc_unit *b, cc_unit *ws);
void cczp_sqr_ws(cczp_const_t zp, cc_unit *r, const cc_unit *a, cc_unit *ws);

void cczp_to_mont(cczp_const_t zp, cc_unit *r, const cc_unit *a, cc_unit *ws);
void cczp_from_mont(cczp_const_t zp, cc_unit *r, const cc_unit *a, cc_unit *ws);

/* The Montgomery form of 1. */
void cczp_one(cczp_const_t zp, cc_unit *r, cc_unit *ws);

/* r = a mod p in Montgomery form, for any a < p R given as na <= 2n limbs. */
void cczp_reduce_to_mont(cczp_const_t zp, cc_unit *r, cc_size na, const cc_unit *a, cc_unit *ws);

/* r = a^e, base and result in Montgomery form. The time shows ebits only.
   A window of w bits keeps 2^w powers of the base, 32 n limbs at w = 5. A
   kernel thread has 16 KiB of stack, so there a modulus over 2048 bits takes
   w = 3, which is 12 n limbs of working space in place of 36 n. RSA is not
   touched by this: its private operation raises to a power modulo the two
   primes, half as long. The length of the modulus is public. */
#if defined(KERNEL) || defined(__KERNEL__)
#define CCZP_WIDE_WINDOW_MAX_N ((cc_size)32)
#else
#define CCZP_WIDE_WINDOW_MAX_N ((cc_size)128)
#endif
#define CCZP_WINDOW(_n_) ((_n_) > CCZP_WIDE_WINDOW_MAX_N ? 3u : 5u)
#define CCZP_POW_WS(_n_) (((cc_size)1 << CCZP_WINDOW(_n_)) * (_n_) + 2 * (_n_) + CCZP_MUL_WS(_n_))
void cczp_pow_ws(cczp_const_t zp, cc_unit *r, const cc_unit *a, size_t ebits, const cc_unit *e,
                 cc_unit *ws);

/* The same for a public exponent: square and multiply. */
#define CCZP_POW_VARTIME_WS(_n_) (2 * (_n_) + CCZP_MUL_WS(_n_))
void cczp_pow_vartime(cczp_const_t zp, cc_unit *r, const cc_unit *a, size_t ebits, const cc_unit *e,
                      cc_unit *ws);

/* Fills in what the arithmetic needs from zp->n and the modulus; an even
   modulus and 1 are refused, which is all the time tells of it. */
#define CCZP_INIT_WS(_n_) (2 * (_n_) + 1 + CCN_DIVMOD_WS(2 * (_n_) + 1, _n_))
int cczp_init_ws(cczp_t zp, cc_unit *ws);

/*
 * Miller-Rabin on zp's modulus, `rounds` times with random bases. 1 for a
 * probable prime, 0 for a composite, or an error of the generator. For a prime
 * the time shows nothing; for a composite it shows the round that found it.
 */
#define CCPRIME_TEST_WS(_n_) (5 * (_n_) + CCZP_POW_WS(_n_))
int ccprime_miller_rabin(cczp_const_t zp, size_t rounds, struct ccrng_state *rng, cc_unit *ws);

/* The same with the first primes as bases, at most fourteen of them, which
   settles every number below 3.3e24. */
int ccprime_fixed_bases(cczp_const_t zp, size_t bases, cc_unit *ws);

/* Rounds for a random candidate of this many bits: the chance that a composite
   passes is below 2^-128 (Damgard, Landrock and Pomerance, 1993, and FIPS 186-5
   table B.1). */
size_t ccprime_rounds(size_t bits);

/* 0 when a small prime divides p, and p is not that prime. */
int ccprime_trial_division(cc_size n, const cc_unit *p);

/* r = a random number below 2^bits, and one in [1, bound). */
int ccn_random_bits(size_t bits, cc_unit *r, struct ccrng_state *rng);
int ccn_random_below(cc_size n, cc_unit *r, const cc_unit *bound, struct ccrng_state *rng);

#endif /* LIBCC_KEXT_CCN_PRIV_H */
