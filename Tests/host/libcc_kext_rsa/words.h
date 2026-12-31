/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/* base^exp mod modulus over 32-bit words, the most significant first. */

#ifndef LIBCC_KEXT_RSA_WORDS_H
#define LIBCC_KEXT_RSA_WORDS_H

#include <corecrypto/ccrsa.h>

#define RSA_MAX_WORDS (CCRSA_MAX_MODULUS_BITS / 32)

/* libcc_kext_rsa_diff/reference.c */
int rsa_mod_exp_reference(uint32_t *dst, const uint32_t *base, const uint32_t *exp,
                          const uint32_t *modulus, size_t len_words);

static inline void rsa_words_to_units(size_t len, const uint32_t *words, cc_unit *units)
{
    ccn_seti((len + 1) / 2, units, 0);
    for (size_t i = 0; i < len; i++) {
        units[i / 2] |= (cc_unit)words[len - 1 - i] << (32 * (i % 2));
    }
}

/* Through cczp_power(), or another function of its form. */
static inline int rsa_mod_exp_with(void (*power)(cczp_const_t, cc_unit *, const cc_unit *, size_t,
                                                 const cc_unit *),
                                   uint32_t *dst, const uint32_t *base, const uint32_t *exp,
                                   const uint32_t *modulus, size_t len)
{
    const cc_size n = (len + 1) / 2;
    cc_unit x[RSA_MAX_WORDS / 2];
    cc_unit e[RSA_MAX_WORDS / 2];
    cczp_decl_n(RSA_MAX_WORDS / 2, zp);

    if (dst == NULL || len == 0 || len > RSA_MAX_WORDS) {
        return -1;
    }
    CCZP_N(zp) = n;
    rsa_words_to_units(len, modulus, cczp_prime_writable(zp));
    if (cczp_init(zp) != 0) {
        return -1;
    }
    rsa_words_to_units(len, base, x);
    rsa_words_to_units(len, exp, e);
    if (cczp_modn(zp, x, n, x) != 0) {
        return -1;
    }
    power(zp, x, x, 32 * len, e);
    for (size_t i = 0; i < len; i++) {
        dst[len - 1 - i] = (uint32_t)(x[i / 2] >> (32 * (i % 2)));
    }
    return 0;
}

static inline int rsa_mod_exp(uint32_t *dst, const uint32_t *base, const uint32_t *exp,
                              const uint32_t *modulus, size_t len)
{
    return rsa_mod_exp_with(cczp_power, dst, base, exp, modulus, len);
}

#endif /* LIBCC_KEXT_RSA_WORDS_H */
