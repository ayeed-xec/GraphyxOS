/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

#ifndef LIBCC_KEXT_ECC_ED25519_PRIV_H
#define LIBCC_KEXT_ECC_ED25519_PRIV_H

#include <corecrypto/cced25519.h>

#define CCED25519_BASE_WINDOWS 16
#define CCED25519_BASE_STRIDE 4
#define CCED25519_BASE_ENTRIES 15

int cced25519_fe_matches(const uint64_t f[5], const uint64_t g[5]);
void cced25519_ge_encode2(unsigned char s1[32], const struct cced25519_ge *h1, unsigned char s2[32],
                          const struct cced25519_ge *h2);
void cced25519_ge_scalarmult_base(struct cced25519_ge *r, const unsigned char s[32]);
void cced25519_ge_scalarmult_ref(struct cced25519_ge *r, const struct cced25519_ge *p,
                                 const unsigned char s[32]);

#endif /* LIBCC_KEXT_ECC_ED25519_PRIV_H */
